#include "StatsManager.hpp"

#include <utils/Settings.hpp>
#include <utils/Dev.hpp>
#include <cvolton.level-id-api/EditorIDs.hpp>
#include <nodes/DTLayer.hpp>
#include <asp/fs.hpp>
#include <utils/Save.hpp>

/* static member variables
=========================== */
std::set<std::string> StatsManager::m_playedLevels{};
bool StatsManager::m_scheduleCreateNewSession = false;

GJGameLevel* StatsManager::currentLevel = nullptr;
std::optional<GeneralData> StatsManager::currentFrom0{};
std::optional<LevelMetadata> StatsManager::currentMetadata{};
std::optional<Session> StatsManager::currentSession{};

std::atomic_bool StatsManager::isGameClosing = false;

class StatsManager::SaveQueue {
    friend class StatsManager;

    struct SaveJob {
        uint64_t m_id;
        bool m_cancellable;
        arc::CancellationToken m_cancellation;
        Function<Result<>(Function<void(float, std::string)>, arc::CancellationToken&)> m_work;
        Function<void()> m_afterSuccess;
        Function<void(const std::string&)> m_afterFailure;
        std::string m_cacheKey;
        std::variant<std::monostate, std::shared_ptr<LevelMetadata>, std::shared_ptr<Session>, std::shared_ptr<GeneralData>> m_pendingData;
        std::string m_name;
        float m_progress = 0.0f;
        bool m_finalizing = false;
    };

    using PendingSaveData = decltype(SaveJob::m_pendingData);

    struct PendingSaveEntry {
        uint64_t m_processID;
        PendingSaveData m_data;
    };

    std::mutex m_mutex;
    std::condition_variable m_condition;
    std::deque<std::shared_ptr<SaveJob>> m_queue;
    std::unordered_map<std::string, PendingSaveEntry> m_pendingData;
    uint64_t m_nextProcessID = 1;
    uint64_t m_queueGeneration = 0;
    uint64_t m_totalProcesses = 0;
    uint64_t m_completedProcesses = 0;
    bool m_workerRunning = false;
    bool m_flushing = false;
    std::string m_queueError;
    std::deque<Function<void()>> m_mainThreadActions;
    std::unordered_map<std::thread::id, size_t> m_continuationDepths;

    float aggProgress() const {
        if (m_totalProcesses == 0)
            return 0.0f;

        double progress = static_cast<double>(m_completedProcesses);
        for (const auto& job : m_queue)
            progress += std::clamp(static_cast<double>(job->m_progress), 0.0, 1.0);
        return static_cast<float>(std::clamp(progress / static_cast<double>(m_totalProcesses), 0.0, 1.0));
    }

    template <typename T>
    std::optional<T> getPendingSaveData(const std::string& path) {
        std::lock_guard lock(m_mutex);
        auto it = m_pendingData.find(path);
        if (it == m_pendingData.end())
            return std::nullopt;
        auto data = std::get_if<std::shared_ptr<T>>(&it->second.m_data);
        if (!data || !*data)
            return std::nullopt;
        return **data;
    }

    void doMainThreadActions() {
        while (true) {
            Function<void()> action;
            {
                std::lock_guard lock(m_mutex);
                if (m_mainThreadActions.empty())
                    return;
                action = std::move(m_mainThreadActions.front());
                m_mainThreadActions.pop_front();
            }
            auto threadID = std::this_thread::get_id();
            {
                std::lock_guard lock(m_mutex);
                m_continuationDepths[threadID]++;
            }
            auto continuationScope = arc::scopeDtor([this, threadID] {
                std::lock_guard lock(m_mutex);
                auto it = m_continuationDepths.find(threadID);
                if (it != m_continuationDepths.end() && --it->second == 0)
                    m_continuationDepths.erase(it);
            });
            action();
            m_condition.notify_all();
        }
    }

    void queueMainThreadAction(Function<void()> action) {
        {
            std::lock_guard lock(m_mutex);
            m_mainThreadActions.push_back(std::move(action));
        }
        geode::queueInMainThread([this] {
            doMainThreadActions();
        });
    }

    void runMainThreadActionAndWait(Function<void()> action) {
        auto done = std::make_shared<std::atomic_bool>(false);
        queueMainThreadAction([this, action = std::move(action), done]() mutable {
            auto completion = arc::scopeDtor([this, done] {
                done->store(true);
                m_condition.notify_all();
            });
            action();
        });

        std::unique_lock lock(m_mutex);
        m_condition.wait(lock, [&done] {
            return done->load();
        });
    }

    void queueProgress(uint64_t processID, float progress, std::string state) {
        progress = std::clamp(progress, 0.0f, 1.0f);
        {
            std::lock_guard lock(m_mutex);
            auto job = std::find_if(m_queue.begin(), m_queue.end(), [processID](const auto& queued) {
                return queued->m_id == processID;
            });
            if (job != m_queue.end())
                (*job)->m_progress = progress;
        }
        queueMainThreadAction([this, processID, state = std::move(state)] {
            float aggregateProgress;
            {
                std::lock_guard lock(m_mutex);
                aggregateProgress = aggProgress();
            }
            StatsManager::SaveProcessProgressEvent(processID).send(aggregateProgress, state);
        });
    }

    void start() {
        {
            std::lock_guard lock(m_mutex);
            if (m_workerRunning || m_queue.empty() || !m_queueError.empty())
                return;
            m_workerRunning = true;
        }

        async::runtime().spawnBlocking<void>([this] {
            run();
        });
    }

    void run() {
        while (true) {
            std::shared_ptr<SaveJob> job;
            uint64_t generationAtStart = 0;
            {
                std::lock_guard lock(m_mutex);
                if (m_queue.empty()) {
                    m_workerRunning = false;
                    m_queueError.clear();
                    m_totalProcesses = 0;
                    m_completedProcesses = 0;
                    m_condition.notify_all();
                    return;
                }
                job = m_queue.front();
                generationAtStart = m_queueGeneration;
            }

            queueMainThreadAction([processID = job->m_id] {
                StatsManager::SaveProcessStartedEvent(processID).send();
            });
            queueProgress(job->m_id, 0.0f, "Starting");

            Function<void(float, std::string)> reportProgress = [this, processID = job->m_id](float progress, std::string state) {
                queueProgress(processID, progress, std::move(state));
            };

            Result<> result = job->m_cancellation.isCancelled() ? Err("Save process cancelled") : job->m_work(std::move(reportProgress), job->m_cancellation);

            if (job->m_cancellation.isCancelled() && job->m_cancellable) {
                {
                    std::lock_guard lock(m_mutex);
                    if (!m_queue.empty() && m_queue.front() == job)
                        m_queue.pop_front();
                    m_completedProcesses++;
                    m_queueError.clear();
                    if (!job->m_cacheKey.empty()) {
                        auto cached = m_pendingData.find(job->m_cacheKey);
                        if (cached != m_pendingData.end() && cached->second.m_processID == job->m_id)
                            m_pendingData.erase(cached);
                    }
                }
                runMainThreadActionAndWait([this, processID = job->m_id] {
                    float aggregateProgress;
                    {
                        std::lock_guard lock(m_mutex);
                        aggregateProgress = aggProgress();
                    }
                    StatsManager::SaveProcessProgressEvent(processID).send(aggregateProgress, "Cancelled");
                    StatsManager::SaveProcessCancelledEvent(processID).send();
                });
                m_condition.notify_all();
                continue;
            }

            if (result.isErr()) {
                auto error = fmt::format("{}", result.unwrapErr());
                {
                    std::lock_guard lock(m_mutex);
                    m_queueError = error;
                }
                runMainThreadActionAndWait([job, error = std::move(error)]() mutable {
                    log::error("Failed to save {}: {}", job->m_name, error);
                    if (job->m_afterFailure)
                        job->m_afterFailure(error);
                    StatsManager::SaveProcessCompletedEvent(job->m_id).send(error);
                });
                bool retryRequested = false;
                {
                    std::lock_guard lock(m_mutex);
                    retryRequested = m_queueGeneration != generationAtStart;
                    if (!retryRequested)
                        m_workerRunning = false;
                }
                m_condition.notify_all();
                if (!retryRequested)
                    return;
                continue;
            }

            float finalizingProgress;
            {
                std::lock_guard lock(m_mutex);
                job->m_progress = 0.99f;
                job->m_finalizing = true;
                finalizingProgress = aggProgress();
            }
            queueMainThreadAction([processID = job->m_id, finalizingProgress] {
                StatsManager::SaveProcessProgressEvent(processID).send(finalizingProgress, "Finalizing save");
            });

            runMainThreadActionAndWait([this, job] {
                if (job->m_afterSuccess)
                    job->m_afterSuccess();
                float aggregateProgress;
                {
                    std::lock_guard lock(m_mutex);
                    if (!m_queue.empty() && m_queue.front() == job)
                        m_queue.pop_front();
                    m_completedProcesses++;
                    m_queueError.clear();
                    if (!job->m_cacheKey.empty()) {
                        auto cached = m_pendingData.find(job->m_cacheKey);
                        if (cached != m_pendingData.end() && cached->second.m_processID == job->m_id)
                            m_pendingData.erase(cached);
                    }
                    aggregateProgress = aggProgress();
                }
                StatsManager::SaveProcessProgressEvent(job->m_id).send(aggregateProgress, "Complete");
                StatsManager::SaveProcessCompletedEvent(job->m_id).send("");
            });
            m_condition.notify_all();
        }
    }

    Result<uint64_t> enqueue(
        std::string name,
        bool cancellable,
        Function<Result<>(Function<void(float, std::string)>, arc::CancellationToken&)> work,
        Function<void()> afterSuccess = {},
        Function<void(const std::string&)> afterFailure = {},
        std::string cacheKey = {},
        PendingSaveData pendingData = std::monostate{}
    ) {
        auto job = std::make_shared<SaveJob>();
        job->m_name = std::move(name);
        job->m_cancellable = cancellable;
        job->m_work = std::move(work);
        job->m_afterSuccess = std::move(afterSuccess);
        job->m_afterFailure = std::move(afterFailure);
        job->m_cacheKey = std::move(cacheKey);
        job->m_pendingData = std::move(pendingData);
        uint64_t processID;
        {
            std::lock_guard lock(m_mutex);
            if (StatsManager::isGameClosing && !m_flushing)
                return Err("Cannot queue a save while the game is closing");
            job->m_id = m_nextProcessID++;
            processID = job->m_id;
            m_queue.push_back(job);
            m_totalProcesses++;
            if (!job->m_cacheKey.empty())
                m_pendingData.insert_or_assign(
                    job->m_cacheKey,
                    PendingSaveEntry{job->m_id, job->m_pendingData}
                );
            m_queueGeneration++;
            m_queueError.clear();
        }

        queueProgress(processID, 0.0f, "Queued");
        start();
        return Ok(processID);
    }

    bool cancel(uint64_t processID) {
        std::shared_ptr<SaveJob> cancelledJob;
        bool cancelledBeforeStart = false;
        {
            std::lock_guard lock(m_mutex);
            auto job = std::find_if(m_queue.begin(), m_queue.end(), [processID](const auto& queued) {
                return queued->m_id == processID;
            });
            if (job == m_queue.end() || !(*job)->m_cancellable)
                return false;
            if ((*job)->m_finalizing)
                return false;

            cancelledJob = *job;
            cancelledJob->m_cancellation.cancel();
            if (job != m_queue.begin()) {
                m_queue.erase(job);
                cancelledJob.reset();
                m_completedProcesses++;
                cancelledBeforeStart = true;
            }
            m_queueGeneration++;
        }

        if (cancelledBeforeStart) {
            queueMainThreadAction([this, processID] {
                float aggregateProgress;
                {
                    std::lock_guard lock(m_mutex);
                    aggregateProgress = aggProgress();
                }
                StatsManager::SaveProcessProgressEvent(processID).send(aggregateProgress, "Cancelled");
                StatsManager::SaveProcessCancelledEvent(processID).send();
            });
        }
        return true;
    }

    Result<> flush() {
        {
            std::lock_guard lock(m_mutex);
            if (m_continuationDepths.contains(std::this_thread::get_id()))
                return Err("Cannot flush pending saves from a save completion callback");
        }

        {
            std::lock_guard lock(m_mutex);
            m_flushing = true;
        }
        auto flushScope = arc::scopeDtor([this] {
            std::lock_guard lock(m_mutex);
            m_flushing = false;
        });

        while (true) {
            start();
            doMainThreadActions();

            std::unique_lock lock(m_mutex);
            if (!m_workerRunning && m_queue.empty() && m_mainThreadActions.empty()) {
                lock.unlock();
                return Ok();
            }
            if (!m_workerRunning && !m_queue.empty() && !m_queueError.empty() && m_mainThreadActions.empty()) {
                auto error = m_queueError;
                lock.unlock();
                return Err("Failed to flush pending Death Tracker saves: {}", error);
            }
            m_condition.wait_for(lock, std::chrono::milliseconds(10));
        }
    }
};

StatsManager::SaveQueue StatsManager::m_saveQueue{};

asp::fs::Path StatsManager::getSavesFolderPath() {
    return Settings::getSavePath();
}

