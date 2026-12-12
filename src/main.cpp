#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/Popup.hpp>

#include "Macro.hpp"
#include "MacroManager.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace geode::prelude;

namespace {

void showAlert(const char* title, const std::string& description) {
    FLAlertLayer::create(title, gd::string(description.c_str()), "OK")->show();
}

std::string getExtension(const std::filesystem::path& path) {
    return path.extension().string();
}

std::filesystem::path macrosFolder() {
    return Mod::get()->getSaveDir() / "macros";
}

std::string lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

std::string sourceFilename(const std::string& source) {
    if (source.empty()) return {};
    return std::filesystem::path(source).filename().string();
}

} // namespace

// A dedicated settings/library popup keeps the pause overlay uncluttered. The
// macros folder is scanned in one operation; names are navigated in the popup
// instead of forcing another native file-picker selection for every replay.
class MacroAssistPopup : public Popup {
protected:
    struct LibraryEntry {
        std::filesystem::path path;
        macroassist::Macro macro;
    };

    CCLabelBMFont* m_libraryLabel = nullptr;
    CCLabelBMFont* m_activeLabel = nullptr;
    CCLabelBMFont* m_folderLabel = nullptr;
    CCMenuItemToggler* m_enabledToggle = nullptr;
    CCMenuItemToggler* m_playbackToggle = nullptr;
    CCMenuItemToggler* m_startOffsetToggle = nullptr;
    async::TaskHolder<Result<std::optional<std::filesystem::path>>> m_pickTask;
    std::vector<LibraryEntry> m_library;
    size_t m_libraryIndex = static_cast<size_t>(-1);

    bool init() override {
        if (!Popup::init(400.f, 300.f)) return false;
        m_noElasticity = true;
        this->setTitle("Macro Assist");

        this->addToggleRow(
            "Macro Assist",
            Mod::get()->getSettingValue<bool>("enabled"),
            menu_selector(MacroAssistPopup::onToggleEnabled),
            m_enabledToggle,
            88.f
        );
        this->addToggleRow(
            "Full pattern playback",
            Mod::get()->getSettingValue<bool>("pattern-playback"),
            menu_selector(MacroAssistPopup::onTogglePlayback),
            m_playbackToggle,
            54.f
        );
        this->addToggleRow(
            "Experimental start-position offset",
            Mod::get()->getSettingValue<bool>("start-position-offset"),
            menu_selector(MacroAssistPopup::onToggleStartOffset),
            m_startOffsetToggle,
            20.f
        );

        auto help = CCLabelBMFont::create(
            "Pattern mode starts on your first press and replays all buttons,\nincluding rapid wave inputs. One run per attempt.",
            "bigFont.fnt"
        );
        if (help) {
            help->setScale(.30f);
            m_mainLayer->addChildAtPosition(help, Anchor::Center, ccp(0.f, -10.f));
        }

        m_folderLabel = CCLabelBMFont::create("", "chatFont.fnt");
        if (m_folderLabel) {
            m_folderLabel->setScale(.42f);
            m_mainLayer->addChildAtPosition(m_folderLabel, Anchor::Center, ccp(0.f, -34.f));
        }

        m_libraryLabel = CCLabelBMFont::create("", "bigFont.fnt");
        if (m_libraryLabel) {
            m_libraryLabel->setScale(.36f);
            m_mainLayer->addChildAtPosition(m_libraryLabel, Anchor::Center, ccp(0.f, -54.f));
        }

        m_activeLabel = CCLabelBMFont::create("", "bigFont.fnt");
        if (m_activeLabel) {
            m_activeLabel->setScale(.34f);
            m_mainLayer->addChildAtPosition(m_activeLabel, Anchor::Center, ccp(0.f, -72.f));
        }

        this->addButton("Open Folder", menu_selector(MacroAssistPopup::onOpenFolder), ccp(-135.f, -105.f));
        this->addButton("Scan Folder", menu_selector(MacroAssistPopup::onScanFolder), ccp(-45.f, -105.f));
        this->addButton("Previous", menu_selector(MacroAssistPopup::onPreviousMacro), ccp(45.f, -105.f));
        this->addButton("Next / Load", menu_selector(MacroAssistPopup::onNextMacro), ccp(135.f, -105.f));
        this->addButton("Import File", menu_selector(MacroAssistPopup::onImportMacro), ccp(-70.f, -135.f));
        this->addButton("Unload Macro", menu_selector(MacroAssistPopup::onUnloadMacro), ccp(70.f, -135.f));

        auto folderResult = geode::utils::file::createDirectoryAll(macrosFolder());
        if (folderResult.isErr()) {
            showAlert("Macros folder", folderResult.unwrapErr());
        }
        this->updateFolderLabel();
        this->updateLibraryLabel();
        this->updateActiveLabel();
        return true;
    }

