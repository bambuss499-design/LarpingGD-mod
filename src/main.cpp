#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/loader/Log.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>

#include "Macro.hpp"
#include "MacroManager.hpp"
#include "ToggleSetting.hpp"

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

struct LibraryEntry {
    std::filesystem::path path;
    macroassist::Macro macro;
};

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

// The CCMenuItemToggler callback runs before the widget flips its visual
// state. Toggle the authoritative setting, flush it, and verify the bytes that
// Geode will read on the next load. Do not synchronize the widget here: its
// own activation flips it after this callback returns.
void persistToggleSetting(const char* key) {
    auto* mod = Mod::get();
    auto [storedValue, saveResult] = macroassist::toggleAndSaveBoolSetting(*mod, key);

    std::string verificationError;
    if (saveResult.isErr()) {
        verificationError = fmt::format("Geode save returned an error: {}", saveResult.unwrapErr());
    }

    // In Geode 5.11.2, Mod::saveData logs file-write errors but may still
    // return Ok. Read back settings.json so a silent disk failure is visible.
    auto fileResult = geode::utils::file::readJson(mod->getSaveDir() / "settings.json");
    if (fileResult.isErr()) {
        verificationError = fmt::format("Could not verify settings.json: {}", fileResult.unwrapErr());
    } else {
        auto settingsJson = std::move(fileResult).unwrap();
        auto valueResult = settingsJson.get(key);
        if (valueResult.isErr()) {
            verificationError = fmt::format("settings.json does not contain '{}': {}", key, valueResult.unwrapErr());
        } else {
            auto savedValue = valueResult.unwrap().asBool();
            if (savedValue.isErr()) {
                verificationError = fmt::format("Setting '{}' in settings.json is not a boolean", key);
            } else if (savedValue.unwrap() != storedValue) {
                verificationError = fmt::format("settings.json still contains the old value for '{}'", key);
            }
        }
    }

    if (!verificationError.empty()) {
        geode::log::error("Could not verify Macro Assist setting '{}': {}", key, verificationError);
        showAlert("Settings could not be verified", verificationError);
    } else {
        geode::log::info("Macro Assist setting '{}' changed to {} and verified in settings.json", key, storedValue ? "ON" : "OFF");
    }

    // Apply the new state immediately, even if the settings directory is not
    // writable. Persistence failure must not leave autonomous input running.
    macroassist::MacroManager::get().refreshSettings(PlayLayer::get());
}

std::vector<LibraryEntry> scanMacroLibrary(size_t& skipped, std::string& error) {
    skipped = 0;
    error.clear();
    const auto folder = macrosFolder();

    auto createResult = geode::utils::file::createDirectoryAll(folder);
    if (createResult.isErr()) {
        error = createResult.unwrapErr();
        return {};
    }

    auto directoryResult = geode::utils::file::readDirectory(folder, false);
    if (directoryResult.isErr()) {
        error = directoryResult.unwrapErr();
        return {};
    }

    std::vector<LibraryEntry> entries;
    for (const auto& path : std::move(directoryResult).unwrap()) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) continue;

        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size == 0 || size > 64u * 1024u * 1024u) {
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
        std::string parseError;
        if (!macroassist::parseMacro(bytes, getExtension(path), macro, parseError)) {
            ++skipped;
            continue;
        }
        entries.push_back(LibraryEntry{path, std::move(macro)});
    }

    std::sort(entries.begin(), entries.end(), [](const LibraryEntry& a, const LibraryEntry& b) {
        return lowercase(a.path.filename().string()) < lowercase(b.path.filename().string());
    });
    return entries;
}

void refreshActiveMacroLabel(CCLabelBMFont* label) {
    if (!label) return;
    const auto& manager = macroassist::MacroManager::get();
    if (!manager.hasMacro()) {
        label->setString("Active macro: none");
        return;
    }

    const auto text = fmt::format(
        "Active: {}  |  {} events",
        sourceFilename(manager.sourceName()), manager.macro().events.size()
    );
    label->setString(text.c_str());
}

std::string shortFilename(const std::filesystem::path& path) {
    std::string name = path.filename().string();
    constexpr size_t maxLength = 38;
    if (name.size() <= maxLength) return name;

    const std::string extension = path.extension().string();
    const size_t keep = maxLength > extension.size() + 3
        ? maxLength - extension.size() - 3
        : maxLength;
    return name.substr(0, keep) + "..." + extension;
}

} // namespace

