#include "DTColorPickerPopup.hpp"

#include <actions/CCGradientAction.hpp>

#include <managers/AuthManager.hpp>
#include <utils/RichTextKeys.hpp>
#include <utils/Dev.hpp>

#include <nodes/general/FloatingList.hpp>
#include <nodes/general/SimpleToggler.hpp>

#include <nodes/general/RichTextArea.hpp>

DTColorPickerPopup* DTColorPickerPopup::create(CustomizationData const& data, bool isRGBA) {
    auto ret = new DTColorPickerPopup();
    
    if (ret->init(data, isRGBA)) {
        ret->autorelease();
        return ret;
    }

    delete ret;
    return nullptr;
}

DTColorPickerPopup* DTColorPickerPopup::create(bool isRGBA) {
    CustomizationData data{};
    data.m_color = cocos2d::ccColor4B{255, 255, 255, 255};
    return DTColorPickerPopup::create(data, isRGBA);
}

DTColorPickerPopup* DTColorPickerPopup::create(ccColor3B const& color) {
    CustomizationData data{};
    data.m_color = cocos2d::ccColor4B{color.r, color.g, color.b, 255};
    return DTColorPickerPopup::create(data, true);
}

DTColorPickerPopup* DTColorPickerPopup::create(ccColor4B const& color) {
    CustomizationData data{};
    data.m_color = color;
    return DTColorPickerPopup::create(data, true);
}

DTColorPickerPopup* DTColorPickerPopup::create(CustomizationData const& data) {
    return DTColorPickerPopup::create(data, true);
}

bool DTColorPickerPopup::init(CustomizationData const& data, bool isRGBA) {
    auto winSize = CCDirector::sharedDirector()->getWinSize();
    if (!ColorPickPopup::init(data.m_color, isRGBA))
        return false;
    
    m_normalContent = m_mainLayer->getChildByID("opacity-column");
    if (!m_normalContent)
        return true;

    m_normalContent->setTag(0);

    m_currentPage = static_cast<int>(Pages::Color);
    m_gradientEnabled = data.m_gradientEnabled;
    m_waveEnabled = data.m_waveEnabled;
    createGradientPage(isRGBA, data.m_gradient);
    createWavePage(data.m_wave);

    auto switcherBtnSpr = ButtonSprite::create("Color");
    switcherBtnSpr->setScale(.5f);
    auto switcherBtn = CCMenuItemSpriteExtra::create(
        switcherBtnSpr,
        nullptr,
        this,
        menu_selector(DTColorPickerPopup::onSwitcherBtnClick)
    );

    m_floatingList = FloatingList::create({75, 120});
    m_floatingList->setID("switcher-list");
    m_floatingList->setAnchorPoint(ccp(.5f, 1));
    m_floatingList->setListOpenAnchor(ccp(.5f, 1));
    m_floatingList->setPositionY(-switcherBtn->getScaledContentHeight() / 2);

    m_floatingList->addItem(FloatingListItem{.m_id = static_cast<int>(Pages::Color), .m_text = "Color"});
    m_floatingList->addItem(FloatingListItem{.m_id = static_cast<int>(Pages::Gradient), .m_text = "Gradient"});
    m_floatingList->addItem(FloatingListItem{.m_id = static_cast<int>(Pages::Wave), .m_text = "Wave"});

    this->setTitle("Modify Color");

    updateGradientEnabledPosition();

    m_floatingList->setCallback([&, switcherBtn](const int& id) {
        auto item = m_floatingList->getItemForID(id);

        std::string newText = item.has_value() ? item.value().m_text : "Unknown Page";

        auto switcherBtnSpr = ButtonSprite::create(newText.c_str());
        switcherBtnSpr->setScale(.5f);
        switcherBtn->setSprite(switcherBtnSpr);
        
        m_floatingList->close();

        auto pageNode = m_mainLayer->getChildByTag(m_currentPage);
        if (pageNode){
            pageNode->setVisible(false);
            setAllChildrenEnabled(pageNode, false);
        }
        
        m_currentPage = id;

        pageNode = m_mainLayer->getChildByTag(m_currentPage);
        if (pageNode){
            pageNode->setVisible(true);
            setAllChildrenEnabled(pageNode, true);

            switch (static_cast<Pages>(m_currentPage))
            {
                case Pages::Gradient:
                    onGradientPageOpen(pageNode);
                    break;

                case Pages::Wave:
                    onWavePageOpen(pageNode);
                    break;
                
                default:
                    break;
            }
        }

        this->setTitle(item.has_value() ? fmt::format("Modify {}", item.value().m_text) : "Unknown Page");
        m_gradientEnabledMenu->setVisible(id == static_cast<int>(Pages::Gradient));
        m_waveEnabledMenu->setVisible(id == static_cast<int>(Pages::Wave));
        updateGradientEnabledPosition();
        updateWaveEnabledPosition();
    });

    auto switcherArea = CCNode::create();
    switcherArea->setID("switcher-menu");
    m_mainLayer->addChildAtPosition(switcherArea, Anchor::TopRight, switcherBtn->getScaledContentSize() / 2 * -1 - ccp(15, 15));

    auto switcherMenu = CCMenu::create();
    switcherMenu->setID("switcher-menu");
    switcherMenu->setContentSize(switcherArea->getScaledContentSize());
    switcherMenu->setPosition(ccp(0, 0));
    switcherArea->addChild(switcherMenu);

    switcherMenu->addChild(switcherBtn);
    switcherArea->addChild(m_floatingList);

    return true;
}

void DTColorPickerPopup::onSwitcherBtnClick(cocos2d::CCObject* sender) {
    if (m_floatingList->isOpened())
        m_floatingList->close();
    else
        m_floatingList->open();
}

#pragma region Gradient

void DTColorPickerPopup::updateGradientEnabledPosition() {
    if (!m_gradientEnabledMenu || !m_title || !m_gradientPage) return;

    auto positionInMainLayer = ccp(
        m_title->getPositionX() - m_title->getScaledContentWidth() / 2 - 15.0f - m_gradientEnabledMenu->getScaledContentWidth(),
        m_title->getPositionY() - m_gradientEnabledMenu->getScaledContentHeight() / 2
    );
    auto positionInWorld = m_mainLayer->convertToWorldSpace(positionInMainLayer);
    m_gradientEnabledMenu->setPosition(m_gradientPage->convertToNodeSpace(positionInWorld));
}

