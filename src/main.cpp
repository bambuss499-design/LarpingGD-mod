#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include "Macro.hpp"
#include "MacroManager.hpp"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

using namespace geode::prelude;

namespace {

void showAlert(const char* title, const std::string& description) {
    FLAlertLayer::create(title, gd::string(description.c_str()), "OK")->show();
}

std::string getExtension(const std::filesystem::path& path) {
    return path.extension().string();
}

} // namespace

// Pause menu controls are attached to the actual level pause overlay, not a
// separate menu or the main menu. The picker deliberately includes an
// "All files" filter; the parser identifies files by their contents and
// treats the extension as only a hint for ambiguous binary layouts.
class $modify(MacroAssistPauseLayer, PauseLayer) {
    struct Fields {
        cocos2d::CCLabelBMFont* statusLabel = nullptr;
        async::TaskHolder<Result<std::optional<std::filesystem::path>>> pickTask;
    };

    void customSetup() {
        PauseLayer::customSetup();

        auto winSize = CCDirector::sharedDirector()->getWinSize();

        auto status = cocos2d::CCLabelBMFont::create("Macro Assist: no macro loaded", "goldFont.fnt");
        if (status) {
            status->setScale(0.42f);
            status->setPosition(ccp(winSize.width * 0.5f, winSize.height * 0.17f));
            this->addChild(status, 100);
            m_fields->statusLabel = status;
        }

        auto menu = cocos2d::CCMenu::create();
        if (!menu) return;
        menu->setPosition(ccp(winSize.width * 0.5f, winSize.height * 0.105f));
        this->addChild(menu, 101);

        auto importLabel = cocos2d::CCLabelBMFont::create("Import Macro", "goldFont.fnt");
        auto unloadLabel = cocos2d::CCLabelBMFont::create("Unload", "goldFont.fnt");
        if (importLabel) {
            auto importButton = CCMenuItemSpriteExtra::create(
                importLabel, this, menu_selector(MacroAssistPauseLayer::onImportMacro)
            );
            if (importButton) {
                importButton->setScale(0.72f);
                importButton->setPosition(ccp(-72.f, 0.f));
                menu->addChild(importButton);
            }
        }
        if (unloadLabel) {
            auto unloadButton = CCMenuItemSpriteExtra::create(
                unloadLabel, this, menu_selector(MacroAssistPauseLayer::onUnloadMacro)
            );
            if (unloadButton) {
                unloadButton->setScale(0.72f);
                unloadButton->setPosition(ccp(72.f, 0.f));
                menu->addChild(unloadButton);
            }
        }

        this->updateMacroStatus();
    }

    void onImportMacro(CCObject*) {
        using namespace geode::utils::file;

        m_fields->pickTask.spawn(
            pick(PickMode::OpenFile, FilePickOptions {
                .defaultPath = Mod::get()->getSaveDir(),
                .filters = {
                    FilePickOptions::Filter {
                        .description = "Macro files (auto-detect)",
                        .files = {
                            "*.gdr", "*.gdr2", "*.mhr", "*.json", "*.echo", "*.xd",
                            "*.xbot", "*.txt", "*.zbf", "*.kd", "*.rsh", "*.rush",
                            "*.replay", "*.freplay", "*.slc", "*.ybf", "*.ybot",
                            "*.macro", "*.re", "*.re2", "*.re3", "*.re4"
                        }
                    },
                    FilePickOptions::Filter {
                        .description = "All files (detect format from contents)",
                        .files = { "*", "*.*" }
                    }
                }
            }),
            [this](Result<std::optional<std::filesystem::path>> selected) {
                if (selected.isErr()) {
                    showAlert("Macro import failed", selected.unwrapErr());
                    return;
                }

                auto maybePath = std::move(selected).unwrap();
                if (!maybePath.has_value()) return; // user cancelled
                auto path = std::move(maybePath).value();

                auto dataResult = geode::utils::file::readBinary(path);
                if (dataResult.isErr()) {
                    showAlert("Macro import failed", fmt::format("Could not read file: {}", dataResult.unwrapErr()));
                    return;
                }

                auto bytes = std::move(dataResult).unwrap();
                macroassist::Macro macro;
                std::string error;
                if (!macroassist::parseMacro(bytes, getExtension(path), macro, error)) {
                    showAlert("Unsupported macro", error);
                    return;
                }

                if (!macroassist::MacroManager::get().loadMacro(macro, path.string())) {
                    showAlert("Macro import failed", "The selected file did not contain any usable click events.");
                    return;
                }

                this->updateMacroStatus();
            }
        );
    }

    void onUnloadMacro(CCObject*) {
        macroassist::MacroManager::get().unloadMacro();
        this->updateMacroStatus();
    }

    void updateMacroStatus() {
        if (!m_fields->statusLabel) return;

        const auto& manager = macroassist::MacroManager::get();
        std::string text;
        if (!Mod::get()->getSettingValue<bool>("enabled")) {
            text = "Macro Assist: disabled in settings";
        } else if (!manager.hasMacro()) {
            text = "Macro Assist: no macro loaded";
        } else {
            text = manager.macro().format + " loaded - " +
                std::to_string(manager.macro().events.size()) + " input events";
        }
        m_fields->statusLabel->setString(text.c_str());
    }
};

// Input interception belongs on GJBaseGameLayer in 2.2081: PlayLayer inherits
// handleButton and does not redeclare it. Only the active PlayLayer is matched.
class $modify(MacroAssistBaseGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        auto& manager = macroassist::MacroManager::get();
        if (manager.injecting()) {
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            return;
        }

        auto* playLayer = PlayLayer::get();
        if (playLayer &&
            static_cast<GJBaseGameLayer*>(playLayer) == static_cast<GJBaseGameLayer*>(this) &&
            !playLayer->m_isPaused &&
            manager.onButton(down, button, isPlayer1, playLayer->m_timePlayed)) {
            return; // swallow the user's input; manager will inject the macro click
        }

        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto* playLayer = PlayLayer::get();
        if (playLayer &&
            static_cast<GJBaseGameLayer*>(playLayer) == static_cast<GJBaseGameLayer*>(this) &&
            !playLayer->m_isPaused) {
            // m_timePlayed is the game timer in seconds (the 2.2081 binding's
            // getPlayTimerMilli() returns m_timePlayed * 1000).
            macroassist::MacroManager::get().tick(this, playLayer->m_timePlayed);
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(MacroAssistPlayLayer, PlayLayer) {
    void resetLevel() {
        PlayLayer::resetLevel();
        macroassist::MacroManager::get().resetAttempt();
    }

    void onQuit() {
        macroassist::MacroManager::get().unloadMacro();
        PlayLayer::onQuit();
    }
};