// One row per GD 2.2 icon mode. These toggles persist to the same Geode
// settings consumed by MacroManager during both timing assist and playback.
class MacroModeExclusionPopup : public Popup {
protected:
    bool init() override {
        if (!Popup::init(390.f, 390.f)) return false;
        m_noElasticity = true;
        this->setTitle("Exclude Gamemodes");

        auto help = CCLabelBMFont::create(
            "ON = macro-only; physical input is ignored.\nOFF = timing assist; nearby clicks replay the saved input.",
            "bigFont.fnt"
        );
        if (help) {
            help->setScale(.32f);
            m_mainLayer->addChildAtPosition(help, Anchor::Center, ccp(0.f, 139.f));
        }

        for (size_t i = 0; i < macroassist::GAME_MODE_OPTIONS.size(); ++i) {
            const auto& option = macroassist::GAME_MODE_OPTIONS[i];
            const float y = 92.f - static_cast<float>(i) * 29.f;

            auto label = CCLabelBMFont::create(option.label, "bigFont.fnt");
            if (label) {
                label->setScale(.46f);
                m_mainLayer->addChildAtPosition(label, Anchor::Center, ccp(-54.f, y));
            }

            auto offSprite = ButtonSprite::create("OFF", "goldFont.fnt", "GJ_button_06.png", .65f);
            auto onSprite = ButtonSprite::create("ON", "goldFont.fnt", "GJ_button_01.png", .65f);
            if (!offSprite || !onSprite) continue;

            auto toggle = CCMenuItemToggler::create(
                offSprite, onSprite, this, menu_selector(MacroModeExclusionPopup::onToggleMode)
            );
            if (!toggle) continue;
            toggle->setTag(static_cast<int>(i));
            toggle->toggle(Mod::get()->getSettingValue<bool>(option.macroOnlySetting));
            toggle->setScale(.62f);
            m_buttonMenu->addChildAtPosition(toggle, Anchor::Center, ccp(143.f, y));
        }

        auto defaults = CCLabelBMFont::create(
            "Ship starts macro-only; OFF modes use timing assist.",
            "chatFont.fnt"
        );
        if (defaults) {
            defaults->setScale(.42f);
            m_mainLayer->addChildAtPosition(defaults, Anchor::Center, ccp(0.f, -153.f));
        }
        return true;
    }

