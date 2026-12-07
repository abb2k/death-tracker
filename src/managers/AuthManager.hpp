#pragma once

using namespace geode::prelude;

class OnDonerStateChangedEvent : public Event<OnDonerStateChangedEvent, bool(bool state)> {
public:
    using Event::Event;
};

class AuthManager {
public:
    static void authForDoner(bool forceCheck = false);
    static void getDonors(Function<void(std::vector<int>)> callback);

    static bool isDoner();
private:
    static void checkDoner(std::string_view token, int accountId);
    static void fetchDonors();
    static void refreshDonors();

    static void sendDonerChangedEvent();

    static bool m_isDoner;
    static bool m_lastSentDonberState;

    static std::optional<int> m_lastValidatedAccountId;
    static std::optional<std::vector<int>> m_donors;
    static bool m_donorsLoading;
    static std::vector<Function<void(std::vector<int>)>> m_donorCallbacks;
};