bool StatsManager::cancelSaveProcess(uint64_t processID) {
    return m_saveQueue.cancel(processID);
}

Result<> StatsManager::flushPendingSaves() {
    return m_saveQueue.flush();
}

std::array<std::string, 62> StatsManager::m_AllFontsMap{
    "bigFont.fnt",
    "chatFont.fnt",
    "goldFont.fnt",
    "gjFont01.fnt",
    "gjFont02.fnt",
    "gjFont03.fnt",
    "gjFont04.fnt",
    "gjFont05.fnt",
    "gjFont06.fnt",
    "gjFont07.fnt",
    "gjFont08.fnt",
    "gjFont09.fnt",
    "gjFont10.fnt",
    "gjFont11.fnt",
    "gjFont12.fnt",
    "gjFont13.fnt",
    "gjFont14.fnt",
    "gjFont15.fnt",
    "gjFont16.fnt",
    "gjFont17.fnt",
    "gjFont18.fnt",
    "gjFont19.fnt",
    "gjFont20.fnt",
    "gjFont21.fnt",
    "gjFont22.fnt",
    "gjFont23.fnt",
    "gjFont24.fnt",
    "gjFont25.fnt",
    "gjFont26.fnt",
    "gjFont27.fnt",
    "gjFont28.fnt",
    "gjFont29.fnt",
    "gjFont30.fnt",
    "gjFont31.fnt",
    "gjFont32.fnt",
    "gjFont33.fnt",
    "gjFont34.fnt",
    "gjFont35.fnt",
    "gjFont36.fnt",
    "gjFont37.fnt",
    "gjFont38.fnt",
    "gjFont39.fnt",
    "gjFont40.fnt",
    "gjFont41.fnt",
    "gjFont42.fnt",
    "gjFont43.fnt",
    "gjFont44.fnt",
    "gjFont45.fnt",
    "gjFont46.fnt",
    "gjFont47.fnt",
    "gjFont48.fnt",
    "gjFont49.fnt",
    "gjFont50.fnt",
    "gjFont51.fnt",
    "gjFont52.fnt",
    "gjFont53.fnt",
    "gjFont54.fnt",
    "gjFont55.fnt",
    "gjFont56.fnt",
    "gjFont57.fnt",
    "gjFont58.fnt",
    "gjFont59.fnt",
};

/* main functions
================== */

Result<LevelMetadata, ErrorWithCode> StatsManager::getMetadata(GJGameLevel* const level) {
    GEODE_UNWRAP_INTO(auto levelKey, StatsManager::getLevelKey(level));
    return getMetadata(levelKey);
}
Result<LevelMetadata, ErrorWithCode> StatsManager::getMetadata(const std::string& levelKey) {
    return getMetadata(getSavesFolderPath() / levelKey);
}

Result<LevelMetadata, ErrorWithCode> StatsManager::getMetadata(const asp::fs::Path& path) {
    auto levelSaveFilePath = path / StatsManager::METADATA_FILE_NAME;

    if (auto pending = m_saveQueue.getPendingSaveData<LevelMetadata>(levelSaveFilePath.string()))
        return Ok(std::move(*pending));

    if (!StatsManager::getSavesFolderPath().exists())
        return Err("Invalid save directory!");

    if (!levelSaveFilePath.exists())
        return Err(ErrorWithCode("no stats exist for level!", 1));

    auto readRes = file::readJson(levelSaveFilePath);
    if (readRes.isErr()) return Err("Metadata Corrupted");
    auto json = readRes.unwrap().as<LevelMetadata>();
    if (json.isErr()) return Err("Metadata Corrupted");
        
    return Ok(json.unwrap());
}

Result<Session, ErrorWithCode> StatsManager::getSession(GJGameLevel* const level, long long sessionTime) {
    GEODE_UNWRAP_INTO(auto levelKey, StatsManager::getLevelKey(level));
    return getSession(levelKey, sessionTime);
}
Result<Session, ErrorWithCode> StatsManager::getSession(const std::string& levelKey, long long sessionTime) {
    return getSession(getSavesFolderPath() / levelKey, sessionTime);
}

Result<Session, ErrorWithCode> StatsManager::getSession(const asp::fs::Path& path, long long sessionTime) {
    auto levelSaveFilePath = path / StatsManager::SESSIONS_DIR_NAME / (std::to_string(sessionTime) + ".dt");

    if (!StatsManager::getSavesFolderPath().exists())
        return Err("Invalid save directory!");

    Session session;
    if (auto pending = m_saveQueue.getPendingSaveData<Session>(levelSaveFilePath.string())) {
        session = std::move(pending.value());
    }
    else {
        if (!levelSaveFilePath.exists())
            return Err(ErrorWithCode("no stats exist for level!", 1));

        auto sessionRes = file::readJson(levelSaveFilePath);
        if (sessionRes.isErr()) return Err("Session Corrupted");
        auto sessionResult = sessionRes.unwrap().as<Session>();
        if (sessionResult.isErr()) return Err("Session Corrupted");
        session = std::move(sessionResult).unwrap();
    }

    if (!session.m_dataIsOverride && !session.m_timeRanges.empty()) {
        auto generalResult = getGeneral(path);
        if (generalResult.isErr()) {
            if (generalResult.unwrapErr().m_code != 1)
                return Err("Failed to load general data for session: {}", generalResult.unwrapErr().m_error);
        }
        else {
            auto general = std::move(generalResult).unwrap();
            auto sessionDeaths = general.m_deaths.filterOccurrences(session.m_timeRanges);
            auto sessionRuns = general.m_runs.filterOccurrences(session.m_timeRanges);

            auto deathsResult = session.m_data.m_deaths.merge(sessionDeaths);
            if (deathsResult.isErr())
                return Err("Failed to derive session deaths: {}", deathsResult.unwrapErr());
            auto runsResult = session.m_data.m_runs.merge(sessionRuns);
            if (runsResult.isErr())
                return Err("Failed to derive session runs: {}", runsResult.unwrapErr());
        }
    }

    return Ok(std::move(session));
}

Result<GeneralData, ErrorWithCode> StatsManager::getGeneral(GJGameLevel* const level) {
    GEODE_UNWRAP_INTO(auto levelKey, StatsManager::getLevelKey(level));
    return getGeneral(levelKey);
}
Result<GeneralData, ErrorWithCode> StatsManager::getGeneral(const std::string& levelKey) {
    return getGeneral(getSavesFolderPath() / levelKey);
}

Result<GeneralData, ErrorWithCode> StatsManager::getGeneral(const asp::fs::Path& path) {
    auto levelSaveFilePath = path / StatsManager::FROM0_FILE_NAME;

    if (!StatsManager::getSavesFolderPath().exists())
        return Err("Invalid save directory!");

    if (auto pending = m_saveQueue.getPendingSaveData<GeneralData>(levelSaveFilePath.string()))
        return Ok(std::move(*pending));

    if (!levelSaveFilePath.exists() || levelSaveFilePath.empty())
        return Err(ErrorWithCode("no stats exist for level!", 1));

    auto jsonRes = file::readJson(levelSaveFilePath);
    if (jsonRes.isErr()) return Err("Save Corrupted");
    auto genDataRes = jsonRes.unwrap().as<GeneralData>();
    if (genDataRes.isErr()) return Err("Save Corrupted");
        
    return Ok(genDataRes.unwrap());
}

Result<LevelData, ErrorWithCode> StatsManager::getLevelData(GJGameLevel* const level) {
    GEODE_UNWRAP_INTO(auto levelKey, StatsManager::getLevelKey(level));

    return getLevelData(levelKey);
}
Result<LevelData, ErrorWithCode> StatsManager::getLevelData(const std::string& levelKey) {
    LevelData data;

    GEODE_UNWRAP_INTO(data.m_metadata, StatsManager::getMetadata(levelKey));

    data.m_from0 = StatsManager::getGeneral(levelKey);
    data.m_sessionNames = StatsManager::getAllSessionTimesForLevel(levelKey);
    data.m_levelKey = levelKey;

    return Ok(data);
}

Result<LevelData, ErrorWithCode> StatsManager::getLevelData(const asp::fs::Path& path) {
    LevelData data;

    GEODE_UNWRAP_INTO(data.m_metadata, StatsManager::getMetadata(path));

    data.m_from0 = StatsManager::getGeneral(path);
    data.m_sessionNames = StatsManager::getAllSessionTimesForLevel(path);

    return Ok(data);
}

Result<BackupLevelData> StatsManager::getBackupData(std::string_view levelKey, long long backupName) {
    BackupLevelData data;

    auto levelSaveFilePath = getSavesFolderPath() / std::string(levelKey) / StatsManager::BACKUPS_DIR_NAME / std::to_string(backupName);
    data.m_backupDate = backupName;

    if (!levelSaveFilePath.exists())
        return Err("1 (no stats exist for backup!)");

    if ((levelSaveFilePath / StatsManager::METADATA_FILE_NAME).exists()) {
        auto levelStatsJsonRes = file::readJson(levelSaveFilePath / StatsManager::METADATA_FILE_NAME);
        if (levelStatsJsonRes.isErr()) return Err("Failed to get backup level stats!");
        auto levelStatsJson = levelStatsJsonRes.unwrap();
        
        auto metaJsonObjRes = levelStatsJson.as<LevelMetadata>();
        if (metaJsonObjRes.isErr()) return Err("Failed to get backup metadata!");
        data.m_meta = metaJsonObjRes.unwrap();
    }

    if ((levelSaveFilePath / StatsManager::FROM0_FILE_NAME).exists()) {
        auto levelStatsJsonRes = file::readJson(levelSaveFilePath / StatsManager::FROM0_FILE_NAME);
        if (levelStatsJsonRes.isErr()) return Err("Failed to get backup level stats!");
        auto levelStatsJson = levelStatsJsonRes.unwrap();
        
        auto metaJsonObjRes = levelStatsJson.as<GeneralData>();
        if (metaJsonObjRes.isErr()) return Err("Failed to get backup metadata!");
        data.m_from0 = metaJsonObjRes.unwrap();
    }

    if ((levelSaveFilePath / StatsManager::SESSIONS_DIR_NAME).exists()) {
        std::set<long long> sessionDates{};

        auto dirIteratorRes = asp::fs::iterDir(levelSaveFilePath / StatsManager::SESSIONS_DIR_NAME);
        if (dirIteratorRes.isErr()) return Err("Failed to iterate sessions directory!");

        for (const auto& entryRes : dirIteratorRes.unwrap()) {
            if (entryRes.isErr()) continue;

            auto entry = entryRes.unwrap();

            if (entry.isDir()) continue;

            auto numRes = geode::utils::numFromString<long long>(entry.path.string());
            if (numRes.isErr()) continue;

            sessionDates.insert(numRes.unwrap());
        }

        data.m_sessionNames = sessionDates;
    }

    return Ok(data);
}

Result<> StatsManager::setMetadata(const LevelMetadata& stats, GJGameLevel* const level) {
    GEODE_UNWRAP_INTO(auto levelKey, StatsManager::getLevelKey(level));
    GEODE_UNWRAP(setMetadata(stats, levelKey));

    return Ok();
}
Result<> StatsManager::setMetadata(const LevelMetadata& stats, std::string_view levelKey) {
    auto key = std::string(levelKey);
    auto path = getSavesFolderPath() / key / StatsManager::METADATA_FILE_NAME;
    auto cacheKey = path.string();
    auto data = std::make_shared<LevelMetadata>(stats);

    auto queued = m_saveQueue.enqueue(
        fmt::format("metadata for level {}", key),
        false,
        [key, path, data](Function<void(float, std::string)> progress, arc::CancellationToken&) -> Result<> {
            progress(0.1f, "Preparing metadata save");
            createFilesIfNeeded(key);
            auto indentation = Dev::m_minifySaveFile ? matjson::NO_INDENTATION : 4;
            auto jsonStr = matjson::Value(*data).dump(indentation);
            progress(0.75f, "Writing metadata file");
            auto writeRes = file::writeStringSafe(path, jsonStr);
            if (writeRes.isErr())
                return Err("Failed to save metadata: {}", writeRes.unwrapErr());
            progress(0.98f, "Metadata saved");
            return Ok();
        },
        {},
        {},
        std::move(cacheKey),
        std::shared_ptr<LevelMetadata>(data)
    );
    if (queued.isErr())
        return Err("Failed to queue metadata save: {}", queued.unwrapErr());
    return Ok();
}

Result<> StatsManager::setSession(Session& stats, GJGameLevel* const level, long long sessionTime, bool updateLastPlayed) {
    GEODE_UNWRAP_INTO(auto levelKey, StatsManager::getLevelKey(level));
    GEODE_UNWRAP(setSession(stats, levelKey, sessionTime, updateLastPlayed));

    return Ok();
}
Result<> StatsManager::setSession(Session& stats, const std::string& levelKey, long long sessionTime, bool updateLastPlayed) {
    return setSessionInternal(stats, levelKey, sessionTime, updateLastPlayed, true);
}