    void addToggleRow(
        const char* labelText,
        bool initialValue,
        SEL_MenuHandler callback,
        CCMenuItemToggler*& output,
        float y
    ) {
        auto label = CCLabelBMFont::create(labelText, "bigFont.fnt");
        if (label) {
            label->setScale(.43f);
            m_mainLayer->addChildAtPosition(label, Anchor::Center, ccp(-54.f, y));
        }

        auto offSprite = ButtonSprite::create("OFF", "goldFont.fnt", "GJ_button_06.png", .65f);
        auto onSprite = ButtonSprite::create("ON", "goldFont.fnt", "GJ_button_01.png", .65f);
        if (!offSprite || !onSprite) return;
        output = CCMenuItemToggler::create(offSprite, onSprite, this, callback);
        if (!output) return;
        output->toggle(initialValue);
        output->setScale(.62f);
        m_buttonMenu->addChildAtPosition(output, Anchor::Center, ccp(145.f, y));
    }

    void addButton(const char* label, SEL_MenuHandler callback, CCPoint position) {
        auto sprite = ButtonSprite::create(label, "goldFont.fnt", "GJ_button_05.png", .7f);
        if (!sprite) return;
        sprite->setScale(.68f);
        auto item = CCMenuItemSpriteExtra::create(sprite, this, callback);
        if (!item) return;
        m_buttonMenu->addChildAtPosition(item, Anchor::Center, position);
    }

    void onToggleEnabled(CCObject* sender) {
        auto* toggle = static_cast<CCMenuItemToggler*>(sender);
        Mod::get()->setSettingValue<bool>("enabled", toggle->isToggled());
    }

    void onTogglePlayback(CCObject* sender) {
        auto* toggle = static_cast<CCMenuItemToggler*>(sender);
        Mod::get()->setSettingValue<bool>("pattern-playback", toggle->isToggled());
    }

    void onToggleStartOffset(CCObject* sender) {
        auto* toggle = static_cast<CCMenuItemToggler*>(sender);
        Mod::get()->setSettingValue<bool>("start-position-offset", toggle->isToggled());
    }

    void onOpenFolder(CCObject*) {
        const auto folder = macrosFolder();
        auto result = geode::utils::file::createDirectoryAll(folder);
        if (result.isErr()) {
            showAlert("Macros folder", fmt::format("Could not create the folder:\n{}", result.unwrapErr()));
            return;
        }
        if (!geode::utils::file::openFolder(folder)) {
            showAlert(
                "Macros folder",
                fmt::format("Could not open this folder on the current platform:\n{}", folder.string())
            );
        }
    }

