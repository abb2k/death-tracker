#include "DTLevelSelectLayer.hpp"

#include <nodes/DTLayer.hpp>
#include <utils/Settings.hpp>

bool DTLevelSelectLayer::init(int page) {
    if (!LevelSelectLayer::init(page)) return false;

    auto robBtnMenu = getChildByID("info-menu");

    CCPoint robBtnPos = {0, 0};

    schedule(schedule_selector(DTLevelSelectLayer::changeButtonVisibility));

    if (robBtnMenu) {
        m_fields->m_robDTButton = static_cast<CCMenuItemSpriteExtra*>(robBtnMenu->getChildByID("death-tracker-button"));

        if (m_fields->m_robDTButton) {
            robBtnPos = m_fields->m_robDTButton->getPosition();
            m_fields->m_robDTButton->setVisible(false);
            m_fields->m_robDTButton->setEnabled(false);
        }

        robBtnMenu->updateLayout();

        if (Settings::getRobButtons() && m_fields->m_robDTButton) {
            m_fields->m_robDTButton->setVisible(true);
            m_fields->m_robDTButton->setEnabled(true);
            robBtnMenu->updateLayout();
            m_fields->m_robDTButton->setTarget(this, menu_selector(DTLevelSelectLayer::openDTLayer));
            return true;
        }
    }
    else {
        return true;
    }

    auto s = CCSprite::createWithSpriteFrameName("GJ_plainBtn_001.png");
    auto s2 = CCSprite::createWithSpriteFrameName("miniSkull_001.png");
    if (!s || !s2) return true;

    s2->setPosition(s->getContentSize() / 2);
    s->addChild(s2);
    s->setScale(0.75f);
    s->setScale(0.8f);
    m_fields->m_dtButton = CCMenuItemSpriteExtra::create(
        s,
        nullptr,
        this,
        menu_selector(DTLevelSelectLayer::openDTLayer)
    );
    m_fields->m_dtButton->setID("dt-skull-button");
    m_fields->m_dtButton->setZOrder(1);
    m_fields->m_dtButton->setPosition(robBtnPos);

    robBtnMenu->addChild(m_fields->m_dtButton);

    m_fields->m_dtButton->setVisible(getLevelForCurrentPage().has_value());
    m_fields->m_dtButton->setEnabled(getLevelForCurrentPage().has_value());

    return true;
}

void DTLevelSelectLayer::openDTLayer(CCObject*) {

    auto levelOpt = getLevelForCurrentPage();
    if (!levelOpt.has_value()) return;

    auto dtLayer = DTLayer::create(levelOpt.value());
    dtLayer->show();
}

std::optional<GJGameLevel*> DTLevelSelectLayer::getLevelForCurrentPage() {
    if (!m_scrollLayer || !m_scrollLayer->m_dynamicObjects) return std::nullopt;

    int pageCount = m_scrollLayer->m_dynamicObjects->count();
    if (pageCount <= 0) return std::nullopt;

    int realPage;

    if (m_scrollLayer->m_page < 0) {
        int x = std::abs(m_scrollLayer->m_page);

        int remainder = x % pageCount;
        realPage = pageCount - remainder;

        if (realPage == pageCount) realPage = 0;
    }
    else {
        realPage = m_scrollLayer->m_page % pageCount;
    }

    auto level = m_scrollLayer->m_dynamicObjects->objectAtIndex(realPage);

    if (level == nullptr)
        return std::nullopt;

    if (auto lvl = typeinfo_cast<GJGameLevel*>(level)) {
        if (lvl->m_levelID.value() < 0 || lvl->m_levelName.empty()) return std::nullopt;

        return lvl;
    }

    return std::nullopt;
}

void DTLevelSelectLayer::changeButtonVisibility(float) {
    bool hasLevel = getLevelForCurrentPage().has_value();

    if (m_fields->m_dtButton) {
        m_fields->m_dtButton->setVisible(hasLevel);
        m_fields->m_dtButton->setEnabled(hasLevel);
    }

    if (m_fields->m_robDTButton) {
        m_fields->m_robDTButton->setVisible(Settings::getRobButtons() && hasLevel);
    }
}