Result<> StatsManager::setSessionInternal(
    Session& stats,
    const std::string& levelKey,
    long long sessionTime,
    bool updateLastPlayed,
    bool syncRobtop
) {
    if (updateLastPlayed) {
        auto now = StatsManager::getNowSeconds();
        stats.m_lastPlayed = now;
        stats.recordTimestamp(now);
    }

    stats.m_ownerLevelKey = levelKey;

    Ref<GJGameLevel> syncLevel;
    if (syncRobtop && currentLevel && currentSession.has_value() && currentSession->m_sessionStartDate == sessionTime) {
        auto currentLevelKey = getLevelKey(currentLevel);
        if (currentLevelKey.isErr())
            return Err("Failed to sync RobTop session data: {}", currentLevelKey.unwrapErr());
        if (currentLevelKey.unwrap() == levelKey) {
            syncLevel = Ref<GJGameLevel>(currentLevel);
        }
    }
    auto shouldSync = static_cast<bool>(syncLevel);

    auto path = getSavesFolderPath() / levelKey / StatsManager::SESSIONS_DIR_NAME / (std::to_string(sessionTime) + ".dt");
    auto cacheKey = path.string();
    auto data = std::make_shared<Session>(stats);
    auto syncData = std::make_shared<SessionSyncData>();
    auto key = levelKey;
    auto queued = m_saveQueue.enqueue(
        fmt::format("session {} for level {}", sessionTime, levelKey),
        false,
        [key, path, data, syncData, sessionTime, shouldSync](Function<void(float, std::string)> progress, arc::CancellationToken&) -> Result<> {
            progress(0.1f, "Preparing session save");
            createFilesIfNeeded(key);
            if (shouldSync) {
                progress(0.15f, "Loading general data for session sync");
                auto generalPath = getSavesFolderPath() / key / StatsManager::FROM0_FILE_NAME;
                if (generalPath.exists() && !generalPath.empty()) {
                    auto generalJson = file::readJson(generalPath);
                    if (generalJson.isErr()) {
                        syncData->m_error = "Failed to read general data for RobTop session sync";
                    }
                    else {
                        auto generalResult = generalJson.unwrap().as<GeneralData>();
                        if (generalResult.isErr())
                            syncData->m_error = "Failed to parse general data for RobTop session sync";
                        else
                            syncData->m_general = std::move(generalResult).unwrap();
                    }
                }

                if (syncData->m_error.empty()) {
                    auto sessionsPath = getSavesFolderPath() / key / StatsManager::SESSIONS_DIR_NAME;
                    auto directoryResult = asp::fs::iterDir(sessionsPath);
                    std::set<long long> sessionTimes;
                    if (directoryResult.isErr()) {
                        syncData->m_error = fmt::format(
                            "Failed to read sessions directory for RobTop session sync: {}",
                            directoryResult.unwrapErr()
                        );
                    }
                    else {
                        for (const auto& entryResult : directoryResult.unwrap()) {
                            if (entryResult.isErr()) {
                                syncData->m_error = "Failed to read a session entry for RobTop session sync";
                                break;
                            }
                            auto entry = entryResult.unwrap();
                            if (!entry.isFile() || entry.path.extension() != "dt")
                                continue;

                            auto filename = entry.path.filename();
                            if (!filename.has_value())
                                continue;
                            auto timeResult = geode::utils::numFromString<long long>(filename.value());
                            if (timeResult.isOk())
                                sessionTimes.insert(timeResult.unwrap());
                        }
                    }

                    if (syncData->m_error.empty()) {
                        progress(0.2f, "Loading session history");
                        size_t sessionIndex = 0;
                        for (auto savedTime : sessionTimes) {
                            sessionIndex++;
                            auto sessionCount = static_cast<float>(std::max<size_t>(1, sessionTimes.size()));
                            progress(
                                0.2f + 0.3f * static_cast<float>(sessionIndex) / sessionCount,
                                fmt::format("Loading session {} of {}", sessionIndex, sessionTimes.size())
                            );
                            if (savedTime == sessionTime) {
                                syncData->m_sessions.emplace_back(savedTime, *data);
                                continue;
                            }

                            auto savedPath = getSavesFolderPath() / key / StatsManager::SESSIONS_DIR_NAME /
                                (std::to_string(savedTime) + ".dt");
                            auto savedJson = file::readJson(savedPath);
                            if (savedJson.isErr()) {
                                syncData->m_error = fmt::format(
                                    "Failed to load session {} for RobTop session sync",
                                    savedTime
                                );
                                break;
                            }

                            auto savedResult = savedJson.unwrap().as<Session>();
                            if (savedResult.isErr()) {
                                syncData->m_error = fmt::format(
                                    "Failed to parse session {} for RobTop session sync",
                                    savedTime
                                );
                                break;
                            }

                            auto savedSession = std::move(savedResult).unwrap();
                            if (!savedSession.m_dataIsOverride && !savedSession.m_timeRanges.empty() && syncData->m_general) {
                                auto filteredDeaths = syncData->m_general->m_deaths.filterOccurrences(savedSession.m_timeRanges);
                                auto filteredRuns = syncData->m_general->m_runs.filterOccurrences(savedSession.m_timeRanges);
                                auto deathsMerge = savedSession.m_data.m_deaths.merge(filteredDeaths);
                                auto runsMerge = savedSession.m_data.m_runs.merge(filteredRuns);
                                if (deathsMerge.isErr() || runsMerge.isErr()) {
                                    syncData->m_error = fmt::format(
                                        "Failed to derive session {} for RobTop session sync",
                                        savedTime
                                    );
                                    break;
                                }
                            }
                            syncData->m_sessions.emplace_back(savedTime, std::move(savedSession));
                        }

                        if (syncData->m_error.empty() && !sessionTimes.contains(sessionTime))
                            syncData->m_sessions.emplace_back(sessionTime, *data);
                    }
                }
            }

            progress(0.55f, "Serializing session data");
            auto indentation = Dev::m_minifySaveFile ? matjson::NO_INDENTATION : 4;
            auto jsonStr = matjson::Value(*data).dump(indentation);
            progress(0.8f, "Writing session file");
            auto writeRes = file::writeStringSafe(path, jsonStr);
            if (writeRes.isErr())
                return Err("Failed to save session: {}", writeRes.unwrapErr());
            progress(0.98f, "Session file saved");
            return Ok();
        },
        [key, sessionTime, syncLevel, data, syncData, shouldSync] {
            if (!shouldSync || !syncLevel)
                return;
            if (!syncData->m_error.empty()) {
                log::error("{}", syncData->m_error);
                return;
            }

            syncLevel->ensureSessionLog();
            auto syncResult = syncRobtopSessionTracker(syncLevel, *data, *syncData);
            if (syncResult.isErr()) {
                log::error("Failed to sync RobTop session data: {}", syncResult.unwrapErr());
                return;
            }

            bool savedCurrentSession = false;
            if (currentLevel == syncLevel && currentSession.has_value()
                && currentSession->m_sessionStartDate == sessionTime) {
                currentSession->m_dataIsOverride = data->m_dataIsOverride;
                currentSession->m_data.m_newBests.insert(
                    data->m_data.m_newBests.begin(),
                    data->m_data.m_newBests.end()
                );

                mergeDeathMapsByMaximum(currentSession->m_data.m_deaths, data->m_data.m_deaths);
                mergeDeathMapsByMaximum(currentSession->m_data.m_runs, data->m_data.m_runs);
                currentSession->m_data.m_playtimeGeneral.m_playtimeF0 = std::max(
                    currentSession->m_data.m_playtimeGeneral.m_playtimeF0,
                    data->m_data.m_playtimeGeneral.m_playtimeF0
                );
                currentSession->m_data.m_playtimeGeneral.m_playtimeRuns = std::max(
                    currentSession->m_data.m_playtimeGeneral.m_playtimeRuns,
                    data->m_data.m_playtimeGeneral.m_playtimeRuns
                );
                currentSession->m_data.m_playtimePaused.m_playtimeF0 = std::max(
                    currentSession->m_data.m_playtimePaused.m_playtimeF0,
                    data->m_data.m_playtimePaused.m_playtimeF0
                );
                currentSession->m_data.m_playtimePaused.m_playtimeRuns = std::max(
                    currentSession->m_data.m_playtimePaused.m_playtimeRuns,
                    data->m_data.m_playtimePaused.m_playtimeRuns
                );
                currentSession->m_data.m_playtimeDead.m_playtimeF0 = std::max(
                    currentSession->m_data.m_playtimeDead.m_playtimeF0,
                    data->m_data.m_playtimeDead.m_playtimeF0
                );
                currentSession->m_data.m_playtimeDead.m_playtimeRuns = std::max(
                    currentSession->m_data.m_playtimeDead.m_playtimeRuns,
                    data->m_data.m_playtimeDead.m_playtimeRuns
                );

                auto currentSaveResult = setSessionInternal(
                    currentSession.value(),
                    key,
                    sessionTime,
                    false,
                    false
                );
                if (currentSaveResult.isErr())
                    log::error("Failed to queue synchronized session data: {}", currentSaveResult.unwrapErr());
                else
                    savedCurrentSession = true;
            }

            if (!savedCurrentSession) {
                auto saveResult = setSessionInternal(*data, key, sessionTime, false, false);
                if (saveResult.isErr())
                    log::error("Failed to queue RobTop session data: {}", saveResult.unwrapErr());
            }
        },
        {},
        std::move(cacheKey),
        std::shared_ptr<Session>(data)
    );
    if (queued.isErr())
        return Err("Failed to queue session save: {}", queued.unwrapErr());
    return Ok();
}

