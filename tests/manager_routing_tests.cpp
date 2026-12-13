#include "MacroManager.hpp"
#include "ToggleSetting.hpp"

#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/loader/Mod.hpp>

#include <cstddef>
#include <iostream>

using namespace macroassist;

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::cerr << "CHECK failed: " << #condition << " at " << __FILE__ << ':' << __LINE__ << '\n'; \
        return 1; \
    } \
} while (false)

namespace {

void configure(bool globalPlayback, bool shipMacroOnly) {
    auto* mod = geode::Mod::get();
    mod->clearTestSettings();
    mod->setSettingValue("enabled", true);
    mod->setSettingValue("pattern-playback", globalPlayback);
    mod->setSettingValue("start-position-offset", false);
    mod->setSettingValue("tolerance", 1.0f);
    for (const auto& option : GAME_MODE_OPTIONS) {
        mod->setSettingValue(option.macroOnlySetting, false);
    }
    mod->setSettingValue("exclude-mode-ship", shipMacroOnly);
}

Macro sampleMacro() {
    Macro macro;
    macro.fps = 240.0;
    macro.events = {
        MacroEvent{240, true, false, 1},  // press at 1.00s
        MacroEvent{264, false, false, 1}, // release at 1.10s
        MacroEvent{480, true, false, 1},  // next press at 2.00s
        MacroEvent{504, false, false, 1}, // release at 2.10s
    };
    return macro;
}

} // namespace

int main() {
    auto& manager = MacroManager::get();
    PlayerObject player1;
    GJBaseGameLayer layer;
    layer.m_player1 = &player1;

    // OFF/Cube is the primary timing-assist path: a click exactly one second
    // early is swallowed; the saved press and release are injected at 1.00s.
    configure(false, false);
    CHECK(manager.loadMacro(sampleMacro(), "one-second-early", &layer));
    CHECK(manager.onButton(true, 1, true, 0.0, 0.0, &layer));
    CHECK(manager.matchedCount() == 1);
    CHECK(manager.blockedCount() == 1);
    CHECK(layer.inputs.empty()); // the user's physical press was suppressed
    CHECK(manager.onButton(false, 1, true, 0.01, 0.0, &layer));
    manager.tick(&layer, 0.999, 0.0);
    CHECK(layer.inputs.empty());
    manager.tick(&layer, 1.001, 0.0);
    CHECK(layer.inputs.size() == 1);
    CHECK(layer.inputs[0].down && layer.inputs[0].button == 1 && layer.inputs[0].player1);
    manager.tick(&layer, 1.101, 0.0);
    CHECK(layer.inputs.size() == 2);
    CHECK(!layer.inputs[1].down && layer.inputs[1].button == 1 && layer.inputs[1].player1);

    // Ship's macro-only setting auto-starts playback even with the global arm
    // switch OFF. Turning Ship OFF must release a held input immediately, then
    // the next click uses timing assist despite playback having been started.
    configure(false, true);
    CHECK(!geode::Mod::get()->getSettingValue<bool>("pattern-playback"));
    player1.m_isShip = true;
    layer.inputs.clear();
    CHECK(manager.loadMacro(sampleMacro(), "assist-after-macro-only", &layer));
    manager.tick(&layer, 0.0, 0.0);
    manager.tick(&layer, 1.001, 0.0); // macro-only playback pressed at 1.00s
    CHECK(layer.inputs.size() == 1 && layer.inputs[0].down);
    auto [shipMacroOnly, saveResult] =
        toggleAndSaveBoolSetting(*geode::Mod::get(), "exclude-mode-ship");
    CHECK(!shipMacroOnly);
    CHECK(!saveResult.isErr());
    manager.refreshSettings(&layer);
    CHECK(layer.inputs.size() == 2 && !layer.inputs[1].down);
    CHECK(manager.onButton(true, 1, true, 1.05, 0.0, &layer));
    CHECK(manager.matchedCount() == 1);
    CHECK(manager.blockedCount() == 1);
    CHECK(layer.inputs.size() == 2);

    // The global arm switch starts the pattern timeline, but OFF-mode timing
    // substitution still suppresses and replays a matching click.
    configure(true, false);
    player1.m_isShip = false;
    CHECK(manager.loadMacro(sampleMacro(), "assist-with-global-arm", &layer));
    layer.inputs.clear();
    CHECK(manager.onButton(true, 1, true, 0.0, 0.0, &layer));
    CHECK(manager.matchedCount() == 1);
    CHECK(manager.blockedCount() == 1);
    CHECK(layer.inputs.empty());

    std::cout << "MacroManager input-routing tests passed\n";
    return 0;
}
