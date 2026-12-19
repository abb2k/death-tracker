#include <utils/Save.hpp>
#include <managers/StatsManager.hpp>
#include <utils/Settings.hpp>

#include <managers/LinkedLevelsCacheManager.hpp>

using namespace geode::prelude;

$execute {
    (void)file::createDirectory(Mod::get()->getSaveDir() / "levels");

    GameEvent(GameEventType::Exiting).listen([]() {
        StatsManager::isGameClosing = true;
        auto flushResult = StatsManager::flushPendingSaves();
        if (flushResult.isErr())
            log::error("Failed to finish Death Tracker saves before shutdown: {}", flushResult.unwrapErr());
        return false;
    }).leak();

    // StatsManager::logGameOpening();

    if (!Save::getLayout().isEmpty())
        Save::setDidInitLayout(true);

    if (!Save::getDidInitLayout()) {
        Save::setLayout(Save::getDefaultLayout());

        Save::setGraphs(Save::getDefaultGraphs());

        Save::setNewBestCustomizations(Save::getDefaultNewBestCustomizations());
        Save::setSessionBestCustomizations(Save::getDefaultSessionBestCustomizations());

        Save::setDidInitLayout(true);
    }

    if (!Save::getDidInitDefaultOverlayLabels()) {
        Save::setOverlayLabels(Save::getDefaultOverlayLabels());
        Save::setDidInitDefaultOverlayLabels(true);
    }

    if (!Save::getDidMigrateBestRunsOverlayLabel()) {
        auto overlayLabels = Save::getOverlayLabels();
        bool changed = false;

        for (auto& label : overlayLabels.m_labels) {
            if (label.m_text != "Best Runs Today: {(d)3b}")
                continue;

            label.m_text = "Best Runs Today: {(d)3bc}";
            changed = true;
        }

        if (changed)
            Save::setOverlayLabels(overlayLabels);
        Save::setDidMigrateBestRunsOverlayLabel(true);
    }

    if (Settings::getPreloadLinked())
        LinkedLevelsCacheManager::getLinkedLevels();
};

$on_mod(Loaded) {
    //load fonts
    auto allFonts = StatsManager::getAllFonts();

    for (int i = 0; i < allFonts.size(); i++)
    {
        auto label = geode::Label::create("abcdefghijclmnopqrstuvwxyz{}-", allFonts[i].c_str());
        label->release();
    }
};