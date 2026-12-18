#pragma once

using namespace geode::prelude;

class DTLoadingNode : public CCNodeRGBA {
public:
    static DTLoadingNode* get();

private:
    bool init() override;

    geode::Label* m_statusLabel = nullptr;

    CCScale9Sprite* m_progressFill = nullptr;
    CCScale9Sprite* m_progressBg = nullptr;

    static constexpr GLubyte m_progressBgOpacity = 90;

    void setProgress(float progress);

    static DTLoadingNode* m_instance;

    ListenerHandle m_saveProcessProgressListener;
    ListenerHandle m_saveProcessStartedListener;
    ListenerHandle m_saveProcessFinishedListener;
    ListenerHandle m_saveProcessCancelledListener;

    void updateDisplayedOpacity(GLubyte opacity) override;
};