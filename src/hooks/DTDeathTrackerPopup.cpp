#include "DTDeathTrackerPopup.hpp"

#include <nodes/DTLayer.hpp>

bool DTDeathTrackerPopup::init(GJGameLevel* p0) {
    if (!DeathTrackerPopup::init(p0)) return false;

    auto switchToAbbBtn = CCMenuItemSpriteExtra::create(
        CCSprite::createWithSpriteFrameName("abb2kDTBtn.png"_spr),
        this,
        menu_selector(DTDeathTrackerPopup::onSwitchToAbb)
    );
    auto switchToAbbMenu = CCMenu::createWithItem(switchToAbbBtn);
    auto winSize = CCDirector::sharedDirector()->getWinSize();
    switchToAbbMenu->setPosition({winSize.width - 5, 5});
    switchToAbbMenu->setContentSize({30, 30});
    switchToAbbMenu->setAnchorPoint({1, 0});
    switchToAbbMenu->setLayout(SimpleAxisLayout::create(Axis::Row));
    switchToAbbMenu->updateLayout();
    this->addChild(switchToAbbMenu);

    return true;
}

void DTDeathTrackerPopup::onSwitchToAbb(CCObject*) {
    DTLayer::create(this->m_level)->show();

    this->onClose(nullptr);
}