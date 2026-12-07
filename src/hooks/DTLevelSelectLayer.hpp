#pragma once

#include <Geode/modify/LevelSelectLayer.hpp>

using namespace geode::prelude;

class $modify(DTLevelSelectLayer, LevelSelectLayer) {
public:
    struct Fields {
        Ref<CCMenuItemSpriteExtra> m_dtButton;
        Ref<CCMenuItemSpriteExtra> m_robDTButton;
    };
    
    bool init(int page);

private:
    void openDTLayer(CCObject*);

    void changeButtonVisibility(float);

    std::optional<GJGameLevel*> getLevelForCurrentPage();
};
