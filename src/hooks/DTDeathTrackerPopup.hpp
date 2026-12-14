#pragma once

#include <Geode/modify/DeathTrackerPopup.hpp>

using namespace geode::prelude;

class $modify(DTDeathTrackerPopup, DeathTrackerPopup) {
public:
    bool init(GJGameLevel* p0);
private:
    void onSwitchToAbb(CCObject*);
};