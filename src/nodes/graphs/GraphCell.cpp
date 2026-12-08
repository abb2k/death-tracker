#include "GraphCell.hpp"

#include <managers/StatsManager.hpp>
#include <nodes/DTLayer.hpp>

#include <nodes/general/SimpleToggler.hpp>
#include <nodes/general/OptionSwitcher.hpp>
#include <nodes/general/SessionSelector.hpp>
#include <nodes/general/FloatingList.hpp>

GraphCell* GraphCell::create(float width, const DTGraphInfo& graphInfo) {
    auto ret = new GraphCell();
    
    if (ret && ret->init(width, graphInfo)) {
        ret->autorelease();
        return ret;
    }

    delete ret;
    return nullptr;
}

bool GraphCell::init(float width, const DTGraphInfo& graphInfo) {
    if (!CCNode::init()) return false;

    setID("graph-cell");
    this->setContentSize({width, 45});

    this->m_graphInfo = graphInfo;

    m_everythingParent = CCNode::create();
    m_everythingParent->setAnchorPoint({0, 0});
    m_everythingParent->setPositionX(0);
    m_everythingParent->ignoreAnchorPointForPosition(false);
    this->addChild(m_everythingParent);

    m_bg = CCScale9Sprite::create("square01_001.png");
    m_bg->setAnchorPoint({0, 1});
    m_bg->setScale(.2f);
    m_bg->setContentSize((this->getContentSize() - ccp(0, 2.5f)) / m_bg->getScale());
    m_bg->setPositionY(m_bg->getScaledContentHeight());
    m_everythingParent->addChild(m_bg);

    m_everythingParent->setContentSize(m_bg->getScaledContentSize());

    m_mainMenu = CCMenu::create();
    m_mainMenu->setPosition({0, 0});
    m_mainMenu->setZOrder(1);
    m_everythingParent->addChild(m_mainMenu);

    return true;
}

void GraphCell::setOrderPos(int pos) {
    m_graphInfo.m_orderPos = pos;
    this->setZOrder(pos);
    onInfoChanged(true);
}

bool GraphCell::setName(const std::string& name) {
    if (!m_canChangeNameTo(name, this)) return false;

    m_oldName = m_graphInfo.m_name;

    m_graphInfo.m_name = name;
    m_label->setText(name);
    onInfoChanged(true);

    return true;
}
void GraphCell::setCoverage(DTGraphCoverage coverage) {
    m_graphInfo.m_coverage = coverage;
    onInfoChanged(true);
}
void GraphCell::setType(DTGraphType type) {
    m_graphInfo.m_type = type;
    m_typeSwitcher->setValue(type, false);
    onInfoChanged(true);
}

void GraphCell::setThickness(float thickness) {
    m_graphInfo.m_thickness = thickness;
    onInfoChanged(true);
}
void GraphCell::setOutlineThickness(float outlineThickness) {
    m_graphInfo.m_outlineThickness = outlineThickness;
    onInfoChanged(true);
}
void GraphCell::setPointSize(float pointSize) {
    m_graphInfo.m_pointScale = pointSize;
    onInfoChanged(true);
}
void GraphCell::setColor(ccColor4B color) {
    m_graphInfo.m_color = color;
    m_innerColor->setColor({m_graphInfo.m_color.r, m_graphInfo.m_color.g, m_graphInfo.m_color.b});
    m_innerColor->setOpacity(m_graphInfo.m_color.a);
    onInfoChanged(true);
}
void GraphCell::setOutlineColor(ccColor4B color) {
    m_graphInfo.m_outlineColor = color;
    m_outerColor->setColor({m_graphInfo.m_outlineColor.r, m_graphInfo.m_outlineColor.g, m_graphInfo.m_outlineColor.b});
    m_outerColor->setOpacity(m_graphInfo.m_outlineColor.a);
    onInfoChanged(true);
}
void GraphCell::setPointColor(ccColor4B color) {
    m_graphInfo.m_pointColor = color;
    onInfoChanged(true);
}

void GraphCell::onInfoChanged(bool updateGraph) {
    if (updateGraph && m_onInfoChangedCallback != NULL)
        m_onInfoChangedCallback(this);
}