void DTColorPickerPopup::createGradientPage(bool isRGBA, GradientData const& data) {
    auto popupBg = m_mainLayer->getChildByID("popup-bg");
    if (!popupBg)
        return;

    m_gradientColorA = data.m_colorA;
    m_gradientColorB = data.m_colorB;
    m_stagger = data.m_stagger;
    m_duration = data.m_duration;

    m_originalGradientColorA = m_gradientColorA;
    m_originalGradientColorB = m_gradientColorB;

    m_gradientPage = CCNode::create();
    m_gradientPage->setID("gradient-page");
    m_mainLayer->addChild(m_gradientPage, 0, static_cast<int>(Pages::Gradient));
    m_gradientPage->setVisible(false);

    m_gradientPage->setContentSize(popupBg->getScaledContentSize());
    m_gradientPage->setPosition(popupBg->getPosition());
    m_gradientPage->setAnchorPoint({0.5f, 0.5f});

    m_gradientEnabledMenu = CCMenu::create();
    m_gradientEnabledMenu->setID("gradient-enabled-menu");

    m_gradientEnabledToggle = SimpleToggler::createWithDefaults(.45f, m_gradientEnabled);
    m_gradientEnabledToggle->setID("gradient-enabled-toggle");
    m_gradientEnabledToggle->setCallback([this](bool enabled) {
        if (!AuthManager::isDoner()) {
            m_gradientEnabledToggle->toggle(enabled);

            return;
        }
        m_gradientEnabled = enabled;
        updateWavePreview();

        if (m_gradientEnabledChangedCallback) {
            m_gradientEnabledChangedCallback(enabled);
        }

        onGradientPageOpen(m_gradientPage);
    });
    if (!AuthManager::isDoner()) {
        m_gradientEnabledToggle->setEnabled(false);
        m_gradientEnabledToggle->setOpacity(128);
    }
    auto enabledText = geode::Label::create("enabled", "bigFont.fnt");
    enabledText->setScale(.45f);

    auto toggleWidth = m_gradientEnabledToggle->getScaledContentWidth();
    auto textWidth = enabledText->getScaledContentWidth();
    auto toggleGap = 3.f;
    auto menuWidth = toggleWidth + toggleGap + textWidth;
    auto menuHeight = std::max(
        m_gradientEnabledToggle->getScaledContentHeight(),
        enabledText->getScaledContentHeight()
    );

    enabledText->setPosition({textWidth / 2, menuHeight / 2});
    m_gradientEnabledToggle->setPosition({textWidth + toggleGap + toggleWidth / 2, menuHeight / 2});

    m_gradientEnabledMenu->setContentSize({menuWidth, menuHeight});
    m_gradientEnabledMenu->addChild(m_gradientEnabledToggle);
    m_gradientEnabledMenu->addChild(enabledText);
    m_gradientEnabledMenu->setVisible(false);
    m_gradientPage->addChild(m_gradientEnabledMenu, 2);

    m_gradientDisabledFG = NineSlice::create(
        "square02b_001.png", { 0.0f, 0.0f, 80.0f, 80.0f }
    );
    m_gradientDisabledFG->setID("popup-bg");
    m_gradientDisabledFG->setScale(.5f);
    m_gradientDisabledFG->setColor({ 0, 0, 0 });
    m_gradientDisabledFG->setOpacity(85);
    m_gradientDisabledFG->setContentSize({ m_size.width * 2 - 40.f, m_size.height * 2 - 140.f });
    m_gradientDisabledFG->setZOrder(5);
    m_gradientPage->addChildAtPosition(m_gradientDisabledFG, Anchor::Center, ccp(0, 0));

    m_donorLabel = RichTextArea::create("<gradient=ffff00,ffffff>Donor Feature", "bigFont.fnt");
    m_donorLabel->setID("donor-label");
    m_donorLabel->setPosition(m_gradientDisabledFG->getPosition());
    bool isGradient = true;
    m_donorLabel->registerRichTextKey(RichTextKeys::makeGradientKey([](){ return true; }));
    m_donorLabel->setZOrder(10);
    m_donorLabel->updateContent();
    m_donorLabel->setAlignment(CCTextAlignment::kCCTextAlignmentCenter);
    m_gradientPage->addChild(m_donorLabel);

    auto colorMenu = CCMenu::create();
    colorMenu->setLayout(
        ColumnLayout::create()
            ->setGap(5.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setCrossAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    colorMenu->setID("color-menu");
    colorMenu->setAnchorPoint({0, 1});

    m_gradientPage->addChildAtPosition(colorMenu, Anchor::TopLeft, ccp(15.f, -15.f));

    //
    auto colorDiffAMenu = CCMenu::create();
    colorDiffAMenu->setAnchorPoint({0, .5f});
    colorDiffAMenu->setLayout(SimpleAxisLayout::create(Axis::Row)
        ->setMainAxisScaling(AxisScaling::Scale)
        ->setCrossAxisScaling(AxisScaling::Scale)
        ->setMainAxisAlignment(MainAxisAlignment::Start)
    );
    colorDiffAMenu->setID("color-diff-a-menu");

    auto oldColorASpr = CCSprite::createWithSpriteFrameName("whiteSquare60_001.png");
    oldColorASpr->setColor(to3B(m_gradientColorA));
    oldColorASpr->setID("gradient-old-color-A-spr");
    oldColorASpr->setColor(to3B(m_gradientColorA));
    oldColorASpr->setOpacity(m_gradientColorA.a);
    colorDiffAMenu->addChild(oldColorASpr);

    m_gradientNewColorASpr = CCSprite::createWithSpriteFrameName("whiteSquare60_001.png");
    m_gradientNewColorASpr->setColor(to3B(m_gradientColorA));
    m_gradientNewColorASpr->setID("gradient-new-color-A-spr");
    colorDiffAMenu->addChild(m_gradientNewColorASpr);

    auto resetBtnASpr = ButtonSprite::create(
        // @geode-ignore(unknown-resource)
        CCSprite::createWithSpriteFrameName("geode.loader/reset-gold.png"), 32, true, 0.f,
        "GJ_button_01.png", 1.25f
    );
    resetBtnASpr->setScale(.6f);
    m_gradientResetBtnA = CCMenuItemSpriteExtra::create(
        resetBtnASpr, this, menu_selector(DTColorPickerPopup::onGradientResetA)
    );
    m_gradientResetBtnA->setID("gradient-reset-A-btn");
    m_gradientResetBtnA->setEnabled(false);
    m_gradientResetBtnA->setOpacity(0);
    colorDiffAMenu->addChild(m_gradientResetBtnA);

    colorDiffAMenu->setContentSize({
        oldColorASpr->getScaledContentWidth() * 2 + m_gradientResetBtnA->getScaledContentWidth(),
        oldColorASpr->getScaledContentHeight()
    });
    colorDiffAMenu->updateLayout();
    colorMenu->addChild(colorDiffAMenu);

    //
    auto colorDiffBMenu = CCMenu::create();
    colorDiffBMenu->setAnchorPoint({0, .5f});
    colorDiffBMenu->setLayout(SimpleAxisLayout::create(Axis::Row)
        ->setMainAxisScaling(AxisScaling::Scale)
        ->setCrossAxisScaling(AxisScaling::Scale)
        ->setMainAxisAlignment(MainAxisAlignment::Start)
    );
    colorDiffBMenu->setID("color-diff-b-menu");

    auto oldColorBSpr = CCSprite::createWithSpriteFrameName("whiteSquare60_001.png");
    oldColorBSpr->setColor(to3B(m_gradientColorB));
    oldColorBSpr->setID("gradient-old-color-B-spr");
    oldColorBSpr->setColor(to3B(m_gradientColorB));
    oldColorBSpr->setOpacity(m_gradientColorB.a);
    colorDiffBMenu->addChild(oldColorBSpr);

    m_gradientNewColorBSpr = CCSprite::createWithSpriteFrameName("whiteSquare60_001.png");
    m_gradientNewColorBSpr->setColor(to3B(m_gradientColorB));
    m_gradientNewColorBSpr->setID("gradient-new-color-B-spr");
    colorDiffBMenu->addChild(m_gradientNewColorBSpr);

    auto resetBtnBSpr = ButtonSprite::create(
        // @geode-ignore(unknown-resource)
        CCSprite::createWithSpriteFrameName("geode.loader/reset-gold.png"), 0x20, true, 0.f,
        "GJ_button_01.png", 1.25f
    );
    resetBtnBSpr->setScale(.6f);
    m_gradientResetBtnB = CCMenuItemSpriteExtra::create(
        resetBtnBSpr, this, menu_selector(DTColorPickerPopup::onGradientResetB)
    );
    m_gradientResetBtnB->setID("gradient-reset-B-btn");
    m_gradientResetBtnB->setEnabled(false);
    m_gradientResetBtnB->setOpacity(0);
    colorDiffBMenu->addChild(m_gradientResetBtnB);

    colorDiffBMenu->setContentSize({
        oldColorBSpr->getScaledContentWidth() * 2 + m_gradientResetBtnB->getScaledContentWidth(),
        oldColorBSpr->getScaledContentHeight()
    });
    colorDiffBMenu->updateLayout();
    colorMenu->addChild(colorDiffBMenu);

    //
    auto seperator = CCSprite::createWithSpriteFrameName("whiteSquare60_001.png");
    seperator->setOpacity(0);
    seperator->setScale(.25f);

    colorMenu->addChild(seperator);

    //
    auto colorGradiantDiffMenu = CCMenu::create();
    colorGradiantDiffMenu->setAnchorPoint({0, .5f});
    colorGradiantDiffMenu->setID("gradient-diff-menu");

    auto sampleSpr = CCSprite::createWithSpriteFrameName("whiteSquare60_001.png");
    auto fullSize = sampleSpr->getContentSize();
    float squareWidth = fullSize.width / m_gradientSquareCount;

    auto addSquares = [&, fullSize, squareWidth](std::vector<CCSprite*>& out, float startX, char const* idPrefix) {
        for (int i = 0; i < m_gradientSquareCount; i++) {
            auto spr = CCSprite::createWithSpriteFrameName("whiteSquare60_001.png");
            spr->setAnchorPoint({0, .5f});
            spr->setScaleX(1.0f / m_gradientSquareCount);
            spr->setPosition({startX + squareWidth * i, fullSize.height / 2});
            spr->setID(fmt::format("{}-{}", idPrefix, i));

            colorGradiantDiffMenu->addChild(spr);

            out.push_back(spr);
        }
    };
    addSquares(m_gradientOldSquares, 0.f, "gradient-old-spr");
    addSquares(m_gradientNewSquares, fullSize.width, "gradient-new-spr");

    colorGradiantDiffMenu->setContentSize(fullSize * ccp(2, 1));
    colorMenu->addChild(colorGradiantDiffMenu);

    setGradient(m_gradientOldSquares, m_gradientColorA, m_gradientColorB);
    setGradient(m_gradientNewSquares, m_gradientColorA, m_gradientColorB);

    colorMenu->updateLayout();

    auto resetButtonMenu = CCMenu::create();
    resetButtonMenu->setAnchorPoint({0, 0});
    resetButtonMenu->setPosition({0, 0});
    m_gradientPage->addChild(resetButtonMenu, colorMenu->getZOrder() + 1);

    auto moveResetButton = [resetButtonMenu](CCMenuItemSpriteExtra* button) {
        auto worldPosition = button->getParent()->convertToWorldSpace(button->getPosition());
        button->retain();
        button->removeFromParentAndCleanup(false);
        resetButtonMenu->addChild(button);
        button->release();
        button->setPosition(resetButtonMenu->convertToNodeSpace(worldPosition) + ccp(7.5f, 0));
    };
    moveResetButton(m_gradientResetBtnA);
    moveResetButton(m_gradientResetBtnB);

    colorDiffAMenu->setContentWidth(colorDiffAMenu->getContentWidth() - m_gradientResetBtnA->getScaledContentWidth());
    colorDiffBMenu->setContentWidth(colorDiffBMenu->getContentWidth() - m_gradientResetBtnB->getScaledContentWidth());
    colorDiffAMenu->updateLayout();
    colorDiffBMenu->updateLayout();
    colorMenu->updateLayout();

    // picker

    m_gradientPickerA = CCControlColourPicker::colourPicker();
    m_gradientPickerADelegate.m_popup = this;
    m_gradientPickerADelegate.m_updatesColorA = true;
    m_gradientPickerA->setDelegate(&m_gradientPickerADelegate);
    m_gradientPickerA->setColorValue(to3B(m_gradientColorA));
    m_gradientPickerA->setScale(.6f);
    m_gradientPickerA->setAnchorPoint({0, 0});
    m_gradientPickerA->setID("gradient-color-picker-A");

    m_gradientPage->addChildAtPosition(m_gradientPickerA, Anchor::TopRight, -m_gradientPickerA->getScaledContentSize() / 2 - ccp(15, 5));

    m_gradientPickerB = CCControlColourPicker::colourPicker();
    m_gradientPickerBDelegate.m_popup = this;
    m_gradientPickerBDelegate.m_updatesColorA = false;
    m_gradientPickerB->setDelegate(&m_gradientPickerBDelegate);
    m_gradientPickerB->setColorValue(to3B(m_gradientColorB));
    m_gradientPickerB->setScale(.6f);
    m_gradientPickerB->setAnchorPoint({0, 0});
    m_gradientPickerB->setID("gradient-color-picker-B");

    m_gradientPickerB->setPosition(m_gradientPickerA->getPosition() - ccp(m_gradientPickerA->getScaledContentWidth() / 2 + m_gradientPickerB->getScaledContentWidth() / 2 + 25, 0));
    m_gradientPage->addChild(m_gradientPickerB);

    auto rgbaNodeA = makeRGBA(m_gradientColorA, isRGBA, m_TAG_GRADIENT_A_COLOR_R_INPUT);
    rgbaNodeA->setPosition(m_gradientPickerA->getPosition() - ccp(0, m_gradientPickerA->getScaledContentHeight() / 2 + rgbaNodeA->getScaledContentHeight() / 2));
    m_gradientPage->addChild(rgbaNodeA);

    auto rgbaNodeB = makeRGBA(m_gradientColorB, isRGBA, m_TAG_GRADIENT_B_COLOR_R_INPUT);
    rgbaNodeB->setPosition(m_gradientPickerB->getPosition() - ccp(0, m_gradientPickerB->getScaledContentHeight() / 2 + rgbaNodeB->getScaledContentHeight() / 2));
    m_gradientPage->addChild(rgbaNodeB);

    auto durationColumn = CCNode::create();
    durationColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    durationColumn->setID("duration-column");
    m_gradientPage->addChild(durationColumn);

    durationColumn->setPosition({15, 5});

    auto durationText = geode::Label::create("Duration", "goldFont.fnt");
    durationText->setScale(.55f);
    durationText->setID("duration-text");
    durationColumn->addChild(durationText);

    auto durationInput = TextInput::create(120.f, "duration");
    durationInput->setScale(.7f);
    durationInput->setCallback([&](std::string const& value) {

        auto numRes = geode::utils::numFromString<float>(value);

        if (!numRes.isOk())
            return;

        auto num = numRes.unwrap();

        m_duration = std::clamp(num, m_DURATION_LIMITS.x, m_DURATION_LIMITS.y);

        setGradient(m_gradientNewSquares, m_gradientColorA, m_gradientColorB);
        updateWavePreview();

        if (m_gradientChangedCallback) {
            GradientData data;
            data.m_colorA = m_gradientColorA;
            data.m_colorB = m_gradientColorB;
            data.m_duration = m_duration;
            data.m_stagger = m_stagger;

            m_gradientChangedCallback(data);
        }
    });
    durationInput->setString(fmt::format("{:.2f}", m_duration));
    durationInput->setCommonFilter(CommonFilter::Float);
    durationInput->setID("duration-input");
    durationColumn->addChild(durationInput);

    durationColumn->updateLayout();

    auto staggerColumn = CCNode::create();
    staggerColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    staggerColumn->setID("stagger-column");
    m_gradientPage->addChild(staggerColumn);

    staggerColumn->setPosition(durationColumn->getPosition() + ccp(0, durationColumn->getScaledContentHeight() + 2));

    auto staggerText = geode::Label::create("Stagger", "goldFont.fnt");
    staggerText->setScale(.55f);
    staggerText->setID("stagger-text");
    staggerColumn->addChild(staggerText);

    auto staggerInput = TextInput::create(120.f, "stagger");
    staggerInput->setScale(.7f);
    staggerInput->setCallback([this](std::string const& value) {
        auto numRes = geode::utils::numFromString<float>(value);
        if (!numRes.isOk())
            return;

        auto num = numRes.unwrap();
        m_stagger = std::clamp(num, m_STAGGER_LIMITS.x, m_STAGGER_LIMITS.y);

        setGradient(m_gradientNewSquares, m_gradientColorA, m_gradientColorB);
        updateWavePreview();

        if (m_gradientChangedCallback) {
            GradientData data;
            data.m_colorA = m_gradientColorA;
            data.m_colorB = m_gradientColorB;
            data.m_duration = m_duration;
            data.m_stagger = m_stagger;

            m_gradientChangedCallback(data);
        }
    });
    staggerInput->setString(fmt::format("{:.2f}", m_stagger));
    staggerInput->setCommonFilter(CommonFilter::Float);
    staggerInput->setID("stagger-input");
    staggerColumn->addChild(staggerInput);

    staggerColumn->updateLayout();

    updateGradientColorA(to3B(m_gradientColorA), true);
    updateGradientColorB(to3B(m_gradientColorB), true);

    setAllChildrenEnabled(m_gradientPage, false);
}

void DTColorPickerPopup::setGradient(std::vector<CCSprite*> const& squares, ccColor4B const& a, ccColor4B const& b) {
    for (int i = 0; i < squares.size(); i++) {
        squares[i]->stopActionByTag(12);

        auto animation = CCRepeatForever::create(CCGradientAction::create(
            m_duration * 3,
            a,
            b,
            -m_stagger * static_cast<float>(i)
        ));
        animation->setTag(12);
        squares[i]->runAction(animation);
    }
}

void DTColorPickerPopup::updateGradientColorA(cocos2d::ccColor3B color, bool doUpdateHexInput) {
    m_gradientColorA.r = color.r;
    m_gradientColorA.g = color.g;
    m_gradientColorA.b = color.b;

    bool changed = m_gradientColorA.r != m_originalGradientColorA.r || m_gradientColorA.g != m_originalGradientColorA.g || m_gradientColorA.b != m_originalGradientColorA.b || m_gradientColorA.a != m_originalGradientColorA.a;
    if (m_gradientResetBtnA) {
        m_gradientResetBtnA->setVisible(changed);
    }

    if (m_gradientNewColorASpr) {
        m_gradientNewColorASpr->setColor(color);
        m_gradientNewColorASpr->setOpacity(m_gradientColorA.a);
    }
    setGradient(m_gradientNewSquares, m_gradientColorA, m_gradientColorB);

    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_R_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_R_INPUT])->setString(std::to_string(m_gradientColorA.r));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_G_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_G_INPUT])->setString(std::to_string(m_gradientColorA.g));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_B_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_B_INPUT])->setString(std::to_string(m_gradientColorA.b));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_A_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_A_INPUT])->setString(std::to_string(m_gradientColorA.a));
    }
    if (m_gradientOpacitySliders.count(m_TAG_GRADIENT_A_COLOR_A_INPUT)) {
        m_gradientOpacitySliders[m_TAG_GRADIENT_A_COLOR_A_INPUT]->setValue(m_gradientColorA.a / 255.f);
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_HEX_INPUT) && doUpdateHexInput) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_HEX_INPUT])->setString(cc3bToHexString(to3B(m_gradientColorA)));
    }

    if (m_gradientChangedCallback) {
        GradientData data;
        data.m_colorA = m_gradientColorA;
        data.m_colorB = m_gradientColorB;
        data.m_duration = m_duration;
        data.m_stagger = m_stagger;

        m_gradientChangedCallback(data);
    }

    updateWavePreview();
}