Result<> StatsManager::syncRobtopSessionTracker(
    GJGameLevel* level,
    Session& session,
    const SessionSyncData& syncData
) {
    if (!level)
        return Err("Cannot sync RobTop session data without a level");

    if (syncData.m_general) {
        const auto& general = syncData.m_general.value();
        mergeDeathMapsByMaximum(session.m_data.m_deaths, general.m_deaths.filterOccurrences(session.m_timeRanges));
        mergeDeathMapsByMaximum(session.m_data.m_runs, general.m_runs.filterOccurrences(session.m_timeRanges));
    }

    auto activeSessionStart = session.m_sessionStartDate;
    auto nativeCurrentSessionMatches = level->m_sessionStartUnix > 0 && static_cast<long long>(level->m_sessionStartUnix) == activeSessionStart;

    auto serializeSessionLogEntry = [](const Session& loggedSession) {
        constexpr uint64_t nanosecondsPerSecond = 1000000000ULL;
        uint64_t playtime = 0;
        auto addPlaytime = [&playtime](uint64_t value) {
            playtime += std::min(value, std::numeric_limits<uint64_t>::max() - playtime);
        };
        addPlaytime(loggedSession.m_data.m_playtimeGeneral.m_playtimeF0);
        addPlaytime(loggedSession.m_data.m_playtimeGeneral.m_playtimeRuns);
        addPlaytime(loggedSession.m_data.m_playtimePaused.m_playtimeF0);
        addPlaytime(loggedSession.m_data.m_playtimePaused.m_playtimeRuns);
        addPlaytime(loggedSession.m_data.m_playtimeDead.m_playtimeF0);
        addPlaytime(loggedSession.m_data.m_playtimeDead.m_playtimeRuns);
        auto sessionPlaytime = static_cast<int>(std::min<uint64_t>(
            playtime / nanosecondsPerSecond,
            static_cast<uint64_t>(std::numeric_limits<int>::max())
        ));

        std::map<int, uint64_t> deaths;
        double best = 0;
        for (const auto& percent : loggedSession.m_data.m_newBests)
            best = std::max(best, percent);
        for (const auto& [key, death] : loggedSession.m_data.m_deaths.filterCheatedRuns().m_records) {
            auto percent = static_cast<int>(std::floor(
                static_cast<double>(key.first) / ComplexPercent::unitsPerPercent
            ));
            if (percent < 0 || percent > 100)
                continue;
            auto& count = deaths[percent];
            count += std::min(death.m_deaths, std::numeric_limits<uint64_t>::max() - count);
            best = std::max(best, death.m_runEndPercent.asPercent());
        }

        std::string deathOrder;
        for (const auto& [percent, count] : deaths) {
            if (!deathOrder.empty())
                deathOrder += ',';
            auto nativeCount = std::min<uint64_t>(count, static_cast<uint64_t>(std::numeric_limits<int>::max()));
            deathOrder += nativeCount > 1 ? fmt::format("{}x{}", percent, nativeCount) : std::to_string(percent);
        }

        std::string runOrder;
        for (const auto& [key, death] : loggedSession.m_data.m_runs.filterCheatedRuns().m_records) {
            if (!key.second.has_value())
                continue;
            auto start = static_cast<int>(std::floor(
                static_cast<double>(key.second.value()) / ComplexPercent::unitsPerPercent
            ));
            auto end = static_cast<int>(std::floor(
                static_cast<double>(key.first) / ComplexPercent::unitsPerPercent
            ));
            if (start < 0 || start > 99 || end < 0 || end > 100)
                continue;
            best = std::max(best, death.m_runEndPercent.asPercent());

            auto nativeCount = std::min<uint64_t>(death.m_deaths, static_cast<uint64_t>(std::numeric_limits<int>::max()));
            for (uint64_t i = 0; i < nativeCount; i++) {
                if (!runOrder.empty())
                    runOrder += ',';
                runOrder += fmt::format("{},{}", start, end);
            }
        }

        auto bestPercent = static_cast<int>(std::clamp(std::floor(best), 0.0, 100.0));
        return fmt::format(
            "{}:{}:{}:{}:{}",
            loggedSession.m_sessionStartDate,
            deathOrder,
            runOrder,
            sessionPlaytime,
            bestPercent
        );
    };

    if (level->m_sessionLog.empty() && !level->m_compressedSessionLog.empty())
        return Err("Failed to decompress RobTop session history");

    auto savedSessions = syncData.m_sessions;
    auto activeSavedSession = std::find_if(
        savedSessions.begin(),
        savedSessions.end(),
        [activeSessionStart](const auto& savedSession) {
            return savedSession.first == activeSessionStart;
        }
    );
    if (activeSavedSession == savedSessions.end())
        savedSessions.emplace_back(activeSessionStart, session);
    else
        activeSavedSession->second = session;

    auto sessionContainsTimestamp = [](const Session& savedSession, long long timestamp) {
        if (!savedSession.m_timeRanges.empty()) {
            return std::any_of(
                savedSession.m_timeRanges.begin(),
                savedSession.m_timeRanges.end(),
                [timestamp](const SessionTimestampRange& range) {
                    return timestamp >= range.m_start && timestamp <= range.m_end;
                }
            );
        }
        return timestamp >= savedSession.m_sessionStartDate && timestamp <= savedSession.m_lastPlayed;
    };

    std::vector<std::pair<long long, std::string>> nativeHistory;
    std::vector<std::string> unparsedHistory;
    if (!level->m_sessionLog.empty()) {
        for (const auto& entry : utils::string::split(level->m_sessionLog, "|")) {
            auto separator = entry.find(':');
            if (separator == std::string::npos) {
                unparsedHistory.push_back(entry);
                continue;
            }

            auto timestampResult = geode::utils::numFromString<long long>(entry.substr(0, separator));
            if (timestampResult.isErr()) {
                unparsedHistory.push_back(entry);
                continue;
            }

            auto timestamp = timestampResult.unwrap();
            auto belongsToModSession = std::any_of(
                savedSessions.begin(),
                savedSessions.end(),
                [&](const auto& savedSession) {
                    return sessionContainsTimestamp(savedSession.second, timestamp);
                }
            );
            if (!belongsToModSession)
                nativeHistory.emplace_back(timestamp, entry);
        }
    }

    if (level->m_sessionStartUnix > 0 && !nativeCurrentSessionMatches) {
        auto nativeSessionTime = static_cast<long long>(level->m_sessionStartUnix);
        auto representedByModSession = std::any_of(
            savedSessions.begin(),
            savedSessions.end(),
            [&](const auto& savedSession) {
                return sessionContainsTimestamp(savedSession.second, nativeSessionTime);
            }
        );
        if (!representedByModSession) {
            auto nativeEntry = fmt::format(
                "{}:{}:{}:{}:{}",
                nativeSessionTime,
                level->m_currentSessionAttempts,
                level->m_startPosAttemptHistory,
                std::max(0, level->m_sessionPlayTime),
                level->getSessionBest()
            );
            nativeHistory.emplace_back(nativeSessionTime, std::move(nativeEntry));
        }
    }

    std::map<long long, std::string, std::greater<long long>> mergedHistory;
    for (auto& [timestamp, entry] : nativeHistory)
        mergedHistory.try_emplace(timestamp, std::move(entry));
    for (const auto& [sessionTime, savedSession] : savedSessions) {
        if (sessionTime != activeSessionStart)
            mergedHistory[sessionTime] = serializeSessionLogEntry(savedSession);
    }

    std::string synchronizedSessionLog;
    for (const auto& [timestamp, entry] : mergedHistory) {
        if (!synchronizedSessionLog.empty())
            synchronizedSessionLog += '|';
        synchronizedSessionLog += entry;
    }
    for (const auto& entry : unparsedHistory) {
        if (!synchronizedSessionLog.empty())
            synchronizedSessionLog += '|';
        synchronizedSessionLog += entry;
    }

    std::map<int, uint64_t> sessionDeaths;
    if (nativeCurrentSessionMatches && !level->m_currentSessionAttempts.empty()) {
        for (const auto& item : utils::string::split(level->m_currentSessionAttempts, ",")) {
            auto separator = item.find('x');
            if (separator != std::string::npos && item.find('x', separator + 1) != std::string::npos)
                return Err("Invalid RobTop current session death data");

            auto percentResult = geode::utils::numFromString<int>(item.substr(0, separator));
            auto countResult = separator == std::string::npos ? Ok(1) : geode::utils::numFromString<int>(item.substr(separator + 1));
            if (percentResult.isErr() || countResult.isErr() || percentResult.unwrap() < 0 || percentResult.unwrap() > 100 || countResult.unwrap() <= 0) {
                return Err("Invalid RobTop current session death data");
            }

            auto& count = sessionDeaths[percentResult.unwrap()];
            auto incoming = static_cast<uint64_t>(countResult.unwrap());
            count += std::min(incoming, std::numeric_limits<uint64_t>::max() - count);
        }
    }

    std::map<std::pair<int, int>, uint64_t> sessionRuns;
    if (nativeCurrentSessionMatches && !level->m_startPosAttemptHistory.empty()) {
        auto values = utils::string::split(level->m_startPosAttemptHistory, ",");
        if (values.size() % 2 != 0)
            return Err("Invalid RobTop current session run data");

        for (size_t i = 0; i < values.size(); i += 2) {
            auto startResult = geode::utils::numFromString<int>(values[i]);
            auto endResult = geode::utils::numFromString<int>(values[i + 1]);
            if (startResult.isErr() || endResult.isErr() || startResult.unwrap() < 0 || startResult.unwrap() > 99 || endResult.unwrap() < 0 || endResult.unwrap() > 99) {
                return Err("Invalid RobTop current session run data");
            }

            auto& count = sessionRuns[{startResult.unwrap(), endResult.unwrap()}];
            if (count < std::numeric_limits<uint64_t>::max())
                count++;
        }
    }

    auto mergeSessionCount = [](ComplexDeathMap& target, int endPercent, std::optional<int> startPercent, uint64_t count) -> Result<> {
        auto end = ComplexPercent::fromPercent(endPercent);
        if (end.isErr())
            return Err("Invalid RobTop session death percentage: {}", end.unwrapErr());

        std::optional<ComplexPercent> start;
        if (startPercent.has_value()) {
            auto parsedStart = ComplexPercent::fromPercent(startPercent.value());
            if (parsedStart.isErr())
                return Err("Invalid RobTop session start percentage: {}", parsedStart.unwrapErr());
            start = parsedStart.unwrap();
        }

        auto key = ComplexDeathMap::Run{
            end.unwrap().m_units,
            start.has_value() ? std::optional<ComplexPercent::Units>(start->m_units) : std::nullopt
        };
        auto [it, inserted] = target.m_records.try_emplace(key, ComplexDeath{
            .m_runStartPercent = start,
            .m_runEndPercent = end.unwrap(),
            .m_deaths = count
        });
        if (!inserted)
            it->second.m_deaths = std::max(it->second.m_deaths, count);
        return Ok();
    };

    for (const auto& [percent, count] : sessionDeaths)
        GEODE_UNWRAP(mergeSessionCount(session.m_data.m_deaths, percent, std::nullopt, count));
    for (const auto& [run, count] : sessionRuns)
        GEODE_UNWRAP(mergeSessionCount(session.m_data.m_runs, run.second, run.first, count));

    std::map<int, uint64_t> deathsToSync;
    for (const auto& [key, death] : session.m_data.m_deaths.filterCheatedRuns().m_records) {
        auto percent = static_cast<int64_t>(std::floor(
            static_cast<double>(key.first) / ComplexPercent::unitsPerPercent
        ));
        if (percent < 0 || percent > 100)
            continue;
        deathsToSync[static_cast<int>(percent)] = std::max(deathsToSync[static_cast<int>(percent)], death.m_deaths);
    }
    for (const auto& [percent, count] : sessionDeaths)
        deathsToSync[percent] = std::max(deathsToSync[percent], count);

    std::map<std::pair<int, int>, uint64_t> runsToSync;
    for (const auto& [key, death] : session.m_data.m_runs.filterCheatedRuns().m_records) {
        if (!key.second.has_value())
            continue;
        auto start = static_cast<int64_t>(std::floor(
            static_cast<double>(key.second.value()) / ComplexPercent::unitsPerPercent
        ));
        auto end = static_cast<int64_t>(std::floor(
            static_cast<double>(key.first) / ComplexPercent::unitsPerPercent
        ));
        if (start < 0 || start > 99 || end < 0 || end > 99)
            continue;
        auto run = std::make_pair(static_cast<int>(start), static_cast<int>(end));
        runsToSync[run] = std::max(runsToSync[run], death.m_deaths);
    }
    for (const auto& [run, count] : sessionRuns)
        runsToSync[run] = std::max(runsToSync[run], count);

    auto encodedDeaths = nativeCurrentSessionMatches ? level->m_currentSessionAttempts : std::string{};
    for (const auto& [percent, count] : deathsToSync) {
        auto existingCount = sessionDeaths[percent];
        for (auto i = existingCount; i < count; i++)
            level->dtAppendOrder(encodedDeaths, percent, true);
    }

    auto encodedRuns = nativeCurrentSessionMatches ? level->m_startPosAttemptHistory : std::string{};
    for (const auto& [run, count] : runsToSync) {
        auto existingCount = sessionRuns[run];
        for (auto i = existingCount; i < count; i++) {
            level->dtAppendOrder(encodedRuns, run.first, false);
            level->dtAppendOrder(encodedRuns, run.second, false);
        }
    }

    constexpr uint64_t nanosecondsPerSecond = 1000000000ULL;
    uint64_t activeSessionPlaytime = 0;
    auto addActivePlaytime = [&activeSessionPlaytime](uint64_t value) {
        activeSessionPlaytime += std::min(value, std::numeric_limits<uint64_t>::max() - activeSessionPlaytime);
    };
    addActivePlaytime(session.m_data.m_playtimeGeneral.m_playtimeF0);
    addActivePlaytime(session.m_data.m_playtimeGeneral.m_playtimeRuns);
    addActivePlaytime(session.m_data.m_playtimePaused.m_playtimeF0);
    addActivePlaytime(session.m_data.m_playtimePaused.m_playtimeRuns);
    addActivePlaytime(session.m_data.m_playtimeDead.m_playtimeF0);
    addActivePlaytime(session.m_data.m_playtimeDead.m_playtimeRuns);
    auto nativeSessionPlaytime = static_cast<int>(std::min<uint64_t>(
        activeSessionPlaytime / nanosecondsPerSecond,
        static_cast<uint64_t>(std::numeric_limits<int>::max())
    ));
    if (nativeCurrentSessionMatches)
        nativeSessionPlaytime = std::max(nativeSessionPlaytime, std::max(0, level->m_sessionPlayTime));

    bool changed = level->m_currentSessionAttempts != encodedDeaths || level->m_startPosAttemptHistory != encodedRuns || level->m_sessionLog != synchronizedSessionLog || level->m_sessionPlayTime != nativeSessionPlaytime;
    level->m_currentSessionAttempts = std::move(encodedDeaths);
    level->m_startPosAttemptHistory = std::move(encodedRuns);
    level->m_sessionLog = std::move(synchronizedSessionLog);
    level->m_sessionPlayTime = nativeSessionPlaytime;

    session.m_dataIsOverride = true;

    auto nativeSessionStart = static_cast<int>(std::clamp<long long>(
        activeSessionStart,
        std::numeric_limits<int>::min(),
        std::numeric_limits<int>::max()
    ));
    if (level->m_sessionStartUnix != nativeSessionStart) {
        level->m_sessionStartUnix = nativeSessionStart;
        changed = true;
    }

    if (level->m_deathTrackerFormatVersion <= 0) {
        level->m_deathTrackerFormatVersion = 1;
        changed = true;
    }

    level->m_sessionLogDirty = level->m_sessionLogDirty || changed;

    if (changed)
        GameLevelManager::sharedState()->saveLevel(level);

    return Ok();
}