    void onToggleMode(CCObject* sender) {
        auto* toggle = static_cast<CCMenuItemToggler*>(sender);
        const int index = toggle->getTag();
        if (index < 0 || index >= static_cast<int>(macroassist::GAME_MODE_OPTIONS.size())) return;
        const auto& option = macroassist::GAME_MODE_OPTIONS[static_cast<size_t>(index)];
        persistToggleSetting(option.macroOnlySetting);
    }

public:
    static MacroModeExclusionPopup* create() {
        auto ret = new MacroModeExclusionPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// A scrollable, clickable file library replaces the old Previous/Next cycle.
class MacroLibraryPopup : public Popup {
protected:
    std::vector<LibraryEntry> m_entries;
    geode::ScrollLayer* m_scroll = nullptr;
    CCLabelBMFont* m_statusLabel = nullptr;
    CCLabelBMFont* m_parentActiveLabel = nullptr;
    size_t m_skipped = 0;

    bool init() override {
        if (!Popup::init(460.f, 330.f)) return false;
        m_noElasticity = true;
        this->setTitle("Macro Library");

        auto help = CCLabelBMFont::create(
            "Select a file to load it. Only supported, readable macros are listed.",
            "chatFont.fnt"
        );
        if (help) {
            help->setScale(.43f);
            m_mainLayer->addChildAtPosition(help, Anchor::Center, ccp(0.f, 132.f));
        }

        constexpr float scrollWidth = 410.f;
        constexpr float scrollHeight = 210.f;
        m_scroll = geode::ScrollLayer::create(CCSize(scrollWidth, scrollHeight), true, true);
        if (!m_scroll) return false;
        m_scroll->setStealingTouches(false);
        m_mainLayer->addChildAtPosition(m_scroll, Anchor::Center, ccp(0.f, 4.f));

        m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
        if (m_statusLabel) {
            m_statusLabel->setScale(.44f);
            m_mainLayer->addChildAtPosition(m_statusLabel, Anchor::Center, ccp(0.f, -128.f));
        }

        this->rebuildRows();
        return true;
    }

    void rebuildRows() {
        if (!m_scroll || !m_scroll->m_contentLayer) return;
        m_scroll->m_contentLayer->removeAllChildrenWithCleanup(true);

        constexpr float width = 410.f;
        constexpr float rowHeight = 39.f;
        const float contentHeight = std::max(
            210.f,
            12.f + rowHeight * static_cast<float>(m_entries.size())
        );
        m_scroll->setContentLayerSize(CCSize(width, contentHeight));

        if (m_entries.empty()) {
            auto empty = CCLabelBMFont::create(
                "No supported macros found. Put files in the macros folder and rescan.",
                "chatFont.fnt"
            );
            if (empty) {
                empty->setScale(.48f);
                empty->setPosition(ccp(width * .5f, contentHeight * .5f));
                m_scroll->m_contentLayer->addChild(empty);
            }
        } else {
            const auto& manager = macroassist::MacroManager::get();
            for (size_t i = 0; i < m_entries.size(); ++i) {
                const auto& entry = m_entries[i];
                const bool active = manager.hasMacro() &&
                    manager.sourceName() == entry.path.string();
                std::string rowText = shortFilename(entry.path);
                if (active) rowText = "ACTIVE  " + rowText;

                auto sprite = ButtonSprite::create(
                    rowText.c_str(), "goldFont.fnt", active ? "GJ_button_01.png" : "GJ_button_05.png", .72f
                );
                if (!sprite) continue;
                auto menu = CCMenu::create();
                if (!menu) continue;
                menu->setPosition(CCPointZero);

                auto item = CCMenuItemSpriteExtra::create(
                    sprite, this, menu_selector(MacroLibraryPopup::onSelectMacro)
                );
                if (!item) continue;
                item->setTag(static_cast<int>(i));
                item->setScale(.74f);
                item->setPosition(ccp(
                    width * .5f,
                    contentHeight - 7.f - rowHeight * (static_cast<float>(i) + .5f)
                ));
                menu->addChild(item);
                m_scroll->m_contentLayer->addChild(menu);
            }
        }
        m_scroll->scrollToTop();

        if (m_statusLabel) {
            const std::string status = fmt::format(
                "{} supported file(s)  |  {} skipped",
                m_entries.size(), m_skipped
            );
            m_statusLabel->setString(status.c_str());
        }
    }

    void onSelectMacro(CCObject* sender) {
        const int index = sender->getTag();
        if (index < 0 || index >= static_cast<int>(m_entries.size())) return;
        const auto& entry = m_entries[static_cast<size_t>(index)];
        if (!macroassist::MacroManager::get().loadMacro(
                entry.macro, entry.path.string(), PlayLayer::get())) {
            showAlert("Macro load failed", "This macro does not contain any usable click events.");
            return;
        }

        if (m_statusLabel) {
            const auto status = fmt::format("Loaded: {}", entry.path.filename().string());
            m_statusLabel->setString(status.c_str());
        }
        refreshActiveMacroLabel(m_parentActiveLabel);
        this->rebuildRows();
    }

public:
    static MacroLibraryPopup* create(
        std::vector<LibraryEntry> entries,
        size_t skipped,
        CCLabelBMFont* parentActiveLabel
    ) {
        auto ret = new MacroLibraryPopup();
        ret->m_entries = std::move(entries);
        ret->m_skipped = skipped;
        ret->m_parentActiveLabel = parentActiveLabel;
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// Pause-menu popup for switches, folder access, import, and macro selection.
class MacroAssistPopup : public Popup {
protected:
    CCLabelBMFont* m_activeLabel = nullptr;
    CCLabelBMFont* m_libraryLabel = nullptr;
    CCLabelBMFont* m_folderLabel = nullptr;
    CCMenuItemToggler* m_enabledToggle = nullptr;
    CCMenuItemToggler* m_playbackToggle = nullptr;
    CCMenuItemToggler* m_startOffsetToggle = nullptr;
    async::TaskHolder<Result<std::optional<std::filesystem::path>>> m_pickTask;

    bool init() override {
        if (!Popup::init(440.f, 330.f)) return false;
        m_noElasticity = true;
        this->setTitle("Macro Assist");

        this->addToggleRow(
            "Macro Assist",
            Mod::get()->getSettingValue<bool>("enabled"),
            menu_selector(MacroAssistPopup::onToggleEnabled),
            m_enabledToggle,
            116.f
        );
        this->addToggleRow(
            "Arm playback globally",
            Mod::get()->getSettingValue<bool>("pattern-playback"),
            menu_selector(MacroAssistPopup::onTogglePlayback),
            m_playbackToggle,
            86.f
        );
        this->addToggleRow(
            "Experimental start-position offset",
            Mod::get()->getSettingValue<bool>("start-position-offset"),
            menu_selector(MacroAssistPopup::onToggleStartOffset),
            m_startOffsetToggle,
            56.f
        );

        auto help = CCLabelBMFont::create(
            "OFF modes use timing assist; global arm starts the timeline.",
            "chatFont.fnt"
        );
        if (help) {
            help->setScale(.43f);
            m_mainLayer->addChildAtPosition(help, Anchor::Center, ccp(0.f, 25.f));
        }

        m_folderLabel = CCLabelBMFont::create("", "chatFont.fnt");
        if (m_folderLabel) {
            m_folderLabel->setScale(.34f);
            m_mainLayer->addChildAtPosition(m_folderLabel, Anchor::Center, ccp(0.f, -1.f));
        }

        m_libraryLabel = CCLabelBMFont::create("", "chatFont.fnt");
        if (m_libraryLabel) {
            m_libraryLabel->setScale(.42f);
            m_mainLayer->addChildAtPosition(m_libraryLabel, Anchor::Center, ccp(0.f, -20.f));
        }

        m_activeLabel = CCLabelBMFont::create("", "bigFont.fnt");
        if (m_activeLabel) {
            m_activeLabel->setScale(.34f);
            m_mainLayer->addChildAtPosition(m_activeLabel, Anchor::Center, ccp(0.f, -40.f));
        }

        this->addButton(
            "Browse Macros", menu_selector(MacroAssistPopup::onBrowseMacros), ccp(-105.f, -83.f)
        );
        this->addButton(
            "Exclude Gamemodes", menu_selector(MacroAssistPopup::onOpenModeExclusions), ccp(105.f, -83.f)
        );
        this->addButton("Open Folder", menu_selector(MacroAssistPopup::onOpenFolder), ccp(-132.f, -125.f));
        this->addButton("Import File", menu_selector(MacroAssistPopup::onImportMacro), ccp(0.f, -125.f));
        this->addButton("Unload Macro", menu_selector(MacroAssistPopup::onUnloadMacro), ccp(132.f, -125.f));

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
        auto sprite = ButtonSprite::create(label, "goldFont.fnt", "GJ_button_05.png", .68f);
        if (!sprite) return;
        sprite->setScale(.68f);
        auto item = CCMenuItemSpriteExtra::create(sprite, this, callback);
        if (!item) return;
        m_buttonMenu->addChildAtPosition(item, Anchor::Center, position);
    }

    void onToggleEnabled(CCObject*) {
        persistToggleSetting("enabled");
    }

    void onTogglePlayback(CCObject*) {
        persistToggleSetting("pattern-playback");
    }

    void onToggleStartOffset(CCObject*) {
        persistToggleSetting("start-position-offset");
    }

    void onOpenModeExclusions(CCObject*) {
        if (auto popup = MacroModeExclusionPopup::create()) popup->show();
    }

    void onBrowseMacros(CCObject*) {
        size_t skipped = 0;
        std::string error;
        auto entries = scanMacroLibrary(skipped, error);
        if (!error.empty()) {
            showAlert("Macro scan failed", error);
            return;
        }

        if (m_libraryLabel) {
            const auto status = fmt::format(
                "{} supported macro(s) found  |  {} skipped",
                entries.size(), skipped
            );
            m_libraryLabel->setString(status.c_str());
        }

        if (auto popup = MacroLibraryPopup::create(std::move(entries), skipped, m_activeLabel)) {
            popup->show();
        }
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
        const std::string text = fmt::format("Macros folder: {}", path);
        m_folderLabel->setString(text.c_str());
    }

    void updateLibraryLabel() {
        if (!m_libraryLabel) return;
        m_libraryLabel->setString("Browse Macros to see and select files");
    }

    void updateActiveLabel() {
        refreshActiveMacroLabel(m_activeLabel);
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
