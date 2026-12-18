#include "DTMenuLayer.hpp"

#include <nodes/general/popup/FileConversionLayer.hpp>
#include <arc/task/Yield.hpp>
#include <utils/Save.hpp>

#include <nodes/general/DTLoadingNode.hpp>

bool DTMenuLayer::init() {
    if (!MenuLayer::init()) return false;

    if (Save::getLastOpenedVersion() != Mod::get()->getVersion().toNonVString() && !Save::getDidConvertToV3())
        arc::spawn(awaitOpening());

    DTLoadingNode::get();
    
    return true;
}

arc::Future<> DTMenuLayer::awaitOpening() {
    co_await arc::yield();

    geode::queueInMainThread([&]() {
        auto fcLayer = FileConversionLayer::create(true);
        fcLayer->show();
    });
}