Result<> StatsManager::setGeneral(const GeneralData& stats, GJGameLevel* const level) {
    GEODE_UNWRAP_INTO(auto levelKey, StatsManager::getLevelKey(level));
    GEODE_UNWRAP(setGeneral(stats, levelKey));

    return Ok();
}
Result<> StatsManager::setGeneral(const GeneralData& stats, std::string_view levelKey) {
    auto key = std::string(levelKey);
    auto path = getSavesFolderPath() / key / StatsManager::FROM0_FILE_NAME;
    auto cacheKey = path.string();
    auto data = std::make_shared<GeneralData>(stats);
    auto syncData = std::make_shared<RobtopGeneralSyncData>();

    auto queued = m_saveQueue.enqueue(
        fmt::format("general data for level {}", key),
        false,
        [key, path, data, syncData](Function<void(float, std::string)> progress, arc::CancellationToken&) -> Result<> {
            progress(0.1f, "Preparing general data save");
            createFilesIfNeeded(key);
            auto indentation = Dev::m_minifySaveFile ? matjson::NO_INDENTATION : 4;
            auto jsonStr = matjson::Value(*data).dump(indentation);
            progress(0.75f, "Writing general data file");
            auto writeRes = file::writeStringSafe(path, jsonStr);
            if (writeRes.isErr())
                return Err("Failed to save general data: {}", writeRes.unwrapErr());
            progress(0.9f, "Preparing RobTop sync data");
            *syncData = prepareRobtopDeathTrackerData(*data);
            progress(0.98f, "General data saved");
            return Ok();
        },
        [key, syncData] {
            GJGameLevel* levelToSync = nullptr;
            if (currentLevel) {
                auto currentLevelKey = getLevelKey(currentLevel);
                if (currentLevelKey.isOk() && currentLevelKey.unwrap() == key)
                    levelToSync = currentLevel;
            }

            auto dtLayer = DTLayer::get();
            if (!levelToSync && dtLayer && dtLayer->m_Level) {
                auto displayedLevelKey = getLevelKey(dtLayer->m_Level);
                if (displayedLevelKey.isOk() && displayedLevelKey.unwrap() == key)
                    levelToSync = dtLayer->m_Level;
            }

            if (levelToSync) {
                auto syncResult = updateRobtopDeathTracker(levelToSync, *syncData);
                if (syncResult.isErr())
                    log::error("Failed to sync RobTop death data for {}: {}", key, syncResult.unwrapErr());
            }
        },
        {},
        std::move(cacheKey),
        std::shared_ptr<GeneralData>(data)
    );
    if (queued.isErr())
        return Err("Failed to queue general data save: {}", queued.unwrapErr());
    return Ok();
}

StatsManager::RobtopGeneralSyncData StatsManager::prepareRobtopDeathTrackerData(const GeneralData& stats) {
    RobtopGeneralSyncData prepared;
    constexpr auto addCount = [](std::map<int, int>& target, int percent, uint64_t count) {
        auto& stored = target[percent];
        auto available = static_cast<uint64_t>(std::numeric_limits<int>::max() - stored);
        stored += static_cast<int>(std::min(available, count));
    };

    for (const auto& [run, death] : stats.m_deaths.filterCheatedRuns().m_records) {
        auto percent = static_cast<int64_t>(std::floor(
            static_cast<double>(run.first) / ComplexPercent::unitsPerPercent
        ));
        if (percent < std::numeric_limits<int>::min() || percent > std::numeric_limits<int>::max())
            continue;

        addCount(prepared.m_deathsPerPercent, static_cast<int>(percent), death.m_deaths);
    }

    for (const auto& [run, death] : stats.m_runs.filterCheatedRuns().m_records) {
        if (!run.second.has_value())
            continue;

        auto start = static_cast<int64_t>(std::floor(
            static_cast<double>(run.second.value()) / ComplexPercent::unitsPerPercent
        ));
        auto end = static_cast<int64_t>(std::floor(
            static_cast<double>(run.first) / ComplexPercent::unitsPerPercent
        ));
        if (start < std::numeric_limits<int>::min() || start > std::numeric_limits<int>::max() || end < std::numeric_limits<int>::min() || end > std::numeric_limits<int>::max())
            continue;

        auto key = std::make_pair(static_cast<int>(start), static_cast<int>(end));
        auto& stored = prepared.m_startPosDeaths[key];
        auto available = static_cast<uint64_t>(std::numeric_limits<int>::max() - stored);
        stored += static_cast<int>(std::min(available, death.m_deaths));
    }

    double ownBest = 0;
    for (const auto percent : stats.m_newBests)
        ownBest = std::max(ownBest, percent);
    for (const auto& [run, death] : stats.m_deaths.filterCheatedRuns().m_records)
        ownBest = std::max(ownBest, death.m_runEndPercent.asPercent());
    prepared.m_bestPercent = static_cast<int>(std::clamp(std::floor(ownBest), 0.0, 100.0));

    constexpr uint64_t nanosecondsPerSecond = 1000000000ULL;
    uint64_t totalPlaytime = 0;
    auto addPlaytime = [&totalPlaytime](uint64_t value) {
        totalPlaytime += std::min(value, std::numeric_limits<uint64_t>::max() - totalPlaytime);
    };
    addPlaytime(stats.m_playtimeGeneral.m_playtimeF0);
    addPlaytime(stats.m_playtimeGeneral.m_playtimeRuns);
    addPlaytime(stats.m_playtimePaused.m_playtimeF0);
    addPlaytime(stats.m_playtimePaused.m_playtimeRuns);
    addPlaytime(stats.m_playtimeDead.m_playtimeF0);
    addPlaytime(stats.m_playtimeDead.m_playtimeRuns);
    prepared.m_playtimeSeconds = static_cast<int>(std::min<uint64_t>(
        totalPlaytime / nanosecondsPerSecond,
        static_cast<uint64_t>(std::numeric_limits<int>::max())
    ));
    return prepared;
}

Result<> StatsManager::updateRobtopDeathTracker(GJGameLevel* level, const RobtopGeneralSyncData& stats) {
    if (!level)
        return Err("Cannot update RobTop death data without a level");

    auto deathsPerPercent = stats.m_deathsPerPercent;
    auto startPosDeaths = stats.m_startPosDeaths;

    auto parseNativeDeaths = [](std::string const& data, bool startPos) {
        std::map<std::pair<int, int>, int> parsed;
        auto values = utils::string::split(data, ",");
        auto valuesPerDeath = startPos ? 3 : 2;
        if (values.size() % valuesPerDeath != 0)
            return parsed;

        for (size_t i = 0; i < values.size(); i += valuesPerDeath) {
            auto start = 0;
            if (startPos) {
                auto startResult = geode::utils::numFromString<int>(values[i]);
                if (startResult.isErr())
                    return std::map<std::pair<int, int>, int>{};
                start = startResult.unwrap();
            }

            auto endResult = geode::utils::numFromString<int>(values[i + (startPos ? 1 : 0)]);
            auto countResult = geode::utils::numFromString<int>(values[i + (startPos ? 2 : 1)]);
            if (endResult.isErr() || countResult.isErr())
                return std::map<std::pair<int, int>, int>{};
            if (countResult.unwrap() <= 0)
                continue;

            parsed[{start, endResult.unwrap()}] = countResult.unwrap();
        }

        return parsed;
    };

    for (const auto& [run, count] : parseNativeDeaths(level->m_deathsPerPercent, false))
        deathsPerPercent[run.second] = std::max(deathsPerPercent[run.second], count);
    for (const auto& [run, count] : parseNativeDeaths(level->m_startPosDeathCounts, true))
        startPosDeaths[run] = std::max(startPosDeaths[run], count);

    auto encodeDeaths = [&]() {
        std::string encoded;
        for (const auto& [percent, count] : deathsPerPercent) {
            if (!encoded.empty())
                encoded += ',';
            encoded += fmt::format("{},{}", percent, count);
        }
        return encoded;
    }();
    auto encodeStartPosDeaths = [&]() {
        std::string encoded;
        for (const auto& [run, count] : startPosDeaths) {
            if (!encoded.empty())
                encoded += ',';
            encoded += fmt::format("{},{},{}", run.first, run.second, count);
        }
        return encoded;
    }();

    bool changed = level->m_deathsPerPercent != encodeDeaths || level->m_startPosDeathCounts != encodeStartPosDeaths;
    level->m_deathsPerPercent = std::move(encodeDeaths);
    level->m_startPosDeathCounts = std::move(encodeStartPosDeaths);

    if (level->m_newNormalPercent2.value() < stats.m_bestPercent) {
        level->m_newNormalPercent2 = stats.m_bestPercent;
        changed = true;
    }

    if (level->m_totalPlayTime < stats.m_playtimeSeconds) {
        level->m_totalPlayTime = stats.m_playtimeSeconds;
        changed = true;
    }

    if (level->m_deathTrackerFormatVersion <= 0) {
        level->m_deathTrackerFormatVersion = 1;
        changed = true;
    }

    if (changed)
        GameLevelManager::sharedState()->saveLevel(level);

    if (level == currentLevel && currentSession.has_value() && currentSession->m_sessionStartDate > 0) {
        auto levelKey = getLevelKey(level);
        if (levelKey.isErr())
            return Err("Failed to sync active RobTop session data: {}", levelKey.unwrapErr());
        if (currentSession->m_ownerLevelKey == levelKey.unwrap()) {
            auto sessionSyncResult = setSession(
                currentSession.value(),
                level,
                currentSession->m_sessionStartDate,
                false
            );
            if (sessionSyncResult.isErr())
                return Err("Failed to sync active RobTop session data: {}", sessionSyncResult.unwrapErr());
        }
    }

    return Ok();
}

uint64_t StatsManager::addBackup(
    const std::string& levelKey,
    bool saveLevelStats,
    std::optional<int> sessionsToSave,
    bool showNotifications,
    Function<void()> onComplete
) {
    auto key = levelKey;
    auto backupRoot = getSavesFolderPath() / key / StatsManager::BACKUPS_DIR_NAME;
    auto maxBackupAmount = Settings::getMaxBackupAmount();

    auto queued = m_saveQueue.enqueue(
        fmt::format("backup for level {}", key),
        true,
        [key, backupRoot, saveLevelStats, sessionsToSave, maxBackupAmount](Function<void(float, std::string)> progress, arc::CancellationToken& cancellation) -> Result<> {
            auto sourceRoot = getSavesFolderPath() / key;
            auto metadataPath = sourceRoot / StatsManager::METADATA_FILE_NAME;
            if (!metadataPath.exists())
                return Err("No level metadata exists to back up");

            auto backupRootResult = geode::utils::file::createDirectoryAll(backupRoot);
            if (backupRootResult.isErr())
                return Err("Failed to create backups folder: {}", backupRootResult.unwrapErr());

            auto backupName = StatsManager::getNowSeconds();
            auto existingBackups = StatsManager::getBackupsCount(key);
            while (existingBackups.contains(backupName))
                backupName++;
            auto backupPath = backupRoot / std::to_string(backupName);

            auto backupDirResult = geode::utils::file::createDirectoryAll(backupPath);
            if (backupDirResult.isErr())
                return Err("Failed to create backup folder: {}", backupDirResult.unwrapErr());

            auto cleanupPartialBackup = [&]() {
                if (!backupPath.exists())
                    return;
                auto removeResult = asp::fs::removeDirAll(backupPath);
                if (removeResult.isErr())
                    log::error("Failed to remove incomplete backup {}: {}", backupPath, removeResult.unwrapErr());
            };
            auto fail = [&](std::string message) -> Result<> {
                cleanupPartialBackup();
                return Err("{}", message);
            };
            auto checkCancelled = [&]() {
                if (!cancellation.isCancelled())
                    return false;
                cleanupPartialBackup();
                return true;
            };

            progress(0.1f, "Preparing backup");
            if (checkCancelled())
                return Err("Save process cancelled");

            auto generalPath = sourceRoot / StatsManager::FROM0_FILE_NAME;
            if (saveLevelStats || (sessionsToSave.has_value() && generalPath.exists())) {
                if (saveLevelStats) {
                    auto generalJson = file::readJson(generalPath);
                    if (generalJson.isErr() || generalJson.unwrap().as<GeneralData>().isErr())
                        return fail("Failed to read general stats for backup");
                }

                progress(0.2f, "Copying general data");
                auto copyResult = asp::fs::copy(generalPath, backupPath / StatsManager::FROM0_FILE_NAME);
                if (copyResult.isErr())
                    return fail(fmt::format("Failed to copy general data: {}", copyResult.unwrapErr()));
            }

            progress(0.4f, "Copying level metadata");
            auto metadataCopy = asp::fs::copy(metadataPath, backupPath / StatsManager::METADATA_FILE_NAME);
            if (metadataCopy.isErr())
                return fail(fmt::format("Failed to copy metadata: {}", metadataCopy.unwrapErr()));
            progress(0.5f, "Level metadata copied");
            if (checkCancelled())
                return Err("Save process cancelled");

            if (sessionsToSave.has_value() && sessionsToSave.value() >= -1) {
                auto sessionsBackupPath = backupPath / StatsManager::SESSIONS_DIR_NAME;
                auto sessionsDirResult = geode::utils::file::createDirectoryAll(sessionsBackupPath);
                if (sessionsDirResult.isErr())
                    return fail(fmt::format("Failed to create backup sessions folder: {}", sessionsDirResult.unwrapErr()));

                auto allSessions = StatsManager::getAllSessionTimesForLevel(key);
                std::vector<long long> sessionTimes(allSessions.begin(), allSessions.end());
                std::sort(sessionTimes.begin(), sessionTimes.end(), std::greater<>());

                auto numToSave = sessionsToSave.value() == -1 ? static_cast<int>(sessionTimes.size()) : sessionsToSave.value();
                numToSave = std::min<int>(numToSave, static_cast<int>(sessionTimes.size()));
                for (int i = 0; i < numToSave; i++) {
                    auto sessionProgress = 0.5f + 0.45f * static_cast<float>(i + 1)
                        / static_cast<float>(std::max(1, numToSave));
                    progress(
                        sessionProgress,
                        fmt::format("Copying session {} of {}", i + 1, numToSave)
                    );
                    if (checkCancelled())
                        return Err("Save process cancelled");

                    auto sessionPath = sourceRoot / StatsManager::SESSIONS_DIR_NAME /
                        (std::to_string(sessionTimes[i]) + ".dt");
                    auto sessionJson = file::readJson(sessionPath);
                    if (sessionJson.isErr() || sessionJson.unwrap().as<Session>().isErr())
                        return fail(fmt::format("Failed to read session {}", sessionTimes[i]));

                    auto sessionCopy = asp::fs::copy(
                        sessionPath,
                        sessionsBackupPath / (std::to_string(sessionTimes[i]) + ".dt")
                    );
                    if (sessionCopy.isErr())
                        return fail(fmt::format("Failed to copy session {}: {}", sessionTimes[i], sessionCopy.unwrapErr()));
                }
            }

            if (checkCancelled())
                return Err("Save process cancelled");

            if (maxBackupAmount.has_value()) {
                progress(0.97f, "Applying backup retention");
                auto backups = StatsManager::getBackupsCount(key);
                while (backups.size() > maxBackupAmount.value()) {
                    auto oldestBackup = *backups.begin();
                    auto deleteResult = StatsManager::deleteBackup(key, oldestBackup);
                    if (deleteResult.isErr())
                        log::error("Failed to remove old backup {}: {}", oldestBackup, deleteResult.unwrapErr());
                    backups.erase(oldestBackup);
                }
            }

            progress(0.98f, "Backup files saved");
            return Ok();
        },
        [showNotifications, onComplete = std::move(onComplete)]() mutable {
            if (showNotifications)
                Notification::create("Created backup successfully!", NotificationIcon::Success)->show();
            if (onComplete)
                onComplete();
        },
        [showNotifications](const std::string&) {
            if (showNotifications)
                Notification::create("Failed to create backup!", NotificationIcon::Error)->show();
        }
    );

    if (queued.isErr()) {
        log::error("Failed to queue backup for level {}: {}", key, queued.unwrapErr());
        if (showNotifications)
            Notification::create("Failed to create backup!", NotificationIcon::Error)->show();
        return 0;
    }
    return queued.unwrap();
}

