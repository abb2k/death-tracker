#include "DTLoadingNode.hpp"

#include <managers/StatsManager.hpp>
#include <utils/Settings.hpp>

DTLoadingNode* DTLoadingNode::m_instance = nullptr;

DTLoadingNode* DTLoadingNode::get() {
    if (!m_instance) {
        m_instance = new DTLoadingNode();
        if (m_instance && m_instance->init()) {
            m_instance->autorelease();
        } else {
            delete m_instance;
            m_instance = nullptr;
        }
    }
    return m_instance;
}

bool DTLoadingNode::init() {
    if (!CCNodeRGBA::init()) return false;
    this->setCascadeOpacityEnabled(true);

    auto progressHolder = CCNodeRGBA::create();
    progressHolder->setCascadeOpacityEnabled(true);
    progressHolder->setContentSize({150, 10});
    this->addChild(progressHolder);

    m_progressBg = CCScale9Sprite::create("square02b_small.png");
    m_progressBg->setOpacity(DTLoadingNode::m_progressBgOpacity);
    m_progressBg->setCascadeOpacityEnabled(true);
    m_progressBg->setScale(.25f);
    m_progressBg->setContentSize(progressHolder->getContentSize() / m_progressBg->getScale());
    m_progressBg->setPosition(progressHolder->getContentSize() / 2);
    progressHolder->addChild(m_progressBg);

    m_statusLabel = geode::Label::create("Loading...", "bigFont.fnt");
    m_statusLabel->setCascadeOpacityEnabled(true);
    m_statusLabel->setLimitLabelWidth(40, .3f);
    this->addChild(m_statusLabel);

    m_progressFill = CCScale9Sprite::create("square02b_small.png");
    m_progressFill->setCascadeOpacityEnabled(true);
    m_progressFill->setAnchorPoint({0, 0});
    m_progressFill->setContentSize(m_progressBg->getContentSize());
    m_progressFill->setScaleX(0);
    m_progressBg->addChild(m_progressFill);

    auto spinningSkull = CCSprite::createWithSpriteFrameName("miniSkull_001.png");

    auto skullHolder = CCNodeRGBA::create();
    skullHolder->setCascadeOpacityEnabled(true);
    skullHolder->setContentSize(spinningSkull->getContentSize());
    spinningSkull->setCascadeOpacityEnabled(true);
    skullHolder->addChild(spinningSkull);
    spinningSkull->setPosition(skullHolder->getContentSize() / 2);
    this->addChild(skullHolder);

    spinningSkull->runAction(CCRepeatForever::create(CCSpawn::create(
        CCRotateBy::create(1.0f, 0, 360),
        CCSequence::create(
            CCSkewTo::create(.25f, 0, 30),
            CCSkewTo::create(.25f, 0, 0),
            CCSkewTo::create(.25f, 0, -30),
            CCSkewTo::create(.25f, 0, 0),
            nullptr
        ),
        nullptr
    )));
    
    OverlayManager::get()->addChild(this);

    this->setLayout(SimpleAxisLayout::create(Axis::Column)
        ->setMainAxisScaling(AxisScaling::ScaleDown)
        ->setCrossAxisScaling(AxisScaling::ScaleDown)
        ->setMainAxisAlignment(MainAxisAlignment::Even)
        ->setMinRelativeScale(std::nullopt)
        ->setMaxRelativeScale(std::nullopt)
        ->setMainAxisDirection(AxisDirection::BottomToTop)
        ->setGap(2.5f)
    );

    this->setContentSize({100, 35});
    this->setPositionY(8);

    this->updateLayout();

    m_saveProcessStartedListener = StatsManager::SaveProcessStartedEvent().listen([this]() {
        this->setProgress(0);
        m_statusLabel->setString("Starting...");

        if (PlayLayer::get() && !PlayLayer::get()->m_isPaused) return;

        if (!Settings::getSaveBarVisibility()) return;

        this->stopAllActions();
        this->runAction(CCFadeTo::create(0.25f, 255));
    });

    m_saveProcessProgressListener = StatsManager::SaveProcessProgressEvent().listen([this](float progress, const std::string& state) {
        this->setProgress(progress);
        m_statusLabel->setString(state.c_str());
    });

    m_saveProcessFinishedListener = StatsManager::SaveProcessCompletedEvent().listen([this](const std::string&) {
        this->stopAllActions();
        this->runAction(CCFadeTo::create(0.25f, 0));
    });
    
    m_saveProcessCancelledListener = StatsManager::SaveProcessCancelledEvent().listen([this]() {
        this->stopAllActions();
        this->runAction(CCFadeTo::create(0.25f, 0));
    });

    this->setOpacity(0);
    this->setID("dt-loading-node");
    
    return true;
}

void DTLoadingNode::updateDisplayedOpacity(GLubyte opacity) {
    CCNodeRGBA::updateDisplayedOpacity(opacity);
    if (m_progressBg)
        m_progressBg->setOpacity(DTLoadingNode::m_progressBgOpacity * (m_progressBg->getDisplayedOpacity() / 255.0f));
}

void DTLoadingNode::setProgress(float progress) {
    if (m_progressFill)
        m_progressFill->setScaleX(progress);
}