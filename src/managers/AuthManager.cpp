#include "AuthManager.hpp"

#include <dankmeme.argon/argon.hpp>

bool AuthManager::m_isDoner = false;
bool AuthManager::m_lastSentDonberState = false;

std::optional<int> AuthManager::m_lastValidatedAccountId = std::nullopt;
std::optional<std::vector<int>> AuthManager::m_donors = std::nullopt;
bool AuthManager::m_donorsLoading = false;
std::vector<Function<void(std::vector<int>)>> AuthManager::m_donorCallbacks;

void AuthManager::authForDoner(bool forceCheck) {
    int accountId = GJAccountManager::get()->m_accountID;

    if (!m_lastValidatedAccountId.has_value())
        m_lastValidatedAccountId = accountId;
    else if (m_lastValidatedAccountId.value() != accountId)
        m_lastValidatedAccountId = accountId;
    else {
        if (accountId <= 0) {
            m_isDoner = false;
            sendDonerChangedEvent();

            return;
        }

        if (!forceCheck)
            return;
    }

    async::spawn(
        argon::startAuth(),
        [accountId](Result<std::string> result) {
            if (result.isOk()) {
                auto token = std::move(result).unwrap();
                checkDoner(token, accountId);
            } else {
                m_isDoner = false;
                sendDonerChangedEvent();
            }
        }
    );
}

void AuthManager::getDonors(Function<void(std::vector<int>)> callback) {
    if (m_donors.has_value()) {
        auto donors = m_donors.value();
        Loader::get()->queueInMainThread([callback = std::move(callback), donors = std::move(donors)]() mutable {
            callback(std::move(donors));
        });
        return;
    }

    m_donorCallbacks.push_back(std::move(callback));
    fetchDonors();
}

void AuthManager::fetchDonors() {
    if (m_donorsLoading) return;
    m_donorsLoading = true;

    auto req = web::WebRequest();
    async::spawn(
        req.get("https://api.abb2k.me/death-tracker/v1/get-doners"),
        [](web::WebResponse response) {
            std::optional<std::vector<int>> donors;

            if (response.ok() && response.json().isOk()) {
                auto json = std::move(response.json()).unwrap();
                auto donorsRes = json["data"].as<std::vector<int>>();

                if (donorsRes.isOk()) {
                    donors = std::move(donorsRes).unwrap();
                }
            }

            Loader::get()->queueInMainThread([donors = std::move(donors)]() mutable {
                if (donors.has_value()) {
                    m_donors = donors;
                }

                m_donorsLoading = false;

                auto callbacks = std::move(m_donorCallbacks);
                m_donorCallbacks.clear();

                auto result = donors.value_or(std::vector<int>());
                for (auto& callback : callbacks) {
                    callback(result);
                }
            });
        }
    );
}

void AuthManager::refreshDonors() {
    if (!m_donors.has_value() || m_donors->empty()) return;

    fetchDonors();
}

void AuthManager::checkDoner(std::string_view token, int accountId) {
    auto req = web::WebRequest();
    req.bodyString(fmt::format("{{ \"authToken\": \"{}\" }}", token));

    async::spawn(
        req.post("https://api.abb2k.me/death-tracker/v1/donor-auth-validation"),
        [accountId](web::WebResponse result) {

            if (!result.json().isOk()) {
                m_isDoner = false;
                sendDonerChangedEvent();
                return;
            }

            auto json = std::move(result.json()).unwrap();

            if (!json.contains("success")) {
                m_isDoner = false;
                sendDonerChangedEvent();
                return;
            }

            auto successRes = json["success"].asBool();

            if (!successRes.isOk()) {
                m_isDoner = false;
                sendDonerChangedEvent();
                return;
            }

            m_isDoner = successRes.unwrap();

            if (m_isDoner) {
                refreshDonors();
            }

            sendDonerChangedEvent();
        }
    );
}

bool AuthManager::isDoner(){
    return m_isDoner;
}

void AuthManager::sendDonerChangedEvent() {
    if (m_lastSentDonberState == m_isDoner) return;

    m_lastSentDonberState = m_isDoner;
    OnDonerStateChangedEvent().send(m_isDoner);
}