void GraphCell::setEnabledInfo(bool b, bool changeToggler, bool callback) {
    this->m_graphInfo.m_isEnabled = b;
    if (changeToggler)
        m_enableToggleBtn->toggle(b);
    if (callback)
        m_onEnabledChanged(this);

    onInfoChanged(true);
}

void GraphCell::deleteMe() {
    m_beforeDeletion(m_graphInfo, this);
    this->removeMeAndCleanup();
    
    m_onDeleted(m_graphInfo);
}

void GraphCell::sendNewSession(int index) {
    if (!(m_graphInfo.m_coverage == DTGraphCoverage::SessionCover ||
        m_graphInfo.m_coverage == DTGraphCoverage::SessionRunsCover ||
        m_graphInfo.m_coverage == DTGraphCoverage::SectionSessionCover)) return;

    auto session = DTLayer::get()->loadSessionFromSave(index);
    std::optional<Session> sessionOpt = session.isOk() ? std::make_optional(session.unwrap()) : std::nullopt;
    
    if (m_onNewSession != NULL)
        m_onNewSession(this, std::move(sessionOpt));
}

void GraphCell::resendSession() {
    sendNewSession(m_sessionSelector->getCurrentCount());
}

void GraphCell::sendNewSection() {
    if (m_graphInfo.m_coverage != DTGraphCoverage::SectionContentCover || m_sections.empty() || !m_onNewSection) return;

    if (m_selectedSectionIndex >= m_sections.size()) return;

    updateSectionSelector();
    m_onNewSection(this, m_sections[m_selectedSectionIndex]);
}

void GraphCell::updateSectionSelector() {
    if (m_sections.empty() || m_selectedSectionIndex >= m_sections.size()) return;

    auto buttonSpr = ButtonSprite::create(m_sections[m_selectedSectionIndex].m_name.c_str());
    buttonSpr->setScale(std::min(.45f, (m_sectionContainer->getContentWidth() - 10) / buttonSpr->getContentWidth()));
    m_sectionSelectorBtn->setSprite(buttonSpr);
}

void GraphCell::resendSection() {
    sendNewSection();
}

void GraphCell::setEnabled(bool value) {
    m_runInput->setEnabled(value);
    m_sessionSelector->setEnabled(value);
    m_sectionSelectorBtn->setEnabled(value && !m_sections.empty());
}

void GraphCell::onRunSelectHelper(CCObject*) {
    if (m_runsFloatList->isOpened()) {
        m_runsFloatList->close();
    }
    else {
        m_runsFloatList->open();
    }
}

void GraphCell::onSectionSelectHelper(CCObject*) {
    if (m_sectionsFloatList->isOpened()) {
        m_sectionsFloatList->close();
    }
    else {
        m_sectionsFloatList->open();
    }
}

void GraphCell::setOnArrowCallback(Function<void(GraphCell* cell, bool up)> callback) {
    m_onArrowCallback = std::move(callback);
}

void GraphCell::setOnOptionsCallback(Function<void(GraphCell* cell)> callback) {
    m_onOptionsCallback = std::move(callback);
}

void GraphCell::setOnEnabledChanged(Function<void(GraphCell* cell)> callback) {
    m_onEnabledChanged = std::move(callback);
}

void GraphCell::setOnInfoChangedCallback(Function<void(GraphCell* cell)> callback) {
    m_onInfoChangedCallback = std::move(callback);
}

void GraphCell::setCanChangeNameTo(Function<bool(const std::string&, GraphCell*)> callback) {
    m_canChangeNameTo = std::move(callback);
}

void GraphCell::setBeforeDeletion(Function<void(DTGraphInfo, GraphCell*)> callback) {
    m_beforeDeletion = std::move(callback);
}

void GraphCell::setOnDeleted(Function<void(DTGraphInfo)> callback) {
    m_onDeleted = std::move(callback);
}

void GraphCell::setOnNewSession(Function<void(GraphCell* cell, std::optional<Session>)> callback) {
    m_onNewSession = std::move(callback);
}

void GraphCell::setOnNewRun(Function<void(GraphCell* cell, int)> callback) {
    m_onNewRun = std::move(callback);
}

void GraphCell::setOnNewSection(Function<void(GraphCell* cell, Section)> callback) {
    m_onNewSection = std::move(callback);
}