void DTColorPickerPopup::updateGradientColorB(cocos2d::ccColor3B color, bool doUpdateHexInput) {
    m_gradientColorB.r = color.r;
    m_gradientColorB.g = color.g;
    m_gradientColorB.b = color.b;

    bool changed = m_gradientColorB.r != m_originalGradientColorB.r || m_gradientColorB.g != m_originalGradientColorB.g || m_gradientColorB.b != m_originalGradientColorB.b || m_gradientColorB.a != m_originalGradientColorB.a;
    if (m_gradientResetBtnB) {
        m_gradientResetBtnB->setVisible(changed);
    }

    if (m_gradientNewColorBSpr) {
        m_gradientNewColorBSpr->setColor(color);
        m_gradientNewColorBSpr->setOpacity(m_gradientColorB.a);
    }
    setGradient(m_gradientNewSquares, m_gradientColorA, m_gradientColorB);

    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_R_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_R_INPUT])->setString(std::to_string(m_gradientColorB.r));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_G_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_G_INPUT])->setString(std::to_string(m_gradientColorB.g));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_B_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_B_INPUT])->setString(std::to_string(m_gradientColorB.b));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_A_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_A_INPUT])->setString(std::to_string(m_gradientColorB.a));
    }
    if (m_gradientOpacitySliders.count(m_TAG_GRADIENT_B_COLOR_A_INPUT)) {
        m_gradientOpacitySliders[m_TAG_GRADIENT_B_COLOR_A_INPUT]->setValue(m_gradientColorB.a / 255.f);
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_HEX_INPUT) && doUpdateHexInput) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_HEX_INPUT])->setString(cc3bToHexString(to3B(m_gradientColorB)));
    }

    if (m_gradientChangedCallback) {
        GradientData data;
        data.m_colorA = m_gradientColorA;
        data.m_colorB = m_gradientColorB;
        data.m_duration = m_duration;
        data.m_stagger = m_stagger;

        m_gradientChangedCallback(data);
    }

    updateWavePreview();
}

