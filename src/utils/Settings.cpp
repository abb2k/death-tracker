#include "Settings.hpp"

using namespace geode::prelude;

int64_t Settings::getMaxSessionLength() {
    auto sessionMethod = Mod::get()->getSettingValue<std::string>("session-method");
    if (sessionMethod == "Seconds") {
        sessionMethod = "Exit game";
        Mod::get()->setSettingValue("session-method", sessionMethod);
    }

    if (sessionMethod == "Exit level")
        return -2;
    else if (sessionMethod == "Exit game")
        return -1;
    else
        return Mod::get()->getSettingValue<int64_t>("session-length");
}

bool Settings::isCompletedLevelTrackingDisabled() {
    return Mod::get()->getSettingValue<bool>("disable-tracking-completed-levels");
}

bool Settings::getPauseMenuEnabled() {
    return Mod::get()->getSettingValue<bool>("pause-menu");
}

bool Settings::getCompleteMenuEnabled() {
    return Mod::get()->getSettingValue<bool>("complete-menu");
}

float Settings::getGraphPointSize() {
    return static_cast<float>(Mod::get()->getSettingValue<double>("graph-point-size"));
}

asp::fs::Path Settings::getSavePath() {
    return Mod::get()->getSettingValue<asp::fs::Path>("save-path-new");
}

std::optional<int> Settings::getMaxBackupAmount() {
    if (Mod::get()->getSettingValue<bool>("backups-unlimited")) return std::nullopt;

    return Mod::get()->getSettingValue<int>("backups-max-amount");
}

bool Settings::getAutoBackupEnabled() {
    return Mod::get()->getSettingValue<bool>("auto-backups-enabled");
}
bool Settings::getAutoBackupGeneral() {
    return Mod::get()->getSettingValue<bool>("auto-backups-general");
}

std::optional<int> Settings::getAutoBackupSessionAmount() {
    if (Mod::get()->getSettingValue<bool>("auto-backups-sessions-all")) return -1;

    return Mod::get()->getSettingValue<int>("auto-backups-sessions-amount");
}

bool Settings::getAutoBackupAtLvlExit() {
    return Mod::get()->getSettingValue<bool>("auto-backup-at-lvl-exit");
}
bool Settings::getAutoBackupAtDTExit() {
    return Mod::get()->getSettingValue<bool>("auto-backup-at-dt-exit");
}

bool Settings::getSafeMode() {
    return Mod::get()->getSettingValue<bool>("safe-mode-v3");
}

bool Settings::getCheatDetect() {
    return Mod::get()->getSettingValue<bool>("cheat-detect");
}

bool Settings::getDisablePractice() {
    return Mod::get()->getSettingValue<bool>("disable-practice-tracking");
}

bool Settings::is12HourClockFormat() {
    auto clockFormat = Mod::get()->getSettingValue<std::string>("clock-format");

    return clockFormat == "12-hour";
}

int Settings::getDecimalPrecision() {
    return utils::numFromString<int>(Mod::get()->getSettingValue<std::string>("decimal-precision")).unwrapOr(2);
}

bool Settings::getPreloadLinked() {
    return Mod::get()->getSettingValue<bool>("preload-linked");
}

bool Settings::getRobButtons() {
    return Mod::get()->getSettingValue<bool>("rob-buttons");
}

bool Settings::getSaveBarVisibility() {
    return Mod::get()->getSettingValue<bool>("save-bar-visibility");
}