void StatsManager::createFilesIfNeeded(std::string_view levelKey) {
    (void)geode::utils::file::createDirectory(getSavesFolderPath());

    auto levelSaveFilePath = getSavesFolderPath() / std::string(levelKey);

    auto lvlSavesDirRes = geode::utils::file::createDirectory(levelSaveFilePath);
    if (lvlSavesDirRes.isErr()) {
        auto const& error = lvlSavesDirRes.unwrapErr();
        if (error.value() != geode::utils::file::FileError::AspError || error.m_error.kind() != asp::fs::ErrorKind::AlreadyExists) {
            log::error("failed to create level folder: {}", error);
        }
    }

    createFile((levelSaveFilePath / METADATA_FILE_NAME), LevelMetadata{});
    createFile((levelSaveFilePath / FROM0_FILE_NAME), GeneralData{});
    (void)geode::utils::file::createDirectory((levelSaveFilePath / SESSIONS_DIR_NAME));
}

void StatsManager::createFile(const asp::fs::Path& path, std::optional<matjson::Value> jsonToFill) {
    if (path.exists()) return;

    auto fileRes = asp::fs::File::create(path);

    if (fileRes.isErr()) return;
    auto file = std::move(fileRes).unwrap();
    
    if (jsonToFill.has_value())
        auto _ = file.write(jsonToFill.value().dump(matjson::NO_INDENTATION));
    file.close();
}

void StatsManager::setCurrentLevel(GJGameLevel* const& level) {
    currentLevel = level;

    if (level == nullptr) {
        currentFrom0 = GeneralData{};
        currentSession = Session{};
        currentMetadata = LevelMetadata{};
        return;
    }

    auto from0Res = getGeneral(level);
    //auto sessionCount = getAllSessionTimesForLevel(level);
    //auto sessionRes = sessionCount.isErr() ? Err(sessionCount.unwrapErr()) : getSession(level, sessionCount.unwrap());
    auto metadataRes = getMetadata(level);

    if (metadataRes.isErr()) {
        currentLevel = nullptr;
        currentFrom0 = std::nullopt;
        currentSession = std::nullopt;
        currentMetadata = std::nullopt;
        log::error("Failed to apply current level stats as main stats ({})", metadataRes.unwrapErr().m_error);
        return;
    }

    if (from0Res.isErr()) {
        if (from0Res.unwrapErr().m_code == 1) {
            auto newF0 = GeneralData{};

            from0Res = Ok(newF0);
        }
        else {
            from0Res = Err(ErrorWithCode("", 3));
            currentFrom0 = std::nullopt;
        }
    }
    
    if (from0Res.isOk())
        currentFrom0 = from0Res.unwrap();

    currentMetadata = metadataRes.unwrap();

}

void StatsManager::logDeath(double percent, bool instantSave) {
    if (currentLevel == nullptr) {
        log::error("Failed to log death");
        return;
    }

    auto parsedPercent = ComplexPercent::fromPercent(percent);
    if (parsedPercent.isErr()) {
        log::error("Failed to log death at invalid percent {}: {}", percent, parsedPercent.unwrapErr());
        return;
    }

    if (instantSave)
        safeCheckCurrF0();

    auto exactPercent = parsedPercent.unwrap();
    const auto bestPercent = exactPercent.asPercent();
    double overallBest = -1;

    if (currentFrom0.has_value()) {
        auto& val = currentFrom0.value();
        ComplexDeathOccurrence occurrence;
        occurrence.m_runEndTimestamp = static_cast<time_t>(getNowSeconds());
        auto recordResult = val.m_deaths.recordDeath(exactPercent, std::nullopt, occurrence);
        if (recordResult.isErr())
            log::error("Failed to record death at {}%: {}", percent, recordResult.unwrapErr());

        if (val.m_newBests.size() != 0) overallBest = *val.m_newBests.rbegin();

        if (bestPercent > overallBest) {
            val.m_newBests.insert(bestPercent);
        }
    }

    auto session = StatsManager::getCurrentSession();
    if (session != nullptr) {
        // log::info("logging death {} to session {}", percentKey, session->m_sessionStartDate);

        int sessionBest = -1;
        if (session->m_data.m_newBests.size() != 0) sessionBest = *session->m_data.m_newBests.rbegin();

        if (bestPercent > sessionBest) {
            session->m_data.m_newBests.insert(bestPercent);
        }
    }

    if (instantSave) {
        if (currentFrom0.has_value()) {
            (void)StatsManager::setGeneral(currentFrom0.value(), currentLevel);
        }
        if (session) {
            (void)StatsManager::setSession(*session, currentLevel, session->m_sessionStartDate, true);
        }
    }
}

void StatsManager::logDeaths(const std::vector<double>& percents) {
    if (currentLevel == nullptr) {
        log::error("Failed to log deaths");
        return;
    }

    safeCheckCurrF0();

    for (int i = 0; i < percents.size(); i++)
    {
        logDeath(percents[i], false);
    }

    auto session = StatsManager::getCurrentSession();

    if (currentFrom0.has_value()) {
        (void)StatsManager::setGeneral(currentFrom0.value(), currentLevel);
    }
    if (session) {
        //log::info("session does exist");
        (void)StatsManager::setSession(*session, currentLevel, session->m_sessionStartDate, true);
    }
}

void StatsManager::logRun(const Run& run, bool instantSave) {
    if (currentLevel == nullptr || !run.m_start.has_value()) {
        log::error("Failed to log run");
        return;
    }

    auto startPercent = ComplexPercent::fromPercent(run.m_start.value());
    auto endPercent = ComplexPercent::fromPercent(run.m_end);
    if (startPercent.isErr() || endPercent.isErr()) {
        log::error("Failed to log run with invalid percentages");
        return;
    }

    if (instantSave)
        safeCheckCurrF0();

    const auto recordedAt = static_cast<time_t>(getNowSeconds());
    ComplexDeathOccurrence occurrence;
    occurrence.m_runStartTimestamp = run.m_startTimestamp;
    if (!occurrence.m_runStartTimestamp.has_value()) {
        log::warn("Run start timestamp is missing; using the logging time");
        occurrence.m_runStartTimestamp = recordedAt;
    }
    occurrence.m_runEndTimestamp = run.m_endTimestamp.value_or(recordedAt);
    occurrence.m_cheated = run.m_cheated;

    auto session = StatsManager::getCurrentSession();
    if (session != nullptr) {
        // log::info("logging run {}-{} to session {}", run.m_start.value(), run.m_end, session->m_sessionStartDate);
    }

    if (currentFrom0.has_value()) {
        auto& val = currentFrom0.value();
        auto recordResult = val.m_runs.recordDeath(
            endPercent.unwrap(),
            startPercent.unwrap(),
            occurrence
        );
        if (recordResult.isErr())
            log::error("Failed to record run: {}", recordResult.unwrapErr());
    }
    
    if (instantSave) {
        if (currentFrom0.has_value()) {
            (void)StatsManager::setGeneral(currentFrom0.value(), currentLevel);
        }
        if (session) {
            (void)StatsManager::setSession(*session, currentLevel, session->m_sessionStartDate, true);
        }
    }
}

void StatsManager::logRuns(const std::vector<Run>& runs) {
    if (currentLevel == nullptr) {
        log::error("Failed to log runs");
        return;
    }

    safeCheckCurrF0();

    for (int i = 0; i < runs.size(); i++)
    {
        logRun(runs[i], false);
    }

    auto session = StatsManager::getCurrentSession();

    if (currentFrom0.has_value()) {
        (void)StatsManager::setGeneral(currentFrom0.value(), currentLevel);
    }
    if (session) {
        //log::info("session does exist r");
        (void)StatsManager::setSession(*session, currentLevel, session->m_sessionStartDate, true);
    }
}

bool StatsManager::safeCheckCurrF0() {
    auto from0Res = getGeneral(currentLevel);
    if (from0Res.isErr() && from0Res.unwrapErr().m_code != 1) {
        currentFrom0 = std::nullopt;
        Notification::create(fmt::format("Death Tracker cant save! {}", from0Res.unwrapErr().m_error), NotificationIcon::Error)->show();
        return false;
    }
    else if (from0Res.isErr()) {
        return true;
    }
    
    if (!currentFrom0.has_value()) {
        currentFrom0 = from0Res.unwrap();
    }
    return true;
}

/* utility functions
===================== */
long long StatsManager::getNowSeconds() {
    auto now = std::chrono::system_clock::now();
    return std::chrono::time_point_cast<std::chrono::seconds>(now).time_since_epoch().count();
}

Result<std::string> StatsManager::getLevelKey(GJGameLevel* const& level) {
	if (!level) return Err("invalid level!");

	std::string levelId;

    if (level->m_levelType == GJLevelType::Editor) {
        auto idRes = EditorIDs::getID(level);
        levelId += std::to_string(idRes);
    }
    else {
        levelId += std::to_string(level->m_levelID.value());
    }

	// local level postfix
	if (level->m_levelType == GJLevelType::Main)
		levelId += "-local";

    if (level->m_levelType == GJLevelType::Editor)
		levelId += "-editor";

	// daily/weekly postfix
	if (level->m_dailyID > 0)
		levelId += "-daily";

	// gauntlet level postfix
	if (level->m_gauntletLevel)
		levelId += "-gauntlet";

	return Ok(levelId);
}

Result<Run> StatsManager::splitRunKey(std::string_view runKey) {
    if (runKey.empty())
        return Err("Invalid run key!");

    auto separator = runKey.find('-', runKey.starts_with('-') ? 1 : 0);
    std::optional<double> start = std::nullopt;
    double end = 0;

    if (separator == std::string_view::npos) {
        GEODE_UNWRAP_INTO(end, geode::utils::numFromString<double>(runKey));
    }
    else {
        GEODE_UNWRAP_INTO(double startRes, geode::utils::numFromString<double>(runKey.substr(0, separator)));
        start = startRes;
        GEODE_UNWRAP_INTO(end, geode::utils::numFromString<double>(runKey.substr(separator + 1)));
    }

    Run r;
    r.m_start = start;
    r.m_end = end;

    return Ok(r);
}

Result<std::string> StatsManager::createRunKey(const Run& runKey, bool roundToInt) {
    if (runKey.m_start == std::nullopt) {
        return Ok(fmt::format("{}", roundToInt ? static_cast<int>(runKey.m_end) : runKey.m_end));
    }
    else if (runKey.m_start.value() >= 0) {
        return Ok(fmt::format("{}-{}", roundToInt ? static_cast<int>(runKey.m_start.value()) : runKey.m_start.value(), roundToInt ? static_cast<int>(runKey.m_end) : runKey.m_end));
    }

    return Err("Bad percentages");
}