void DTColorPickerPopup::onGradientResetA(cocos2d::CCObject*) {
    m_gradientColorA.a = m_originalGradientColorA.a;
    updateGradientColorA(to3B(m_originalGradientColorA));
    if (m_gradientPickerA) {
        m_gradientPickerA->setColorValue(to3B(m_originalGradientColorA));
    }

    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_R_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_R_INPUT])->setString(std::to_string(m_originalGradientColorA.r));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_G_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_G_INPUT])->setString(std::to_string(m_originalGradientColorA.g));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_B_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_B_INPUT])->setString(std::to_string(m_originalGradientColorA.b));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_A_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_A_INPUT])->setString(std::to_string(m_originalGradientColorA.a));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_A_COLOR_HEX_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_A_COLOR_HEX_INPUT])->setString(cc3bToHexString(to3B(m_originalGradientColorA)));
    }
}

void DTColorPickerPopup::onGradientResetB(cocos2d::CCObject*) {
    m_gradientColorB.a = m_originalGradientColorB.a;
    updateGradientColorB(to3B(m_originalGradientColorB));
    if (m_gradientPickerB) {
        m_gradientPickerB->setColorValue(to3B(m_originalGradientColorB));
    }

    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_R_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_R_INPUT])->setString(std::to_string(m_originalGradientColorB.r));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_G_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_G_INPUT])->setString(std::to_string(m_originalGradientColorB.g));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_B_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_B_INPUT])->setString(std::to_string(m_originalGradientColorB.b));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_A_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_A_INPUT])->setString(std::to_string(m_originalGradientColorB.a));
    }
    if (m_gradientInputs.count(m_TAG_GRADIENT_B_COLOR_HEX_INPUT)) {
        std::get<0>(m_gradientInputs[m_TAG_GRADIENT_B_COLOR_HEX_INPUT])->setString(cc3bToHexString(to3B(m_originalGradientColorB)));
    }
}

void DTColorPickerPopup::colorValueChanged(cocos2d::ccColor3B color) {
    geode::ColorPickPopup::colorValueChanged(color);
}

void DTColorPickerPopup::opacitySliderAChanged(cocos2d::CCObject*) {
    updateGradientOpacity(m_TAG_GRADIENT_A_COLOR_A_INPUT);
}

void DTColorPickerPopup::opacitySliderBChanged(cocos2d::CCObject*) {
    updateGradientOpacity(m_TAG_GRADIENT_B_COLOR_A_INPUT);
}

void DTColorPickerPopup::updateGradientOpacity(int tag) {
    auto slider = m_gradientOpacitySliders.find(tag);
    auto input = m_gradientInputs.find(tag);
    if (slider == m_gradientOpacitySliders.end() || input == m_gradientInputs.end()) return;

    auto color = std::get<1>(input->second);
    color->a = static_cast<GLubyte>(std::lround(slider->second->getValue() * 255.f));

    if (tag == m_TAG_GRADIENT_A_COLOR_A_INPUT) {
        updateGradientColorA(to3B(*color));
    } else if (tag == m_TAG_GRADIENT_B_COLOR_A_INPUT) {
        updateGradientColorB(to3B(*color));
    }
}