    void onScanFolder(CCObject*) {
        const auto folder = macrosFolder();
        auto createResult = geode::utils::file::createDirectoryAll(folder);
        if (createResult.isErr()) {
            showAlert("Macro scan failed", createResult.unwrapErr());
            return;
        }

        auto directoryResult = geode::utils::file::readDirectory(folder, false);
        if (directoryResult.isErr()) {
            showAlert("Macro scan failed", directoryResult.unwrapErr());
            return;
        }

        std::vector<LibraryEntry> scanned;
        size_t skipped = 0;
        for (const auto& path : std::move(directoryResult).unwrap()) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec) || ec) continue;
            const auto fileSize = std::filesystem::file_size(path, ec);
            if (ec || fileSize == 0 || fileSize > 64u * 1024u * 1024u) {
                ++skipped;
                continue;
            }

            auto dataResult = geode::utils::file::readBinary(path);
            if (dataResult.isErr()) {
                ++skipped;
                continue;
            }

            auto bytes = std::move(dataResult).unwrap();
            macroassist::Macro macro;
            std::string error;
            if (!macroassist::parseMacro(bytes, getExtension(path), macro, error)) {
                ++skipped;
                continue;
            }
            scanned.push_back(LibraryEntry{path, std::move(macro)});
        }

        std::sort(scanned.begin(), scanned.end(), [](const LibraryEntry& a, const LibraryEntry& b) {
            return lowercase(a.path.filename().string()) < lowercase(b.path.filename().string());
        });
        m_library = std::move(scanned);
        m_libraryIndex = static_cast<size_t>(-1);

        // Prefer a match for the current level, then preserve the currently
        // loaded library item, then use the only available file.
        auto& manager = macroassist::MacroManager::get();
        int currentLevelID = 0;
        std::string currentLevelName;
        if (auto* layer = PlayLayer::get(); layer && layer->m_level) {
            currentLevelID = layer->m_level->m_levelID.value();
            currentLevelName = lowercase(layer->m_level->m_levelName.c_str());
        }
        if (currentLevelID > 0) {
            for (size_t i = 0; i < m_library.size(); ++i) {
                if (m_library[i].macro.levelId == currentLevelID) {
                    m_libraryIndex = i;
                    break;
                }
            }
        }
        if (m_libraryIndex == static_cast<size_t>(-1) && !currentLevelName.empty()) {
            for (size_t i = 0; i < m_library.size(); ++i) {
                if (!m_library[i].macro.levelName.empty() &&
                    lowercase(m_library[i].macro.levelName) == currentLevelName) {
                    m_libraryIndex = i;
                    break;
                }
            }
        }
        if (m_libraryIndex == static_cast<size_t>(-1)) {
            const std::string activeSource = manager.sourceName();
            for (size_t i = 0; i < m_library.size(); ++i) {
                if (!activeSource.empty() && m_library[i].path.string() == activeSource) {
                    m_libraryIndex = i;
                    break;
                }
            }
        }
        if (m_libraryIndex == static_cast<size_t>(-1) && m_library.size() == 1) {
            m_libraryIndex = 0;
        }

        // Auto-load only a strong match or a single unambiguous file; a folder
        // full of unrelated macros must never silently replace the active one.
        if (m_libraryIndex != static_cast<size_t>(-1)) {
            const auto& entry = m_library[m_libraryIndex];
            if (manager.sourceName() != entry.path.string()) {
                manager.loadMacro(entry.macro, entry.path.string(), PlayLayer::get());
            }
        }

        this->updateLibraryLabel(skipped);
        this->updateActiveLabel();
    }

    void onPreviousMacro(CCObject*) {
        if (m_library.empty()) {
            showAlert("Macro library", "Scan the macros folder first. Add supported replay files to that folder.");
            return;
        }
        if (m_libraryIndex == static_cast<size_t>(-1)) {
            m_libraryIndex = 0;
        } else if (m_libraryIndex == 0) {
            m_libraryIndex = m_library.size() - 1;
        } else {
            --m_libraryIndex;
        }
        this->loadLibraryEntry();
    }

    void onNextMacro(CCObject*) {
        if (m_library.empty()) {
            showAlert("Macro library", "Scan the macros folder first. Add supported replay files to that folder.");
            return;
        }
        if (m_libraryIndex == static_cast<size_t>(-1)) {
            m_libraryIndex = 0;
        } else {
            m_libraryIndex = (m_libraryIndex + 1) % m_library.size();
        }
        this->loadLibraryEntry();
    }

    void loadLibraryEntry() {
        if (m_libraryIndex >= m_library.size()) return;
        const auto& entry = m_library[m_libraryIndex];
        if (!macroassist::MacroManager::get().loadMacro(
                entry.macro, entry.path.string(), PlayLayer::get())) {
            showAlert("Macro load failed", "This macro does not contain any usable click events.");
            return;
        }
        this->updateLibraryLabel();
        this->updateActiveLabel();
    }

    void onImportMacro(CCObject*) {
        using namespace geode::utils::file;
        const auto folder = macrosFolder();
        auto createResult = geode::utils::file::createDirectoryAll(folder);
        if (createResult.isErr()) {
            showAlert("Macro import failed", createResult.unwrapErr());
            return;
        }

        m_pickTask.spawn(
            geode::utils::file::pick(geode::utils::file::PickMode::OpenFile, FilePickOptions {
                .defaultPath = folder,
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
                if (!maybePath.has_value()) return;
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

                if (!macroassist::MacroManager::get().loadMacro(
                        macro, path.string(), PlayLayer::get())) {
                    showAlert("Macro import failed", "The selected file did not contain usable click events.");
                    return;
                }
                this->updateActiveLabel();
            }
        );
    }

    void onUnloadMacro(CCObject*) {
        macroassist::MacroManager::get().unloadMacro(PlayLayer::get());
        this->updateActiveLabel();
    }

    void updateFolderLabel() {
        if (!m_folderLabel) return;
        const std::string path = macrosFolder().string();
        m_folderLabel->setString(fmt::format("Drop macros into: {}", path).c_str());
    }

    void updateLibraryLabel(size_t skipped = 0) {
        if (!m_libraryLabel) return;
        std::string text;
        if (m_library.empty()) {
            text = "No supported macros found. Scan after adding files.";
        } else if (m_libraryIndex == static_cast<size_t>(-1)) {
            text = fmt::format("{} macros found. Use Previous / Next to load one.", m_library.size());
        } else {
            text = fmt::format(
                "Folder macro {}/{}: {}",
                m_libraryIndex + 1, m_library.size(),
                m_library[m_libraryIndex].path.filename().string()
            );
        }
        if (skipped > 0) text += fmt::format("  ({} unsupported/skipped)", skipped);
        m_libraryLabel->setString(text.c_str());
    }

    void updateActiveLabel() {
        if (!m_activeLabel) return;
        const auto& manager = macroassist::MacroManager::get();
        std::string text;
        if (!manager.hasMacro()) {
            text = "Active macro: none";
        } else {
            text = fmt::format(
                "Active: {}  |  {} events",
                sourceFilename(manager.sourceName()), manager.macro().events.size()
            );
        }
        m_activeLabel->setString(text.c_str());
    }

public:
    static MacroAssistPopup* create() {
        auto ret = new MacroAssistPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// The pause menu exposes one entry point to the dedicated macro controls.
class $modify(MacroAssistPauseLayer, PauseLayer) {
    struct Fields {
        CCLabelBMFont* statusLabel = nullptr;
    };

    void customSetup() {
        PauseLayer::customSetup();
        const auto winSize = CCDirector::sharedDirector()->getWinSize();

        auto status = CCLabelBMFont::create("Macro Assist: no macro loaded", "goldFont.fnt");
        if (status) {
            status->setScale(.42f);
            status->setPosition(ccp(winSize.width * .5f, winSize.height * .17f));
            this->addChild(status, 100);
            m_fields->statusLabel = status;
        }

        auto menu = CCMenu::create();
        if (!menu) return;
        menu->setPosition(ccp(winSize.width * .5f, winSize.height * .105f));
        this->addChild(menu, 101);

        auto sprite = ButtonSprite::create("Macro Assist", "goldFont.fnt", "GJ_button_05.png", .8f);
        if (sprite) {
            auto button = CCMenuItemSpriteExtra::create(
                sprite, this, menu_selector(MacroAssistPauseLayer::onOpenMacroPopup)
            );
            if (button) {
                button->setScale(.72f);
                menu->addChild(button);
            }
        }
        this->updateMacroStatus();
    }

    void onOpenMacroPopup(CCObject*) {
        if (auto popup = MacroAssistPopup::create()) popup->show();
    }

    void updateMacroStatus() {
        if (!m_fields->statusLabel) return;
        const auto& manager = macroassist::MacroManager::get();
        std::string text;
        if (!Mod::get()->getSettingValue<bool>("enabled")) {
            text = "Macro Assist: OFF";
        } else if (!manager.hasMacro()) {
            text = "Macro Assist: ON - no macro loaded";
        } else {
            text = fmt::format("Macro Assist: ON - {}", sourceFilename(manager.sourceName()));
        }
        m_fields->statusLabel->setString(text.c_str());
    }
};

// Input interception belongs on GJBaseGameLayer in GD 2.2081: PlayLayer
// inherits handleButton and does not redeclare it. Only the active PlayLayer is
// eligible for matching or full-pattern playback.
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
            manager.onButton(
                down, button, isPlayer1, playLayer->m_timePlayed,
                playLayer->getCurrentPercent(), this
            )) {
            return;
        }

        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto* playLayer = PlayLayer::get();
        if (playLayer &&
            static_cast<GJBaseGameLayer*>(playLayer) == static_cast<GJBaseGameLayer*>(this) &&
            !playLayer->m_isPaused) {
            macroassist::MacroManager::get().tick(
                this, playLayer->m_timePlayed, playLayer->getCurrentPercent()
            );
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
        macroassist::MacroManager::get().unloadMacro(this);
        PlayLayer::onQuit();
    }
};