Session* StatsManager::getCurrentSession() {
    if (currentLevel == nullptr) {
        log::error("Failed to get session");
        return nullptr;
    }

    auto currentSession = StatsManager::currentSession.has_value() ? &StatsManager::currentSession.value() : nullptr;
    // log::info("getting curr session {}", currentSession == nullptr ? "session is null" : std::to_string(currentSession->m_sessionStartDate));

    auto levelKeyRes = StatsManager::getLevelKey(currentLevel);

    //log::info("scheduled new session ? {}", m_scheduleCreateNewSession);

    if (levelKeyRes.isErr()) return currentSession;

    //log::info("a");
    
    auto sessionsCount = getAllSessionTimesForLevel(levelKeyRes.unwrap());

    // new sessions can be scheduled
    // and are created when the player dies
    if (!sessionsCount.size() && !m_scheduleCreateNewSession) return nullptr;

    if (!m_scheduleCreateNewSession && (currentSession == nullptr || currentSession->m_sessionStartDate == 0)) {
        auto latestSession = StatsManager::getSession(currentLevel, *std::prev(sessionsCount.end()));
        if (latestSession.isErr()) {
            log::error("failed to load latest session! current session is dysfunctional");
            StatsManager::currentSession = std::nullopt;
            currentSession = nullptr;
        }
        else {
            StatsManager::currentSession = latestSession.unwrap();
        }
    }

    if (!m_scheduleCreateNewSession) return currentSession;
    //log::info("c");
    m_scheduleCreateNewSession = false;

    // the user has played the level
    // if a new session is created
    m_playedLevels.insert(levelKeyRes.unwrap());

    // create the new session
    auto session = Session {
        .m_lastPlayed = -1,
        .m_sessionStartDate = StatsManager::getNowSeconds(),
        .m_data = GeneralData{
            .m_deaths = {},
            .m_runs = {},
            .m_newBests = {}
        }
    };

    if (setSession(session, currentLevel, session.m_sessionStartDate, true).isErr()) {
        log::error("Failed to create new session");
        return currentSession;
    }

    StatsManager::currentSession = session;
    auto syncResult = setSession(
        StatsManager::currentSession.value(),
        currentLevel,
        StatsManager::currentSession->m_sessionStartDate,
        false
    );
    if (syncResult.isErr())
        log::error("Failed to sync RobTop session data when creating session: {}", syncResult.unwrapErr());

    auto meta = getMetadata(currentLevel).unwrapOrDefault();

    for (const auto& linked : meta.m_linkedLevels)
    {
        if (linked == levelKeyRes.unwrap() || m_playedLevels.contains(linked)) continue;

        m_playedLevels.insert(linked);

        if (setSession(session, linked, session.m_sessionStartDate, true).isErr()) {

        }
    }
    
    return currentSession;
}

void StatsManager::scheduleCreateNewSession(const bool& scheduled) {
    if (currentLevel == nullptr) {
        log::error("Failed to get session");
        return;
    }

    m_scheduleCreateNewSession = scheduled;
}

bool StatsManager::hasPlayedLevel() {
    if (currentLevel == nullptr) {
        log::error("Failed to check if level has been played");
        return false;
    }
    
    auto levelKeyRes = StatsManager::getLevelKey(currentLevel);

    if (levelKeyRes.isErr()) return false;

    return m_playedLevels.contains(levelKeyRes.unwrap());
}

/* internal functions
======================= */

Result<> StatsManager::deleteLevelStats(std::string_view levelKey) {
    GEODE_UNWRAP(flushPendingSaves());
    auto levelSaveFilePath = getSavesFolderPath() / std::string(levelKey);

    if (levelSaveFilePath.isDir()) {
        auto res = asp::fs::removeDirAll(levelSaveFilePath);
        if (res.isErr()) return Err("Failed to delete stats folder: {}", res.unwrapErr());
        return Ok();
    }

    return Err("Cant delete stats because level save file does not exist: " + levelSaveFilePath.string());
}

Result<> StatsManager::deleteBackup(std::string_view levelKey, long long backupName) {
    auto levelSaveFilePath = getSavesFolderPath() / std::string(levelKey) / StatsManager::BACKUPS_DIR_NAME / std::to_string(backupName);

    if (levelSaveFilePath.isDir()) {
        auto res = asp::fs::removeDirAll(levelSaveFilePath);
        if (res.isErr()) return Err("Failed to delete backup {}: {}", backupName, res.unwrapErr());
        return Ok();
    }

    return Err("Cant delete backup because level save file does not exist: " + levelSaveFilePath.string());
}

Result<> StatsManager::deleteAllSessions(std::string_view levelKey) {
    GEODE_UNWRAP(flushPendingSaves());
    auto levelSaveFilePath = getSavesFolderPath() / std::string(levelKey) / StatsManager::SESSIONS_DIR_NAME;

    if (levelSaveFilePath.isDir()) {
        auto res = asp::fs::removeDirAll(levelSaveFilePath);
        if (res.isErr()) return Err("Failed to delete sessions folder: {}", res.unwrapErr());
        return Ok();
    }

    return Err("Cant delete sessions because level save file does not exist: " + levelSaveFilePath.string());
}

Result<std::tuple<NewBests, int>> StatsManager::calcNewBests(GJGameLevel* const& level) {
    NewBests newBests{};
    std::stringstream bestsStream(level->m_personalBests);
    std::string currentBest;
    int currentPercent = 0;

    while (std::getline(bestsStream, currentBest, ',')) {
        GEODE_UNWRAP_INTO(auto tempPercent, geode::utils::numFromString<int>(currentBest));
        
        currentPercent += tempPercent;
        newBests.insert(currentPercent);
    }

    return Ok(std::make_tuple(newBests, currentPercent));
}

std::string StatsManager::getFont(const int& fontID) {
    for (int i = 0; i < m_AllFontsMap.size(); i++)
    {
        if (i == fontID)
            return m_AllFontsMap[i];
    }
    return m_AllFontsMap[1];
}

std::string StatsManager::getFontName(const int& fontID) {
    for (int i = 0; i < m_AllFontsMap.size(); i++)
    {
        if (i == fontID) {
            std::string fontName;

            if (i == 0)
                fontName = "Big Font";
            else if (i == 1)
                fontName = "Chat Font";
            else if (i == 2)
                fontName = "Gold Font";
            else {
                fontName = "Font " + std::to_string(i - 2);
            }

            return fontName;
        }
    }
    return "Chat Font";
}

std::array<std::string, 62> StatsManager::getAllFonts() {
    return m_AllFontsMap;
}

Result<std::vector<std::pair<std::string, LevelMetadata>>> StatsManager::getAllLevels() {
    GEODE_UNWRAP_INTO(auto allLevels, file::readDirectory(getSavesFolderPath()));

    std::vector<std::pair<std::string, LevelMetadata>> toReturn{};

    std::vector<std::string> failedKeys{};

    for (int i = 0; i < allLevels.size(); i++)
    {
        if (allLevels[i].isDir()) {
            auto currentDirNameRes = allLevels[i].filename();
            if (!currentDirNameRes.has_value()) continue;
            auto currentDirName = std::string(currentDirNameRes.value());
            // log::info("Getting level stats for level: {}", currentDirName);

            auto currentLevel = StatsManager::getMetadata(currentDirName);
            if (currentLevel.isErr()) {
                Notification::create(fmt::format("failed getting some levels, errors send in logs.", currentDirName, currentLevel.unwrapErr().m_error), nullptr)->show();
                failedKeys.push_back(currentDirName);
                continue;
            }

            auto stats = currentLevel.unwrap();

            toReturn.push_back(std::make_pair(currentDirName, stats));
        }
    }

    if (failedKeys.size()) {
        log::warn("Failed loading some level! failed level keys are:");
        log::warn("------------");

        for (const auto& failedKey : failedKeys)
            log::warn("- {}", failedKey);
        
        log::warn("------------");
        log::warn("Make sure to check these levels and revert to their backups if possible!");
    }
    
    return Ok(toReturn);
}

std::pair<std::string, std::string> StatsManager::splitLevelKey(std::string_view levelKey) {
    auto levelKeySplit = string::split(levelKey, "-");

    std::pair<std::string, std::string> toReturn;

    toReturn.first = levelKeySplit[0];

    if (levelKeySplit.size() == 2) {
        toReturn.second = levelKeySplit[1];
    }
    else {
        toReturn.second = "online";
    }

    return toReturn;
}

int StatsManager::getDifficulty(GJGameLevel* const& level) {
    if (level->m_autoLevel)
        return -1;

    if (level->m_ratingsSum != 0)
        if (level->m_demon == 1) {
            int fixedNum = level->m_demonDifficulty;
            // Demon difficulty values in GD are offset by 2 (e.g., 3 = Easy, 4 = Medium)
            if (fixedNum >= 3)
                fixedNum -= 2;

            return 6 + fixedNum;
        }
        else {
            return level->m_ratingsSum / level->m_ratings;
        }
    else 
        return 0;
}

int StatsManager::getCursorPosition(geode::Label* const& text, geode::Label* const& cursor) {
    if (text->getString() == nullptr) return -1;
    if (text->getString()[0] == '\0') return -1;

    std::string tempS = text->getString();
    if (tempS == " ") return 0;

    int index = -1;

    for (const auto& node : CCArrayExt<CCNode*>(text->getChildren()))
    {
        if (node->isVisible()) {
            index++;

            if (node->getParent()->convertToWorldSpace(node->getPosition()).x > cursor->getParent()->convertToWorldSpace(cursor->getPosition()).x)
                return index;
        }
    }
    
    return index + 1;
}

bool StatsManager::isKeyInIndex(std::string_view s, const int& index, std::string_view key) {
    if (index + key.length() > s.length()) return false;

    return s.substr(index, key.length()) == key;
}

std::string StatsManager::workingTime(long long value) {
    if(value < 0) return fmt::format("NA ({})", value);
    if(value == 0) return "NA";

    int hours = value / 3600;
    int minutes = (value % 3600) / 60;
    int seconds = value % 60;

    std::ostringstream stream;
    if(hours > 0) stream << hours << "h ";
    if(minutes > 0) stream << minutes << "m ";
    stream << seconds << "s";

    return stream.str();
}

std::string StatsManager::workingTime(uint64_t nanoseconds) {
    if (nanoseconds == 0) return "NA";

    uint64_t totalSeconds = nanoseconds / 1'000'000'000ULL;

    uint64_t hours = totalSeconds / 3600;
    uint64_t minutes = (totalSeconds % 3600) / 60;
    uint64_t seconds = totalSeconds % 60;

    std::ostringstream stream;
    if (hours > 0) stream << hours << "h ";
    if (minutes > 0) stream << minutes << "m ";
    stream << seconds << "s";

    return stream.str();
}

void StatsManager::updateCurrentSessionLastPlayed() {
    if (currentLevel == nullptr) {
        log::error("Failed to update current session last played");
        return;
    }

    auto session = StatsManager::getCurrentSession();
    if (!session) return;

    auto now = StatsManager::getNowSeconds();
    session->m_lastPlayed = now;

    (void)StatsManager::setSession(*session, currentLevel, session->m_sessionStartDate, true);
}

GJGameLevel* StatsManager::getCurrentLevel() {
    return StatsManager::currentLevel;
}

Result<std::set<long long>> StatsManager::getAllSessionTimesForLevel(GJGameLevel* const level) {
    GEODE_UNWRAP_INTO(auto levelKey, StatsManager::getLevelKey(level));
    return Ok(getAllSessionTimesForLevel(levelKey));
}

std::set<long long> StatsManager::getAllSessionTimesForLevel(const std::string& levelKey) {
    return getAllSessionTimesForLevel(getSavesFolderPath() / levelKey);
}

std::set<long long> StatsManager::getAllSessionTimesForLevel(const asp::fs::Path& path) {
    auto levelSaveFilePath = path / StatsManager::SESSIONS_DIR_NAME;

    if (!levelSaveFilePath.exists()) return {};

    std::set<long long> toReturn{};

    auto dirIteratorRes = asp::fs::iterDir(levelSaveFilePath);

    if (dirIteratorRes.isErr()) return {};

    for (const auto& entryRes : dirIteratorRes.unwrap()) {
        if (entryRes.isErr()) continue;
        auto entry = entryRes.unwrap();

        if (!entry.isFile() || entry.path.extension() != "dt") continue;

        auto filenameRes = entry.path.filename();

        if (!filenameRes.has_value()) continue;

        auto numRes = geode::utils::numFromString<long long>(filenameRes.value());
        if (numRes.isErr()) continue;

        toReturn.insert(numRes.unwrap());
    }

    return toReturn;
}

std::set<long long> StatsManager::getBackupsCount(std::string_view levelKey) {
    auto levelSaveFilePath = getSavesFolderPath() / std::string(levelKey) / StatsManager::BACKUPS_DIR_NAME;

    if (!levelSaveFilePath.exists()) return {};

    std::set<long long> toReturn{};

    auto dirIteratorRes = asp::fs::iterDir(levelSaveFilePath);

    if (dirIteratorRes.isErr()) return {};

    for (const auto& entryRes : dirIteratorRes.unwrap()) {
        if (entryRes.isErr()) continue;
        auto entry = entryRes.unwrap();

        if (!entry.isDir()) continue;

        auto dirnameRes = entry.path.filename();
        if (!dirnameRes.has_value()) continue;

        auto numRes = geode::utils::numFromString<long long>(dirnameRes.value());
        if (numRes.isErr()) continue;

        toReturn.insert(numRes.unwrap());
    }

    return toReturn;
}