void DTColorPickerPopup::GradientColorPickerDelegate::colorValueChanged(cocos2d::ccColor3B color) {
    if (!m_popup) return;

    if (m_updatesColorA) {
        m_popup->updateGradientColorA(color);
    } else {
        m_popup->updateGradientColorB(color);
    }
}

CCNode* DTColorPickerPopup::makeRGBA(ccColor4B& color, bool isRGBA, int tag) {
    auto configureInput = [this](TextInput* input, int inputTag) {
        input->setTag(inputTag);
        input->setCallback([this, input](std::string const&) {
            textChanged(input);
        });
    };

    auto inputColumn = CCNode::create();
    inputColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    inputColumn->setID("input-column");

    auto rgbRow = CCNode::create();
    rgbRow->setLayout(
        RowLayout::create()
            ->setGap(5.f)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    rgbRow->setID("rgb-row");
    inputColumn->addChild(rgbRow);

    // r

    auto rColumn = CCNode::create();
    rColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    rColumn->setID("r-column");
    rgbRow->addChild(rColumn);

    auto rText = geode::Label::create("R", "goldFont.fnt");
    rText->setScale(.55f);
    rText->setID("r-text");
    rColumn->addChild(rText);

    auto gradientArInput = TextInput::create(50.f, "R");
    gradientArInput->setScale(.7f);
    configureInput(gradientArInput, tag);
    gradientArInput->setID("r-input");
    rColumn->addChild(gradientArInput);

    m_gradientInputs.erase(tag);
    m_gradientInputs.emplace(
        tag,
        std::tuple<TextInput*, ccColor4B*, GLubyte*>(gradientArInput, &color, &color.r)
    );

    rColumn->updateLayout();
    auto rRect = calculateChildCoverage(rColumn);
    rColumn->setContentSize(rRect.size);

    // g

    auto gColumn = CCNode::create();
    gColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    gColumn->setID("g-column");
    rgbRow->addChild(gColumn);

    auto gText = geode::Label::create("G", "goldFont.fnt");
    gText->setScale(.55f);
    gText->setID("g-text");
    gColumn->addChild(gText);

    auto gradientAgInput = TextInput::create(50.f, "G");
    gradientAgInput->setScale(.7f);
    configureInput(gradientAgInput, tag + 1);
    gradientAgInput->setID("g-input");
    gColumn->addChild(gradientAgInput);

    m_gradientInputs.erase(tag + 1);
    m_gradientInputs.emplace(
        tag + 1,
        std::tuple<TextInput*, ccColor4B*, GLubyte*>(gradientAgInput, &color, &color.g)
    );

    gColumn->updateLayout();
    auto gRect = calculateChildCoverage(gColumn);
    gColumn->setContentSize(gRect.size);

    // b

    auto bColumn = CCNode::create();
    bColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    bColumn->setID("b-column");
    rgbRow->addChild(bColumn);

    auto bText = geode::Label::create("B", "goldFont.fnt");
    bText->setScale(.55f);
    bText->setID("b-text");
    bColumn->addChild(bText);

    auto gradientAbInput = TextInput::create(50.f, "B");
    gradientAbInput->setScale(.7f);
    configureInput(gradientAbInput, tag + 2);
    gradientAbInput->setID("b-input");
    bColumn->addChild(gradientAbInput);

    m_gradientInputs.erase(tag + 2);
    m_gradientInputs.emplace(
        tag + 2,
        std::tuple<TextInput*, ccColor4B*, GLubyte*>(gradientAbInput, &color, &color.b)
    );

    bColumn->updateLayout();
    auto bRect = calculateChildCoverage(bColumn);
    bColumn->setContentSize(bRect.size);

    // hex

    auto hexColumn = CCLayer::create();
    hexColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    hexColumn->setID("hex-column");
    inputColumn->addChild(hexColumn);

    auto hexText = geode::Label::create("Hex", "goldFont.fnt");
    hexText->setScale(.55f);
    hexText->setID("hex-text");
    hexColumn->addChild(hexText);

    auto gradientAhexInput = TextInput::create(165.f, "Hex");
    gradientAhexInput->setScale(.7f);
    configureInput(gradientAhexInput, tag + 3);
    gradientAhexInput->setID("hex-input");
    hexColumn->addChild(gradientAhexInput);

    m_gradientInputs.erase(tag + 3);
    m_gradientInputs.emplace(
        tag + 3,
        std::tuple<TextInput*, ccColor4B*, GLubyte*>(
            gradientAhexInput, &color, nullptr
        )
    );

    hexColumn->updateLayout();
    rgbRow->updateLayout();

    auto opacityColumn = CCLayer::create();
    opacityColumn->setLayout(
        ColumnLayout::create()
            ->setGap(5.f)
            ->setAxisReverse(true)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    opacityColumn->setID("opacity-column");
    inputColumn->addChild(opacityColumn);

    if (isRGBA) {
        auto opacitySection = CCLayer::create();
        opacitySection->setLayout(
            RowLayout::create()
                ->setGap(10.f)
                ->setAutoScale(false)
                ->setAxisAlignment(AxisAlignment::Start)
                ->setCrossAxisLineAlignment(AxisAlignment::Start)
                ->setAutoGrowAxis(0)
        );
        opacitySection->setID("opacity-section");
        opacityColumn->addChild(opacitySection);

        auto sliderColumn = CCLayer::create();
        sliderColumn->setLayout(
            ColumnLayout::create()
                ->setGap(7.f)
                ->setAxisReverse(true)
                ->setAutoScale(false)
                ->setAxisAlignment(AxisAlignment::Start)
                ->setAutoGrowAxis(0)
        );
        sliderColumn->setID("slider-column");
        opacitySection->addChild(sliderColumn);


        auto opacityText = geode::Label::create("Opacity", "goldFont.fnt");
        opacityText->setScale(.55f);
        opacityText->setID("opacity-text");
        sliderColumn->addChild(opacityText);

        auto opacitySlider = Slider::create(
            this,
            tag == m_TAG_GRADIENT_A_COLOR_R_INPUT
                ? menu_selector(DTColorPickerPopup::opacitySliderAChanged)
                : menu_selector(DTColorPickerPopup::opacitySliderBChanged),
            .3f
        );
        opacitySlider->setValue(color.a / 255.f);
        opacitySlider->setTag(tag + 4);
        opacitySlider->setID("opacity-slider");
        m_gradientOpacitySliders[tag + 4] = opacitySlider;

        auto sliderWrapper = CCNode::create();
        sliderWrapper->setContentSize(ccp(opacitySlider->m_width, opacitySlider->m_height) * .3f);
        sliderWrapper->setID("slider-wrapper");
        sliderWrapper->addChildAtPosition(opacitySlider, Anchor::Center, ccp(0, 0));
        sliderColumn->addChild(sliderWrapper);

        auto opacityInput = TextInput::create(60.f, "Opacity");
        opacityInput->setScale(.7f);
        configureInput(opacityInput, tag + 4);
        opacityInput->setID("opacity-input");
        opacitySection->addChild(opacityInput);

        m_gradientInputs.erase(tag + 4);
        m_gradientInputs.emplace(
            tag + 4,
            std::tuple<TextInput*, ccColor4B*, GLubyte*>(
                opacityInput, &color, &color.a
            )
        );

        sliderColumn->updateLayout();
        opacitySection->updateLayout();
    }

    opacityColumn->updateLayout();

    inputColumn->updateLayout();

    inputColumn->setAnchorPoint({.5f, .5f});

    return inputColumn;
}

void DTColorPickerPopup::textChanged(TextInput* input) {
    if (input->getString().size() && m_gradientInputs.count(input->getTag())) {
        auto& [textInput, colorPtr, colorElementPtr] = m_gradientInputs[input->getTag()];

        if (!colorPtr) return;

        if (!colorElementPtr) {
            if (auto color = cc3bFromHexString(input->getString(), true)) {
                colorPtr->r = color.unwrap().r;
                colorPtr->g = color.unwrap().g;
                colorPtr->b = color.unwrap().b;

                if (input->getTag() >= m_TAG_GRADIENT_A_COLOR_R_INPUT && input->getTag() <= m_TAG_GRADIENT_A_COLOR_A_INPUT) {
                    updateGradientColorA(to3B(*colorPtr), false);
                } else if (input->getTag() >= m_TAG_GRADIENT_B_COLOR_R_INPUT && input->getTag() <= m_TAG_GRADIENT_B_COLOR_A_INPUT) {
                    updateGradientColorB(to3B(*colorPtr), false);
                }
            }
            return;
        }

        if (&colorPtr->a == colorElementPtr) {
            auto res = numFromString<uint32_t>(input->getString().c_str());
            if (res) colorPtr->a = std::clamp(res.unwrap(), 0u, 255u);
        }
        else if (colorElementPtr == &colorPtr->r) {
            auto res = numFromString<uint32_t>(input->getString().c_str());
            if (res) colorPtr->r = std::clamp(res.unwrap(), 0u, 255u);
        }
        else if (colorElementPtr == &colorPtr->g) {
            auto res = numFromString<uint32_t>(input->getString().c_str());
            if (res) colorPtr->g = std::clamp(res.unwrap(), 0u, 255u);
        }
        else if (colorElementPtr == &colorPtr->b) {
            auto res = numFromString<uint32_t>(input->getString().c_str());
            if (res) colorPtr->b = std::clamp(res.unwrap(), 0u, 255u);
        }

        if (input->getTag() >= m_TAG_GRADIENT_A_COLOR_R_INPUT && input->getTag() <= m_TAG_GRADIENT_A_COLOR_A_INPUT) {
            updateGradientColorA(to3B(*colorPtr));
        } else if (input->getTag() >= m_TAG_GRADIENT_B_COLOR_R_INPUT && input->getTag() <= m_TAG_GRADIENT_B_COLOR_A_INPUT) {
            updateGradientColorB(to3B(*colorPtr));
        }
    }
    this->updateState(input);
}

void DTColorPickerPopup::setGradientChangedCallback(Function<void(GradientData const& data)> callback) {
    m_gradientChangedCallback = std::move(callback);
}

void DTColorPickerPopup::setGradientEnabledChangedCallback(Function<void(bool enabled)> callback) {
    m_gradientEnabledChangedCallback = std::move(callback);
}

void DTColorPickerPopup::onGradientPageOpen(CCNode* page) {
    auto allEnabled = m_gradientEnabled && AuthManager::isDoner();

    setAllChildrenEnabled(page, allEnabled);

    m_gradientDisabledFG->setVisible(!allEnabled);

    auto enableEnabled = AuthManager::isDoner();

    m_gradientEnabledToggle->setEnabled(enableEnabled);
    m_gradientEnabledMenu->setEnabled(enableEnabled);
    m_gradientEnabledToggle->setOpacity(enableEnabled ? 255 : 128);

    m_donorLabel->setVisible(!enableEnabled);
}

#pragma endregion
#pragma region Wave

void DTColorPickerPopup::updateWaveEnabledPosition() {
    if (!m_waveEnabledMenu || !m_title || !m_wavePage) return;

    auto positionInMainLayer = ccp(
        m_title->getPositionX() - m_title->getScaledContentWidth() / 2 - 15.0f - m_waveEnabledMenu->getScaledContentWidth(),
        m_title->getPositionY() - m_waveEnabledMenu->getScaledContentHeight() / 2
    );
    auto positionInWorld = m_mainLayer->convertToWorldSpace(positionInMainLayer);
    m_waveEnabledMenu->setPosition(m_wavePage->convertToNodeSpace(positionInWorld));
}

void DTColorPickerPopup::createWavePage(WaveData const& data) {
    auto popupBg = m_mainLayer->getChildByID("popup-bg");
    if (!popupBg)
        return;

    m_waveData = data;
    m_waveData.m_speed = std::clamp(m_waveData.m_speed, m_WAVE_SPEED_LIMITS.x, m_WAVE_SPEED_LIMITS.y);
    m_waveData.m_distanceY = std::clamp(m_waveData.m_distanceY, m_WAVE_DISTANCE_LIMITS.x, m_WAVE_DISTANCE_LIMITS.y);
    m_waveData.m_distanceX = std::clamp(m_waveData.m_distanceX, m_WAVE_DISTANCE_LIMITS.x, m_WAVE_DISTANCE_LIMITS.y);
    m_waveData.m_offsetPerIndex = std::clamp(m_waveData.m_offsetPerIndex, m_WAVE_OFFSET_LIMITS.x, m_WAVE_OFFSET_LIMITS.y);

    m_wavePage = CCNode::create();
    m_wavePage->setID("wave-page");
    m_mainLayer->addChild(m_wavePage, 0, static_cast<int>(Pages::Wave));
    m_wavePage->setVisible(false);
    m_wavePage->setContentSize(popupBg->getScaledContentSize());
    m_wavePage->setPosition(popupBg->getPosition());
    m_wavePage->setAnchorPoint({.5f, .5f});

    m_waveEnabledMenu = CCMenu::create();
    m_waveEnabledMenu->setID("wave-enabled-menu");

    m_waveEnabledToggle = SimpleToggler::createWithDefaults(.45f, m_waveEnabled);
    m_waveEnabledToggle->setID("wave-enabled-toggle");
    m_waveEnabledToggle->setCallback([this](bool enabled) {
        if (!AuthManager::isDoner()) {
            m_waveEnabledToggle->toggle(enabled);
            return;
        }

        m_waveEnabled = enabled;
        if (m_waveEnabledChangedCallback)
            m_waveEnabledChangedCallback(enabled);

        onWavePageOpen(m_wavePage);
    });
    if (!AuthManager::isDoner()) {
        m_waveEnabledToggle->setEnabled(false);
        m_waveEnabledToggle->setOpacity(128);
    }

    auto enabledText = geode::Label::create("enabled", "bigFont.fnt");
    enabledText->setScale(.45f);

    auto toggleWidth = m_waveEnabledToggle->getScaledContentWidth();
    auto textWidth = enabledText->getScaledContentWidth();
    auto toggleGap = 3.f;
    auto menuWidth = toggleWidth + toggleGap + textWidth;
    auto menuHeight = std::max(
        m_waveEnabledToggle->getScaledContentHeight(),
        enabledText->getScaledContentHeight()
    );
    enabledText->setPosition({textWidth / 2, menuHeight / 2});
    m_waveEnabledToggle->setPosition({textWidth + toggleGap + toggleWidth / 2, menuHeight / 2});
    m_waveEnabledMenu->setContentSize({menuWidth, menuHeight});
    m_waveEnabledMenu->addChild(m_waveEnabledToggle);
    m_waveEnabledMenu->addChild(enabledText);
    m_waveEnabledMenu->setVisible(false);
    m_wavePage->addChild(m_waveEnabledMenu, 2);

    m_waveDisabledFG = NineSlice::create(
        "square02b_001.png", { 0.f, 0.f, 80.f, 80.f }
    );
    m_waveDisabledFG->setID("popup-bg");
    m_waveDisabledFG->setScale(.5f);
    m_waveDisabledFG->setColor({0, 0, 0});
    m_waveDisabledFG->setOpacity(85);
    m_waveDisabledFG->setContentSize({m_size.width * 2 - 40.f, m_size.height * 2 - 140.f});
    m_waveDisabledFG->setZOrder(5);
    m_wavePage->addChildAtPosition(m_waveDisabledFG, Anchor::Center);

    m_waveDonorLabel = RichTextArea::create(
        "<wave>Donor Feature</wave>", "bigFont.fnt"
    );
    m_waveDonorLabel->setID("wave-donor-label");
    m_waveDonorLabel->registerRichTextKey(RichTextKeys::makeWaveKey([] { return true; }));
    m_waveDonorLabel->setText(m_waveDonorLabel->getRawText());
    m_waveDonorLabel->setAlignment(CCTextAlignment::kCCTextAlignmentCenter);
    m_waveDonorLabel->setPosition(m_waveDisabledFG->getPosition());
    m_waveDonorLabel->setZOrder(10);
    m_wavePage->addChild(m_waveDonorLabel);

    m_wavePreview = RichTextArea::create("", "bigFont.fnt", .75f);
    m_wavePreview->setID("wave-preview");
    m_wavePreview->registerRichTextKey(RichTextKeys::makeWaveKey([] { return true; }));
    m_wavePreview->registerRichTextKey(RichTextKeys::makeGradientKey([] { return true; }));
    m_wavePreview->setAlignment(CCTextAlignment::kCCTextAlignmentCenter);
    m_wavePage->addChildAtPosition(m_wavePreview, Anchor::Bottom, {0, 25});

    auto optionsColumn = CCNode::create();
    optionsColumn->setLayout(
        ColumnLayout::create()
            ->setGap(25.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setAutoGrowAxis(0)
    );
    optionsColumn->setID("options-column");
    optionsColumn->setAnchorPoint({0.5f, 0.5f});
    optionsColumn->setPosition(m_wavePage->getContentSize() / 2 + ccp(0, m_wavePreview->getScaledContentHeight() + 5));
    m_wavePage->addChild(optionsColumn);

    auto optionsRow1 = CCNode::create();
    optionsRow1->setLayout(
        RowLayout::create()
            ->setGap(35.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setAutoGrowAxis(0)
    );
    optionsRow1->setID("options-row1");
    optionsRow1->setAnchorPoint({0.5f, 0.5f});
    optionsColumn->addChild(optionsRow1);


    auto optionsRow2 = CCNode::create();
    optionsRow2->setLayout(
        RowLayout::create()
            ->setGap(35.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setAutoGrowAxis(0)
    );
    optionsRow2->setID("options-row2");
    optionsRow2->setAnchorPoint({0.5f, 0.5f});
    optionsColumn->addChild(optionsRow2);

    const CCSize sliderWrapperSize = {120, 12};

    auto timeColumn = CCNode::create();
    timeColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    timeColumn->setID("time-column");
    optionsRow1->addChild(timeColumn);

    timeColumn->setPosition({15, 5});

    auto timeText = geode::Label::create("Time", "goldFont.fnt");
    timeText->setScale(.55f);
    timeText->setID("time-text");
    timeColumn->addChild(timeText);

    auto timeInput = TextInput::create(120.f, "time");
    timeInput->setScale(.7f);
    timeInput->setCallback([&](std::string const& value) {
        waveInputChanged(m_TAG_WAVE_SPEED, value);
    });
    timeInput->setString(fmt::format("{:.2f}", m_waveData.m_speed));
    timeInput->setCommonFilter(CommonFilter::Float);
    timeInput->setID("time-input");
    m_waveInputs[m_TAG_WAVE_SPEED] = timeInput;
    timeColumn->addChild(timeInput);

    auto timeSlider = Slider::create(this, menu_selector(DTColorPickerPopup::waveSliderChanged), .5f);
    timeSlider->setContentSize({0, 0});
    timeSlider->setID("time-slider");
    timeSlider->setTag(m_TAG_WAVE_SPEED);
    timeSlider->setValue((m_waveData.m_speed - m_WAVE_SPEED_LIMITS.x) / (m_WAVE_SPEED_LIMITS.y - m_WAVE_SPEED_LIMITS.x));

    auto timeSliderWrapper = CCNode::create();
    timeSliderWrapper->setContentSize(sliderWrapperSize);
    timeSlider->setPosition(timeSliderWrapper->getContentSize() / 2);
    timeSliderWrapper->addChild(timeSlider);
    timeColumn->addChild(timeSliderWrapper);

    m_waveSliders[m_TAG_WAVE_SPEED] = timeSlider;

    timeColumn->updateLayout();

    //

    auto distanceYColumn = CCNode::create();
    distanceYColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    distanceYColumn->setID("distance-y-column");
    optionsRow2->addChild(distanceYColumn);

    distanceYColumn->setPosition({15, 5});

    auto distanceYText = geode::Label::create("Distance Y", "goldFont.fnt");
    distanceYText->setScale(.55f);
    distanceYText->setID("distance-y-text");
    distanceYColumn->addChild(distanceYText);

    auto distanceYInput = TextInput::create(120.f, "distance-y");
    distanceYInput->setScale(.7f);
    distanceYInput->setCallback([&](std::string const& value) {
        waveInputChanged(m_TAG_WAVE_DISTANCE_Y, value);
    });
    distanceYInput->setString(fmt::format("{:.2f}", m_waveData.m_distanceY));
    distanceYInput->setCommonFilter(CommonFilter::Float);
    distanceYInput->setID("distance-y-input");
    m_waveInputs[m_TAG_WAVE_DISTANCE_Y] = distanceYInput;
    distanceYColumn->addChild(distanceYInput);

    auto distanceYSlider = Slider::create(this, menu_selector(DTColorPickerPopup::waveSliderChanged), .5f);
    distanceYSlider->setContentSize({0, 0});
    distanceYSlider->setID("distance-y-slider");
    distanceYSlider->setTag(m_TAG_WAVE_DISTANCE_Y);
    distanceYSlider->setValue((m_waveData.m_distanceY - m_WAVE_DISTANCE_LIMITS.x) / (m_WAVE_DISTANCE_LIMITS.y - m_WAVE_DISTANCE_LIMITS.x));
    
    auto distanceYSliderWrapper = CCNode::create();
    distanceYSliderWrapper->setContentSize(sliderWrapperSize);
    distanceYSliderWrapper->addChild(distanceYSlider);
    distanceYSlider->setPosition(distanceYSliderWrapper->getContentSize() / 2);
    distanceYColumn->addChild(distanceYSliderWrapper);

    m_waveSliders[m_TAG_WAVE_DISTANCE_Y] = distanceYSlider;

    distanceYColumn->updateLayout();

    //

    auto distanceXColumn = CCNode::create();
    distanceXColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    distanceXColumn->setID("distance-x-column");
    optionsRow2->addChild(distanceXColumn);

    distanceXColumn->setPosition({15, 5});

    auto distanceXText = geode::Label::create("Distance X", "goldFont.fnt");
    distanceXText->setScale(.55f);
    distanceXText->setID("distance-x-text");
    distanceXColumn->addChild(distanceXText);

    auto distanceXInput = TextInput::create(120.f, "distance-x");
    distanceXInput->setScale(.7f);
    distanceXInput->setCallback([&](std::string const& value) {
        waveInputChanged(m_TAG_WAVE_DISTANCE_X, value);
    });
    distanceXInput->setString(fmt::format("{:.2f}", m_waveData.m_distanceX));
    distanceXInput->setCommonFilter(CommonFilter::Float);
    distanceXInput->setID("distance-x-input");
    m_waveInputs[m_TAG_WAVE_DISTANCE_X] = distanceXInput;
    distanceXColumn->addChild(distanceXInput);

    auto distanceXSlider = Slider::create(this, menu_selector(DTColorPickerPopup::waveSliderChanged), .5f);
    distanceXSlider->setContentSize({0, 0});
    distanceXSlider->setID("distance-x-slider");
    distanceXSlider->setTag(m_TAG_WAVE_DISTANCE_X);
    distanceXSlider->setValue((m_waveData.m_distanceX - m_WAVE_DISTANCE_LIMITS.x) / (m_WAVE_DISTANCE_LIMITS.y - m_WAVE_DISTANCE_LIMITS.x));

    auto distanceXSliderWrapper = CCNode::create();
    distanceXSliderWrapper->setContentSize(sliderWrapperSize);
    distanceXSliderWrapper->addChild(distanceXSlider);
    distanceXSlider->setPosition(distanceXSliderWrapper->getContentSize() / 2);
    distanceXColumn->addChild(distanceXSliderWrapper);

    m_waveSliders[m_TAG_WAVE_DISTANCE_X] = distanceXSlider;

    distanceXColumn->updateLayout();

    //

    auto offsetColumn = CCNode::create();
    offsetColumn->setLayout(
        ColumnLayout::create()
            ->setGap(3.f)
            ->setAxisReverse(true)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setAutoGrowAxis(0)
    );
    offsetColumn->setID("offset-column");
    optionsRow1->addChild(offsetColumn);

    offsetColumn->setPosition({15, 5});

    auto offsetText = geode::Label::create("Offset", "goldFont.fnt");
    offsetText->setScale(.55f);
    offsetText->setID("offset-text");
    offsetColumn->addChild(offsetText);

    auto offsetInput = TextInput::create(120.f, "offset");
    offsetInput->setScale(.7f);
    offsetInput->setCallback([&](std::string const& value) {
        waveInputChanged(m_TAG_WAVE_OFFSET, value);
    });
    offsetInput->setString(fmt::format("{:.2f}", m_waveData.m_offsetPerIndex));
    offsetInput->setCommonFilter(CommonFilter::Float);
    offsetInput->setID("offset-input");
    m_waveInputs[m_TAG_WAVE_OFFSET] = offsetInput;
    offsetColumn->addChild(offsetInput);

    auto offsetSlider = Slider::create(this, menu_selector(DTColorPickerPopup::waveSliderChanged), .5f);
    offsetSlider->setID("offset-slider");
    offsetSlider->setTag(m_TAG_WAVE_OFFSET);
    offsetSlider->setValue((m_waveData.m_offsetPerIndex - m_WAVE_OFFSET_LIMITS.x) / (m_WAVE_OFFSET_LIMITS.y - m_WAVE_OFFSET_LIMITS.x));

    auto offsetSliderWrapper = CCNode::create();
    offsetSliderWrapper->setContentSize(sliderWrapperSize);
    offsetSlider->setPosition(offsetSliderWrapper->getContentSize() / 2);
    offsetSliderWrapper->addChild(offsetSlider);
    offsetColumn->addChild(offsetSliderWrapper);

    m_waveSliders[m_TAG_WAVE_OFFSET] = offsetSlider;

    offsetColumn->updateLayout();


    optionsRow1->updateLayout();
    optionsRow2->updateLayout();
    optionsColumn->updateLayout();

    updateWaveData();

    setAllChildrenEnabled(m_wavePage, false);
}

void DTColorPickerPopup::waveInputChanged(int tag, std::string const& value) {
    auto numRes = geode::utils::numFromString<float>(value);
    if (numRes.isErr())
        return;

    setWaveValue(tag, numRes.unwrap(), false);
}

void DTColorPickerPopup::waveSliderChanged(cocos2d::CCObject* sender) {
    auto slider = typeinfo_cast<SliderTouchLogic*>(typeinfo_cast<CCNode*>(sender)->getParent())->m_slider;
    if (!slider)
        return;

    CCPoint limits;
    auto tag = slider->getTag();
    if (tag == m_TAG_WAVE_SPEED)
        limits = m_WAVE_SPEED_LIMITS;
    else if (tag == m_TAG_WAVE_DISTANCE_Y || tag == m_TAG_WAVE_DISTANCE_X)
        limits = m_WAVE_DISTANCE_LIMITS;
    else if (tag == m_TAG_WAVE_OFFSET)
        limits = m_WAVE_OFFSET_LIMITS;
    else
        return;

    auto value = limits.x + (limits.y - limits.x) * slider->getValue();
    setWaveValue(slider->getTag(), value, true);
}

void DTColorPickerPopup::setWaveValue(int tag, float value, bool updateInput) {

    CCPoint limits;
    float* waveValue = nullptr;
    if (tag == m_TAG_WAVE_SPEED) {
        limits = m_WAVE_SPEED_LIMITS;
        waveValue = &m_waveData.m_speed;
    }
    else if (tag == m_TAG_WAVE_DISTANCE_Y) {
        limits = m_WAVE_DISTANCE_LIMITS;
        waveValue = &m_waveData.m_distanceY;
    }
    else if (tag == m_TAG_WAVE_DISTANCE_X) {
        limits = m_WAVE_DISTANCE_LIMITS;
        waveValue = &m_waveData.m_distanceX;
    }
    else if (tag == m_TAG_WAVE_OFFSET) {
        limits = m_WAVE_OFFSET_LIMITS;
        waveValue = &m_waveData.m_offsetPerIndex;
    }
    else {
        return;
    }

    *waveValue = std::clamp(value, limits.x, limits.y);

    for (const auto& [sliderTag, slider] : m_waveSliders) {
        if (sliderTag != tag) continue;

        slider->setValue((*waveValue - limits.x) / (limits.y - limits.x));
        break;
    }

    if (updateInput) {
        for (const auto& [inputTag, input] : m_waveInputs) {
            if (inputTag != tag) continue;

            input->setString(fmt::format("{:.2f}", *waveValue));
            break;
        }
    }

    updateWaveData();
}

void DTColorPickerPopup::updateWaveData() {
    updateWavePreview();

    if (m_waveChangedCallback)
        m_waveChangedCallback(m_waveData);
}

void DTColorPickerPopup::updateWavePreview() {
    if (!m_wavePreview) return;

    auto sample = fmt::format(
        "<wave={},{},{},{}>Wave Preview</wave>",
        m_waveData.m_speed,
        m_waveData.m_distanceY,
        m_waveData.m_distanceX,
        m_waveData.m_offsetPerIndex
    );

    if (m_gradientEnabled && AuthManager::isDoner()) {
        sample = fmt::format(
            "<gradient={},{},{},{}>{}</gradient>",
            cc4bToHexString(m_gradientColorA),
            cc4bToHexString(m_gradientColorB),
            m_duration,
            m_stagger,
            sample
        );
    }

    m_wavePreview->setText(sample);
}

void DTColorPickerPopup::onWavePageOpen(CCNode* page) {
    auto allEnabled = m_waveEnabled && AuthManager::isDoner();
    setAllChildrenEnabled(page, allEnabled);
    m_waveDisabledFG->setVisible(!allEnabled);

    auto isDoner = AuthManager::isDoner();
    m_waveEnabledToggle->setEnabled(isDoner);
    m_waveEnabledMenu->setEnabled(isDoner);
    m_waveEnabledToggle->setOpacity(isDoner ? 255 : 128);
    m_waveDonorLabel->setVisible(!isDoner);
}

void DTColorPickerPopup::setWaveChangedCallback(Function<void(WaveData const& data)> callback) {
    m_waveChangedCallback = std::move(callback);
}

void DTColorPickerPopup::setWaveEnabledChangedCallback(Function<void(bool enabled)> callback) {
    m_waveEnabledChangedCallback = std::move(callback);
}


#pragma endregion

void DTColorPickerPopup::setAllChildrenEnabled(CCNode* node, bool enabled) {
    if (!node) return;

    auto processNode = [&](CCNode* n) -> bool {
        
        if (auto control = typeinfo_cast<CCControl*>(n)) {
            control->setEnabled(enabled);
        }
        else if (auto input = typeinfo_cast<TextInput*>(n)) {
            input->setEnabled(enabled);

            return false;
        }
        else if (auto menuItem = typeinfo_cast<CCMenuItem*>(n)) {
            menuItem->setEnabled(enabled);
        }
        else if (auto menu = typeinfo_cast<CCMenu*>(n)) {
            menu->setEnabled(enabled);
        }
        else if (auto slider = typeinfo_cast<Slider*>(n)) {
            if (enabled)
                Dev::setSliderEnabled(slider, true);
            else {
                auto value = slider->getValue();
                Dev::setSliderEnabled(slider, false);
                slider->setValue(value);
            }
        }

        return true;
    };

    if (!processNode(node)) return;

    for (auto child : CCArrayExt<CCNode*>(node->getChildren())) {
        setAllChildrenEnabled(child, enabled);
    }
}
