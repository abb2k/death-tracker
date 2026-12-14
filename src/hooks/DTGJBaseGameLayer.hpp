#pragma once

#include <Geode/modify/GJBaseGameLayer.hpp>

class $modify(DTGJBaseGameLayer, GJBaseGameLayer) {
public:
#if !defined(GEODE_IS_MACOS)
    void checkpointActivated(CheckpointGameObject* checkpt);
#endif
    void handleButton(bool down, int button, bool isPlayer1);
};