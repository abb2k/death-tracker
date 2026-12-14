#include "DTGJBaseGameLayer.hpp"

#include <hooks/DTPlayLayer.hpp>

#if !defined(GEODE_IS_MACOS)
void DTGJBaseGameLayer::checkpointActivated(CheckpointGameObject* checkpt) {
    GJBaseGameLayer::checkpointActivated(checkpt);

    if (static_cast<GJBaseGameLayer*>(this) == PlayLayer::get()) {
        static_cast<DTPlayLayer*>(PlayLayer::get())->m_fields->m_currentRun.m_end++;
    }
}
#endif

void DTGJBaseGameLayer::handleButton(bool down, int button, bool isPlayer1) {
    auto playLayer = PlayLayer::get();
    if (!playLayer) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
        return;
    }
    auto dtPlayLayer = static_cast<DTPlayLayer*>(playLayer);

    if (down && dtPlayLayer->m_fields->m_hasRespawned && !playLayer->m_player1->m_isDead)
        dtPlayLayer->m_fields->m_startPosAttemptHadClick = true;

    GJBaseGameLayer::handleButton(down, button, isPlayer1);
}