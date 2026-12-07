#include "DTProfilePage.hpp"

#include <managers/AuthManager.hpp>

void DTProfilePage::loadPageFromUserInfo(GJUserScore* user) {
    ProfilePage::loadPageFromUserInfo(user);

    if (!user || !Loader::get()->isModLoaded("jouca.badgesapi") || !Loader::get()->isModLoaded("dasshu.badgified")) return;

    int accountID = user->m_accountID;
    std::string username = user->m_userName;

    AuthManager::getDonors([
        self = WeakRef(this),
        accountID,
        username = std::move(username)
    ](std::vector<int> donors) mutable {
        auto page = self.lock();
        if (!page || std::ranges::find(donors, accountID) == donors.end()) return;

        page->createBadge(
            "doner-badge",
            "Death Tracker Donator",
            fmt::format("<cg>{}</c> has <cs>donated</c> to the development of\n<cc>Death Tracker</c>! :D", username),
            -1
        );
    });
}

void DTProfilePage::createBadge(std::string_view ID, std::string_view name, std::string_view description, const int& orderPrio){
    if (!m_mainLayer) return;

    auto username_menu = typeinfo_cast<CCMenu*>(m_mainLayer->getChildByIDRecursive("username-menu"));
    if (!username_menu || username_menu->getChildByID(fmt::format("{}-badge", ID))) return;

    auto yourBadge = CCSprite::createWithSpriteFrameName(fmt::format("{}.png"_spr, ID).c_str());
    if (!yourBadge) return;

    yourBadge->setScale(.85f);
    auto bButton = CCMenuItemSpriteExtra::create(
        yourBadge,
        nullptr,
        this,
        menu_selector(DTProfilePage::onBadgeClicked)
    );
    if (!bButton) return;

    bButton->setID(fmt::format("{}-badge", ID));
    bButton->setZOrder(-orderPrio);
    username_menu->addChild(bButton);

    m_fields->m_allBadges.insert(std::make_pair(bButton, std::make_pair(name, description)));
    username_menu->updateLayout();
}

void DTProfilePage::onBadgeClicked(CCObject* sender){
    if (m_fields->m_allBadges.contains(sender)){
        geode::createQuickPopup(m_fields->m_allBadges[sender].first.c_str(), m_fields->m_allBadges[sender].second.c_str(), "OK", nullptr, [](auto _, auto __){});
    }   
}


// void DTProfilePage::isUserInBadge(std::string_view badgeID, const int& accountID, const Badge& badge) {
//     bool found = false;
//     data::getPlayersData().listen([&found, badgeID, accountID, badge] (Result<std::vector<PlayerData>>* playersData) {
//         auto playerData = playersData->unwrapOrDefault();
//         if (playerData.empty()) {
//             return;
//         }

//         PlayerData myPlayer {};
//         bool didFindPlayer = false;

//         for (const auto& player : playerData) {
//             if (player.accountID == accountID) {
//                 myPlayer = player;
//                 didFindPlayer = true;
//                 break;
//             }
//         }

//         if (!didFindPlayer) {
//             return;
//         }

//         if (std::ranges::find(myPlayer.staffIDs, badgeID) == myPlayer.staffIDs.end() && std::ranges::find(myPlayer.achievementIDs, badgeID) == myPlayer.achievementIDs.end()) {
//             return;
//         }

//         showBadge(badge);
//     });
// }

$on_mod(Loaded) {
    registerBadge(
        "doner-badge"_spr,
        "Death Tracker Donator",
        "<cg>This user</c> has <cs>donated</c> to the development of\n<cc>Death Tracker</c>! :D",
        [] (const Badge& badge) {
            CCSprite* theBadgeSprite = CCSprite::createWithSpriteFrameName("doner-badge.png"_spr);

            AuthManager::getDonors([badge, spr = geode::Ref(theBadgeSprite)](std::vector<int> donors) mutable {
                if (std::ranges::find(donors, badge.user.data()->m_accountID) != donors.end()) {
                    showBadge(badge, spr);
                }
            });
        }
    );
};