uintmax_t StatsManager::getBackupFileSize(std::string_view levelKey, long long backupName) {
    auto levelSaveFilePath = getSavesFolderPath() / std::string(levelKey) / StatsManager::BACKUPS_DIR_NAME / std::to_string(backupName);

    if (!levelSaveFilePath.exists()) return 0;

    auto dirIteratorRes = asp::fs::iterDirRecursive(levelSaveFilePath);

    if (dirIteratorRes.isErr()) return 0;

    uintmax_t totalSize = 0;

    for (const auto& entryRes : dirIteratorRes.unwrap()) {
        if (entryRes.isErr()) continue;
        auto entry = entryRes.unwrap();
        
        if (!entry.isFile()) continue;

        auto fileSizeRes = asp::fs::fileSize(entry.path);
        if (fileSizeRes.isErr()) continue;

        totalSize += fileSizeRes.unwrap();
    }

    return totalSize;
}

Result<> StatsManager::reveretBackupSessions(std::string_view levelKey, long long backupName) {
    auto bakupSessionDirPath = getSavesFolderPath() / std::string(levelKey) / StatsManager::BACKUPS_DIR_NAME / std::to_string(backupName) / StatsManager::SESSIONS_DIR_NAME;
    auto sessionDirPath = getSavesFolderPath() / std::string(levelKey) / StatsManager::SESSIONS_DIR_NAME;

    if (!bakupSessionDirPath.exists()) return Err("No sessions backup found!");
    GEODE_UNWRAP(flushPendingSaves());

    if (sessionDirPath.exists()) {
        auto removeRes = asp::fs::removeDirAll(sessionDirPath);
        if (removeRes.isErr()) return Err("Failed to delete current sessions folder: {}", removeRes.unwrapErr());
    }

    auto copyRes = asp::fs::copy(bakupSessionDirPath, sessionDirPath);
    if (copyRes.isErr()) return Err("Failed to revert sessions: {}", copyRes.unwrapErr());

    return Ok();
}

Result<> StatsManager::convertV2SaveToV3(std::string_view levelKey) {
    log::info("converting V2 save to V3...");

    if (!getSavesFolderPath().exists()) return Err("No levels directory found");

    auto ownedLevelKey = std::string(levelKey);
    auto v2Path = getSavesFolderPath() / (ownedLevelKey + ".json");

    if (!v2Path.exists()) return Err("V2 level file doesnt exist!");
    
    auto res = file::readJson(v2Path);
    GEODE_UNWRAP_INTO(auto json, res);
    
    auto statsRes = json.as<V2LevelStats>();

    if (statsRes.isErr()) return Err("Error parsing V2 json!");

    auto stats = statsRes.unwrap();

    auto v3Meta = LevelMetadata{};
    std::map<int, int> runsMap{};
    bool showAnyRun = false;
    for (const auto& percent : stats.m_RunsToSave)
    {
        if (percent == -1) {
            showAnyRun = true;
            continue;
        }

        runsMap.insert({percent, percent});
    }
    v3Meta.m_runsToShow = runsMap;
    v3Meta.m_showAnyRun = showAnyRun;
    std::set<std::string> linkedLevelsSet(stats.m_LinkedLevels.begin(), stats.m_LinkedLevels.end());
    v3Meta.m_linkedLevels = linkedLevelsSet;
    v3Meta.m_levelName = stats.m_levelName;
    v3Meta.m_attempts = stats.m_attempts;
    v3Meta.m_difficulty = stats.m_difficulty;
    v3Meta.m_hideUpto = stats.m_hideUpto;

    if (setMetadata(v3Meta, ownedLevelKey).isErr()) return Err("Failed to write V3 meta!");

    auto v3General = GeneralData{};
    auto deathsResult = ComplexDeathMap::fromLegacy(stats.m_deaths, false);
    if (deathsResult.isErr())
        return Err("Failed converting V2 deaths: {}", deathsResult.unwrapErr());
    auto runsResult = ComplexDeathMap::fromLegacy(stats.m_runs, true);
    if (runsResult.isErr())
        return Err("Failed converting V2 runs: {}", runsResult.unwrapErr());
    v3General.m_deaths = std::move(deathsResult).unwrap();
    v3General.m_runs = std::move(runsResult).unwrap();
    v3General.m_newBests = stats.m_newBests;

    if (setGeneral(v3General, ownedLevelKey).isErr()) return Err("Failed to write V3 general!");

    for (const auto& v2session : stats.m_sessions) {
        auto v3Session = Session{};

        v3Session.m_ownerLevelKey = ownedLevelKey;
        v3Session.m_lastPlayed = v2session.m_lastPlayed;
        auto sessionDeathsResult = ComplexDeathMap::fromLegacy(v2session.m_deaths, false);
        if (sessionDeathsResult.isErr())
            return Err("Failed converting V2 session deaths: {}", sessionDeathsResult.unwrapErr());
        auto sessionRunsResult = ComplexDeathMap::fromLegacy(v2session.m_runs, true);
        if (sessionRunsResult.isErr())
            return Err("Failed converting V2 session runs: {}", sessionRunsResult.unwrapErr());
        v3Session.m_data.m_deaths = std::move(sessionDeathsResult).unwrap();
        v3Session.m_data.m_runs = std::move(sessionRunsResult).unwrap();
        v3Session.m_data.m_newBests = v2session.m_newBests;
        v3Session.m_sessionStartDate = v2session.m_sessionStartDate;
        v3Session.m_legacyData = v3Session.m_data;

        if (setSession(v3Session, ownedLevelKey, v3Session.m_sessionStartDate, false).isErr()) return Err("Failed to write V3 session! session sd: {}", v3Session.m_sessionStartDate);
    }

    auto flushResult = flushPendingSaves();
    if (flushResult.isErr())
        return Err("Failed to finish V3 save before removing V2 data: {}", flushResult.unwrapErr());

    auto removeV2PathRes = asp::fs::remove(v2Path);
    if (removeV2PathRes.isErr()) return Err("Failed to erase old data: {}", removeV2PathRes.unwrapErr());

    auto backupPath = getSavesFolderPath() / (ownedLevelKey + ".deathsBackup");

    if (backupPath.exists()) {
        auto removeBackupRes = asp::fs::remove(backupPath);
        if (removeBackupRes.isErr()) return Err("Failed to delete backup old data: {}", removeBackupRes.unwrapErr());
    }

    return Ok();
}

std::vector<std::string> StatsManager::allV2FileLevelKeys() {
    if (!getSavesFolderPath().exists()) return {};
    
    std::vector<std::string> toReturn{};

    auto dirIterRes = asp::fs::iterDir(getSavesFolderPath());
    if (dirIterRes.isErr()) return {};

    for (const auto& entryRes : dirIterRes.unwrap()) {
        if (entryRes.isErr()) continue;
        auto entry = entryRes.unwrap();

        if (!entry.isFile() || entry.path.extension() != "json") continue;

        auto stemRes = entry.path.stem();
        if (!stemRes.has_value()) continue;

        toReturn.push_back(std::string(stemRes.value()));
    }

    return toReturn;
}

std::vector<std::string> StatsManager::allV3FileLevelKeys() {
    std::vector<std::string> toReturn{};

    auto dirIterRes = asp::fs::iterDir(getSavesFolderPath());
    if (dirIterRes.isErr()) return {};

    for (const auto& entryRes : dirIterRes.unwrap()) {
        if (entryRes.isErr()) continue;
        auto entry = entryRes.unwrap();

        if (!entry.isDir()) continue;

        auto stemRes = entry.path.stem();
        if (!stemRes.has_value()) continue;

        toReturn.push_back(std::string(stemRes.value()));
    }

    return toReturn;
}

bool StatsManager::transferPlaytimeFromPT(GJGameLevel* level) {
    auto data = getLevelData(level);

    return transferPlaytimeFromPT(data, level);
}

bool StatsManager::transferPlaytimeFromPT(geode::Result<LevelData, ErrorWithCode>& data, GJGameLevel* level) {
    std::string lvlID = level->m_levelType == GJLevelType::Editor ? fmt::format("Editor-{}", EditorIDs::getID(level)) : std::to_string(level->m_levelID.value());

    auto parentPathRes = Mod::get()->getSaveDir().parent();
    if (!parentPathRes.has_value()) return false;

    auto ptPath = parentPathRes.value() / "nanew.playtime-tracker" / "data" / (lvlID + ".json");

    if (!ptPath.exists()) return false;

    auto lvlKeyRes = StatsManager::getLevelKey(level);
    if (lvlKeyRes.isErr()) return false;
    auto lvlKey = lvlKeyRes.unwrap();

    if (data.isErr()) {
        LevelData newData;
        newData.m_levelKey = lvlKey;
        data = Ok(newData);
    }

    auto& stats = data.unwrap();

    if (stats.m_metadata.m_hasGottenDataFromPT) {
        Save::setLevelWasPTTransferred(lvlKey);
        return false;
    }

    if (Save::getLevelWasPTTransferred(lvlKey)) return false;

    Save::setLevelWasPTTransferred(lvlKey);
    (void)StatsManager::setMetadata(stats.m_metadata, stats.m_levelKey);

    auto ptObj = file::readFromJson<matjson::Value>(ptPath).unwrapOrDefault();

    if (ptObj.isNull()) return true;

    uint64_t overallPT = 0;

    for (auto session : ptObj["sessions"]) {
        if (!session[0][0].isNumber()) continue;

        for (const auto& dtSession : stats.m_sessionNames) {
            if (dtSession != session[0][0].as<long long>().unwrap()) continue;

            auto realSessRes = StatsManager::getSession(stats.m_levelKey, dtSession);
            if (realSessRes.isErr()) continue;
            auto realSess = realSessRes.unwrap();

            for (const auto& ptPair : session) {

                auto endT = ptPair[1].as<long long>();
                auto startT = ptPair[0].as<long long>();
                if (endT.isErr() || startT.isErr()) continue;

                realSess.m_data.m_playtimeGeneral.m_playtimeF0 += (endT.unwrap() - startT.unwrap()) * 1000000000LL;

                break;
            }

            (void)StatsManager::setSession(realSess, stats.m_levelKey, dtSession, false);
        }

        //log::info("found playtime for level");

        for (auto ptPair : session) {

            //log::info("adding session");

            auto endT = ptPair[1].as<long long>();
            auto startT = ptPair[0].as<long long>();
            if (endT.isErr() || startT.isErr()) continue;

            overallPT += (endT.unwrap() - startT.unwrap());
        }
    }

    if (overallPT != 0) {
        if (stats.m_from0.isErr()) {
            GeneralData gData{};
            stats.m_from0 = Ok(gData);
        }

        if (stats.m_from0.isOk()) {
            auto& f0 = stats.m_from0.unwrap();
            f0.m_playtimeGeneral.m_playtimeF0 += overallPT * 1000000000LL;

            (void)StatsManager::setGeneral(f0, stats.m_levelKey);
        }
    }

    return true;
}

// data collection for user count idea idk if i can add this yet :(
// void StatsManager::logGameOpening() {
//     std::string platform = "Unknown";
    
//     #ifdef GEODE_IS_WINDOWS
//         platform = "Windows";
//     #elif defined(GEODE_IS_ANDROID)
//         platform = "Android";
//     #elif defined(GEODE_IS_MACOS)
//         platform = "MacOS";
//     #elif defined(GEODE_IS_IOS)
//         platform = "iOS";
//     #endif

//     matjson::Value payload{};
//     payload["platform"] = platform;
    
//     auto req = web::WebRequest();
//     req.bodyJSON(payload);
//     async::spawn(req.post("https://api.abb2k.me/v1/log-opening"), [](web::WebResponse response) {
//         if (response.ok()) {
//             log::info("Request Good");

//             auto res = response.string();
//             if (res.isOk()) {
//                 log::info("aa {}", res.unwrap());
//             }
//         }
//         else {
//             log::info("Request Bad");
//         }
//     });
// }

void StatsManager::mergeMapsAdd(Deaths& target, const ComplexDeathMap& source) {
    mergeMapsAdd(target, source.toLegacyDeaths());
}

void StatsManager::mergeMapsAdd(ComplexDeathMap& target, const ComplexDeathMap& source) {
    auto result = target.merge(source);
    if (result.isErr())
        log::error("Failed to merge death maps: {}", result.unwrapErr());
}

void StatsManager::mergeDeathMapsByMaximum(ComplexDeathMap& target, const ComplexDeathMap& source) {
    for (const auto& [key, incoming] : source.m_records) {
        auto [it, inserted] = target.m_records.try_emplace(key, incoming);
        if (inserted)
            continue;

        auto& existing = it->second;
        existing.m_deaths = std::max(existing.m_deaths, incoming.m_deaths);
        for (const auto& occurrence : incoming.m_occurrences) {
            auto alreadyPresent = std::any_of(
                existing.m_occurrences.begin(),
                existing.m_occurrences.end(),
                [&occurrence](const ComplexDeathOccurrence& existingOccurrence) {
                    return existingOccurrence.m_runStartTimestamp == occurrence.m_runStartTimestamp && existingOccurrence.m_runEndTimestamp == occurrence.m_runEndTimestamp && existingOccurrence.m_cheated == occurrence.m_cheated;
                }
            );
            if (!alreadyPresent)
                existing.m_occurrences.push_back(occurrence);
        }
        existing.m_deaths = std::max(existing.m_deaths, static_cast<uint64_t>(existing.m_occurrences.size()));
    }
}