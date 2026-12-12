#include "MacroManager.hpp"

#include <Geode/binding/GJBaseGameLayer.hpp>

#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace macroassist {

MacroManager& MacroManager::get() {
    static MacroManager instance;
    return instance;
}

bool MacroManager::enabled() const {
    return Mod::get()->getSettingValue<bool>("enabled");
}

double MacroManager::tolerance() const {
    float value = Mod::get()->getSettingValue<float>("tolerance");
    return std::clamp(static_cast<double>(value), 0.05, 2.0);
}

bool MacroManager::loadMacro(const Macro& macro, const std::string& sourceName) {
    if (macro.events.empty()) return false;
    m_macro = macro;
    m_sourceName = sourceName;
    m_hasMacro = true;
    m_matcher.setMacro(&m_macro);
    m_pending.clear();
    for (auto& row : m_slots) {
        for (auto& slot : row) slot = Slot{};
    }
    m_hasLastTickTime = false;
    m_matched = 0;
    m_blocked = 0;
    m_passthrough = 0;
    m_hasLastDelta = false;
    log::info(
        "Loaded macro '{}' ({}): {} events at {} fps",
        sourceName, macro.format, macro.events.size(), macro.fps
    );
    return true;
}

void MacroManager::unloadMacro() {
    m_hasMacro = false;
    m_macro = Macro{};
    m_sourceName.clear();
    m_matcher.setMacro(nullptr);
    m_pending.clear();
    for (auto& row : m_slots) {
        for (auto& slot : row) slot = Slot{};
    }
    m_hasLastTickTime = false;
    log::info("Unloaded macro");
}

void MacroManager::schedule(double time, bool down, int button, bool player2) {
    ScheduledEvent event;
    event.time = time;
    event.down = down;
    event.button = button;
    event.player2 = player2;
    m_pending.push_back(event);
    std::stable_sort(
        m_pending.begin(), m_pending.end(),
        [](const ScheduledEvent& a, const ScheduledEvent& b) { return a.time < b.time; }
    );
}

void MacroManager::inject(GJBaseGameLayer* layer, bool down, int button, bool player2) {
    m_injecting = true;
    layer->handleButton(down, button, !player2);
    m_injecting = false;
}

bool MacroManager::onButton(bool down, int button, bool isPlayer1, double now) {
    // The GD 2.2081 input IDs accepted by queueButton are 1 through 3. The
    // larger slot array is defensive; unknown buttons are always passed on.
    if (button < 1 || button > 3) return false;

    const bool player2 = !isPlayer1;
    Slot& slot = m_slots[player2 ? 1 : 0][button];

    if (!down && slot.blockUserRelease) {
        slot.blockUserRelease = false;
        return true;
    }
    if (down && (slot.blockUserRelease || slot.macroHeld)) {
        // Swallow repeats while either the user's matched hold or injected
        // macro hold is still active.
        return true;
    }

    // Once a matched press is underway, its scheduled macro release must be
    // allowed to finish even if the user toggles the mod off mid-hold.
    if (!enabled() || !m_hasMacro) return false;
    if (!down) return false;

    const int pressIndex = m_matcher.findPress(now, button, player2, tolerance());
    if (pressIndex < 0) {
        // Too far from every macro click: the user's own click goes through
        // untouched. In particular, a click 1.50 seconds late is not matched
        // at the default 1.00 second tolerance.
        ++m_passthrough;
        return false;
    }

    // The user's click is close to a macro click: block the user's input and
    // play the macro click instead. Early user clicks wait for the macro time;
    // late-but-in-window clicks are played immediately, never retroactively.
    m_matcher.consume(pressIndex);
    const MacroEvent& press = m_macro.events[pressIndex];
    const double macroPressTime = m_macro.timeOf(press);
    const double playbackPressTime = std::max(macroPressTime, now);
    m_lastDelta = now - macroPressTime;
    m_hasLastDelta = true;
    ++m_matched;
    ++m_blocked;

    slot.macroHeld = true;
    slot.blockUserRelease = true;
    schedule(playbackPressTime, true, button, player2);

    const int releaseIndex = m_matcher.findReleaseAfter(pressIndex);
    const double macroReleaseTime = (releaseIndex >= 0)
        ? m_macro.timeOf(m_macro.events[releaseIndex])
        : macroPressTime + 1.0; // fallback if the macro has no release event
    const double recordedHold = std::max(0.0, macroReleaseTime - macroPressTime);
    const double minimumHold = 1.0 / m_macro.fps;
    const double playbackReleaseTime = std::max(
        macroReleaseTime,
        playbackPressTime + std::max(recordedHold, minimumHold)
    );
    schedule(playbackReleaseTime, false, button, player2);
    return true;
}

void MacroManager::tick(GJBaseGameLayer* layer, double now) {
    if (!m_hasMacro) return;

    // Practice checkpoints can rewind level time without creating a new
    // attempt. Make future macro presses available again and discard their
    // stale scheduled injections.
    if (m_hasLastTickTime && now + 0.0001 < m_lastTickTime) {
        m_matcher.onTimeRewind(now);
        m_pending.erase(
            std::remove_if(m_pending.begin(), m_pending.end(), [now](const ScheduledEvent& event) {
                return event.time > now;
            }),
            m_pending.end()
        );
        for (auto& row : m_slots) {
            for (auto& slot : row) slot = Slot{};
        }
    }
    m_lastTickTime = now;
    m_hasLastTickTime = true;

    size_t due = 0;
    while (due < m_pending.size() && m_pending[due].time <= now) {
        const ScheduledEvent& event = m_pending[due];
        inject(layer, event.down, event.button, event.player2);
        if (!event.down && event.button >= 1 && event.button <= 3) {
            m_slots[event.player2 ? 1 : 0][event.button].macroHeld = false;
        }
        ++due;
    }
    if (due > 0) {
        m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<long>(due));
    }
}

void MacroManager::resetAttempt() {
    m_matcher.resetAttempt();
    m_pending.clear();
    for (auto& row : m_slots) {
        for (auto& slot : row) slot = Slot{};
    }
    m_matched = 0;
    m_blocked = 0;
    m_passthrough = 0;
    m_hasLastDelta = false;
    m_hasLastTickTime = false;
}

} // namespace macroassist
