#include "MacroManager.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/loader/Log.hpp>
#include <Geode/loader/Mod.hpp>

#include <algorithm>
#include <cmath>

namespace macroassist {

namespace {

GameMode gameModeForPlayer(GJBaseGameLayer* layer, bool player2) {
    if (!layer) return GameMode::Cube;
    PlayerObject* player = player2 ? layer->m_player2 : layer->m_player1;
    if (!player) return GameMode::Cube;

    // These flags are Geometry Dash's current icon mode state. m_isBird is
    // UFO, and m_isDart is Wave in the 2.2081 bindings.
    if (player->m_isShip) return GameMode::Ship;
    if (player->m_isBall) return GameMode::Ball;
    if (player->m_isBird) return GameMode::UFO;
    if (player->m_isDart) return GameMode::Wave;
    if (player->m_isRobot) return GameMode::Robot;
    if (player->m_isSpider) return GameMode::Spider;
    if (player->m_isSwing) return GameMode::Swing;
    return GameMode::Cube;
}

} // namespace

MacroManager& MacroManager::get() {
    static MacroManager instance;
    return instance;
}

bool MacroManager::enabled() const {
    return geode::Mod::get()->getSettingValue<bool>("enabled");
}

bool MacroManager::fullPlaybackEnabled() const {
    return geode::Mod::get()->getSettingValue<bool>("pattern-playback");
}

bool MacroManager::startPositionEnabled() const {
    return geode::Mod::get()->getSettingValue<bool>("start-position-offset");
}

bool MacroManager::modeMacroOnly(GJBaseGameLayer* layer, bool player2) const {
    const GameMode mode = gameModeForPlayer(layer, player2);
    const auto option = std::find_if(
        GAME_MODE_OPTIONS.begin(), GAME_MODE_OPTIONS.end(),
        [mode](const GameModeOption& candidate) { return candidate.mode == mode; }
    );
    return option != GAME_MODE_OPTIONS.end() &&
        geode::Mod::get()->getSettingValue<bool>(option->macroOnlySetting);
}

double MacroManager::tolerance() const {
    float value = geode::Mod::get()->getSettingValue<float>("tolerance");
    return std::clamp(static_cast<double>(value), 0.05, 2.0);
}

void MacroManager::ensureTimeline(double now, double levelPercent) {
    if (!m_hasAttemptTimeline) {
        m_attemptStartTime = now;
        m_attemptStartPercent = std::isfinite(levelPercent)
            ? std::clamp(levelPercent, 0.0, 100.0)
            : 0.0;
        m_hasAttemptTimeline = true;
        m_offsetSettingApplied = startPositionEnabled();
        m_macroOffset = m_offsetSettingApplied
            ? estimateMacroOffsetForPercent(m_macro, m_attemptStartPercent)
            : 0.0;
        geode::log::info(
            "Macro timeline initialized at {:.2f}% (offset {:.3f}s)",
            m_attemptStartPercent, m_macroOffset
        );
        return;
    }

    // Allow the optional setting to be changed from the pause popup mid-run.
    // Keep the offset based on the percentage captured at the start/loading
    // point rather than treating the toggle time as a new level start.
    const bool shouldApplyOffset = startPositionEnabled();
    if (shouldApplyOffset != m_offsetSettingApplied) {
        m_offsetSettingApplied = shouldApplyOffset;
        m_macroOffset = shouldApplyOffset
            ? estimateMacroOffsetForPercent(m_macro, m_attemptStartPercent)
            : 0.0;
        geode::log::info("Macro start-position offset is now {:.3f}s", m_macroOffset);
    }
}

double MacroManager::macroTimeAt(double now) const {
    if (!m_hasAttemptTimeline) return 0.0;
    return m_macroOffset + (now - m_attemptStartTime);
}

bool MacroManager::loadMacro(
    const Macro& macro, const std::string& sourceName, GJBaseGameLayer* activeLayer
) {
    if (macro.events.empty()) return false;

    releaseActiveInputs(activeLayer);
    m_macro = macro;
    m_sourceName = sourceName;
    m_hasMacro = true;
    m_matcher.setMacro(&m_macro);
    m_pending.clear();
    for (auto& row : m_slots) {
        for (auto& slot : row) slot = Slot{};
    }
    m_hasAttemptTimeline = false;
    m_offsetSettingApplied = false;
    m_playbackStarted = false;
    m_playbackAttempted = false;
    m_playbackComplete = false;
    m_playbackIndex = 0;
    for (auto& row : m_playbackDesiredHeld) {
        for (bool& held : row) held = false;
    }
    for (auto& row : m_playbackHeld) {
        for (bool& held : row) held = false;
    }
    m_hasLastTickTime = false;
    m_matched = 0;
    m_blocked = 0;
    m_passthrough = 0;
    m_hasLastDelta = false;
    geode::log::info(
        "Loaded macro '{}' ({}): {} events at {} fps",
        sourceName, macro.format, macro.events.size(), macro.fps
    );
    return true;
}

void MacroManager::unloadMacro(GJBaseGameLayer* activeLayer) {
    releaseActiveInputs(activeLayer);
    m_hasMacro = false;
    m_macro = Macro{};
    m_sourceName.clear();
    m_matcher.setMacro(nullptr);
    m_pending.clear();
    for (auto& row : m_slots) {
        for (auto& slot : row) slot = Slot{};
    }
    m_hasAttemptTimeline = false;
    m_offsetSettingApplied = false;
    m_playbackStarted = false;
    m_playbackAttempted = false;
    m_playbackComplete = false;
    m_playbackIndex = 0;
    for (auto& row : m_playbackDesiredHeld) {
        for (bool& held : row) held = false;
    }
    for (auto& row : m_playbackHeld) {
        for (bool& held : row) held = false;
    }
    m_hasLastTickTime = false;
    geode::log::info("Unloaded macro");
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
    if (!layer) return;
    m_injecting = true;
    layer->handleButton(down, button, !player2);
    m_injecting = false;
}

void MacroManager::releaseActiveInputs(GJBaseGameLayer* layer) {
    if (layer) {
        for (int player = 0; player < 2; ++player) {
            for (int button = 1; button <= 3; ++button) {
                if (m_playbackHeld[player][button] || m_slots[player][button].macroHeld) {
                    inject(layer, false, button, player != 0);
                }
            }
        }
    }
    for (auto& row : m_playbackDesiredHeld) {
        for (bool& held : row) held = false;
    }
    for (auto& row : m_playbackHeld) {
        for (bool& held : row) held = false;
    }
    for (auto& row : m_slots) {
        for (auto& slot : row) slot = Slot{};
    }
}

void MacroManager::seekPlayback(GJBaseGameLayer* layer, double macroTime) {
    if (!layer || !m_hasMacro) return;

    // Release only inputs actually injected into the game. The logical state
    // is rebuilt from the macro below, then re-applied only in macro-only modes.
    for (int player = 0; player < 2; ++player) {
        for (int button = 1; button <= 3; ++button) {
            if (m_playbackHeld[player][button]) {
                inject(layer, false, button, player != 0);
                m_playbackHeld[player][button] = false;
            }
            m_playbackDesiredHeld[player][button] = false;
        }
    }

    m_playbackIndex = 0;
    while (m_playbackIndex < m_macro.events.size() &&
           m_macro.timeOf(m_macro.events[m_playbackIndex]) < macroTime - 1e-9) {
        const auto& event = m_macro.events[m_playbackIndex++];
        if (event.button >= 1 && event.button <= 3) {
            m_playbackDesiredHeld[event.player2 ? 1 : 0][event.button] = event.down;
        }
    }

    // Reconstruct a hold that began before the current position only when the
    // current mode is configured as macro-only.
    synchronizePlaybackHolds(layer);
}

void MacroManager::beginPlayback(GJBaseGameLayer* layer, double macroTime) {
    if (!layer || !m_hasMacro) return;

    // Switching from timing substitution to whole-pattern playback should not
    // leave an old substituted hold or scheduled release behind.
    releaseActiveInputs(layer);
    m_pending.clear();
    m_matcher.resetAttempt();
    m_playbackStarted = true;
    m_playbackAttempted = true;
    m_playbackComplete = false;
    seekPlayback(layer, macroTime);
    geode::log::info("Started full-pattern playback at macro time {:.3f}s", macroTime);
}

void MacroManager::synchronizePlaybackHolds(GJBaseGameLayer* layer) {
    if (!layer) return;

    for (int player = 0; player < 2; ++player) {
        const bool macroOnly = modeMacroOnly(layer, player != 0);
        for (int button = 1; button <= 3; ++button) {
            bool& injectedHeld = m_playbackHeld[player][button];
            const bool shouldBeHeld = macroOnly && m_playbackDesiredHeld[player][button];
            if (injectedHeld != shouldBeHeld) {
                inject(layer, shouldBeHeld, button, player != 0);
                injectedHeld = shouldBeHeld;
            }
        }
    }
}

void MacroManager::tickPlayback(GJBaseGameLayer* layer, double macroTime) {
    if (!layer || !m_playbackStarted) return;

    while (m_playbackIndex < m_macro.events.size() &&
           m_macro.timeOf(m_macro.events[m_playbackIndex]) <= macroTime + 1e-9) {
        const size_t eventIndex = m_playbackIndex++;
        const auto& event = m_macro.events[eventIndex];
        if (event.button < 1 || event.button > 3) continue;

        const int player = event.player2 ? 1 : 0;
        m_playbackDesiredHeld[player][event.button] = event.down;
        if (modeMacroOnly(layer, event.player2)) {
            inject(layer, event.down, event.button, event.player2);
            m_playbackHeld[player][event.button] = event.down;
            if (event.down) m_matcher.consume(static_cast<int>(eventIndex));
        }
    }

    // On mode boundaries, only macro-only modes receive the logical hold
    // state. OFF modes are left to timing assist and physical input.
    synchronizePlaybackHolds(layer);

    if (m_playbackIndex >= m_macro.events.size()) {
        // Malformed or truncated files can end on a held press. Never leave a
        // button stuck after the macro stream is exhausted.
        for (int player = 0; player < 2; ++player) {
            for (int button = 1; button <= 3; ++button) {
                if (m_playbackHeld[player][button]) {
                    inject(layer, false, button, player != 0);
                }
                m_playbackHeld[player][button] = false;
                m_playbackDesiredHeld[player][button] = false;
            }
        }
        m_playbackStarted = false;
        m_playbackComplete = true;
        geode::log::info("Full-pattern playback reached the end of the macro");
    }
}

void MacroManager::cancelPlayback(GJBaseGameLayer* layer) {
    if (m_playbackStarted) {
        for (int player = 0; player < 2; ++player) {
            for (int button = 1; button <= 3; ++button) {
                if (m_playbackHeld[player][button]) {
                    inject(layer, false, button, player != 0);
                }
                m_playbackHeld[player][button] = false;
                m_playbackDesiredHeld[player][button] = false;
            }
        }
        m_playbackStarted = false;
        m_playbackComplete = true;
        geode::log::info("Stopped full-pattern playback");
    }
}

bool MacroManager::onButton(
    bool down, int button, bool isPlayer1, double now, double levelPercent,
    GJBaseGameLayer* activeLayer
) {
    // GD 2.2081 accepts button IDs 1 through 3. Unknown buttons always pass
    // through, including in full-pattern mode.
    if (button < 1 || button > 3) return false;

    const bool player2 = !isPlayer1;
    Slot& slot = m_slots[player2 ? 1 : 0][button];

    if (!enabled() || !m_hasMacro) {
        if (!down && slot.blockUserRelease) {
            slot.blockUserRelease = false;
            return true;
        }
        if (down && (slot.blockUserRelease || slot.macroHeld)) return true;
        return false;
    }

    ensureTimeline(now, levelPercent);

    // Input can arrive between a mode transition and the next physics tick.
    // Release macro-held buttons before timing-assisting the first input in an
    // OFF mode, so a synthetic release cannot cancel the player's new hold.
    if (m_playbackStarted) synchronizePlaybackHolds(activeLayer);

    if (modeMacroOnly(activeLayer, player2)) {
        // A macro-only mode owns the controls: clean up any timing-assist hold,
        // start the pattern if this mode is the first selected segment, and
        // swallow every physical event until the player leaves this mode.
        if (slot.macroHeld) inject(activeLayer, false, button, player2);
        slot = Slot{};
        m_pending.erase(
            std::remove_if(m_pending.begin(), m_pending.end(), [button, player2](const ScheduledEvent& event) {
                return event.button == button && event.player2 == player2;
            }),
            m_pending.end()
        );

        if (m_playbackStarted || m_playbackAttempted || !down) return true;
        beginPlayback(activeLayer, macroTimeAt(now));
        return m_playbackStarted;
    }

    // In every non-macro-only mode, keep the primary timing-assist behavior:
    // a nearby physical press is swallowed and replaced with the saved event.
    // This remains active even if a selected mode has already armed full-pattern
    // playback; playback skips non-selected modes and the matcher handles them.

    // The optional global switch may arm the full timeline, but it must not
    // replace OFF-mode timing assist. The matcher below still decides whether
    // this physical press is swallowed and replayed at the saved timing.
    if (fullPlaybackEnabled() && down && !m_playbackAttempted) {
        beginPlayback(activeLayer, macroTimeAt(now));
    }

    if (!down && slot.blockUserRelease) {
        slot.blockUserRelease = false;
        return true;
    }
    if (down && (slot.blockUserRelease || slot.macroHeld)) return true;
    if (!down) return false;

    const double macroNow = macroTimeAt(now);
    const int pressIndex = m_matcher.findPress(
        macroNow, button, player2, tolerance(), m_macroOffset
    );
    if (pressIndex < 0) {
        ++m_passthrough;
        return false;
    }

    m_matcher.consume(pressIndex);
    const MacroEvent& press = m_macro.events[pressIndex];
    const double macroPressTime = m_macro.timeOf(press);
    const double pressGameTime = m_attemptStartTime + (macroPressTime - m_macroOffset);
    const double playbackPressTime = std::max(pressGameTime, now);
    m_lastDelta = macroNow - macroPressTime;
    m_hasLastDelta = true;
    ++m_matched;
    ++m_blocked;

    slot.macroHeld = true;
    slot.blockUserRelease = true;
    schedule(playbackPressTime, true, button, player2);

    const int releaseIndex = m_matcher.findReleaseAfter(pressIndex);
    const double macroReleaseTime = (releaseIndex >= 0)
        ? m_macro.timeOf(m_macro.events[releaseIndex])
        : macroPressTime + 1.0;
    const double recordedHold = std::max(0.0, macroReleaseTime - macroPressTime);
    const double minimumHold = 1.0 / m_macro.fps;
    const double releaseGameTime = m_attemptStartTime + (macroReleaseTime - m_macroOffset);
    const double playbackReleaseTime = std::max(
        releaseGameTime,
        playbackPressTime + std::max(recordedHold, minimumHold)
    );
    schedule(playbackReleaseTime, false, button, player2);
    return true;
}

void MacroManager::tick(GJBaseGameLayer* layer, double now, double levelPercent) {
    if (!m_hasMacro) return;
    ensureTimeline(now, levelPercent);

    if (!enabled()) {
        cancelPlayback(layer);
        for (int player = 0; player < 2; ++player) {
            for (int button = 1; button <= 3; ++button) {
                if (m_slots[player][button].macroHeld) {
                    inject(layer, false, button, player != 0);
                }
                m_slots[player][button] = Slot{};
            }
        }
        m_pending.clear();
        return;
    }

    // Practice checkpoints can rewind m_timePlayed without starting a new
    // attempt. Restore future timing matches and the full-playback held state.
    if (m_hasLastTickTime && now + 0.0001 < m_lastTickTime) {
        const double macroNow = macroTimeAt(now);
        m_matcher.onTimeRewind(macroNow);
        m_pending.erase(
            std::remove_if(m_pending.begin(), m_pending.end(), [now](const ScheduledEvent& event) {
                return event.time > now;
            }),
            m_pending.end()
        );
        for (int player = 0; player < 2; ++player) {
            for (int button = 1; button <= 3; ++button) {
                if (m_slots[player][button].macroHeld) {
                    inject(layer, false, button, player != 0);
                }
                m_slots[player][button] = Slot{};
            }
        }
        if (m_playbackStarted) seekPlayback(layer, macroNow);
    }
    m_lastTickTime = now;
    m_hasLastTickTime = true;

    // Entering a selected mode starts the pattern at the current macro time,
    // without requiring (or accepting) a physical click to arm it.
    if (enabled() && !m_playbackAttempted &&
        (modeMacroOnly(layer, false) || modeMacroOnly(layer, true))) {
        beginPlayback(layer, macroTimeAt(now));
    }

    if (m_playbackStarted) {
        tickPlayback(layer, macroTimeAt(now));
    }

    // If a timing-assist hold crosses into a macro-only mode, release it and
    // discard its scheduled events before the macro takes over that mode.
    for (int player = 0; player < 2; ++player) {
        if (!modeMacroOnly(layer, player != 0)) continue;
        for (int button = 1; button <= 3; ++button) {
            Slot& slot = m_slots[player][button];
            if (slot.macroHeld) {
                inject(layer, false, button, player != 0);
                m_pending.erase(
                    std::remove_if(m_pending.begin(), m_pending.end(), [player, button](const ScheduledEvent& event) {
                        return event.player2 == (player != 0) && event.button == button;
                    }),
                    m_pending.end()
                );
            }
            slot = Slot{};
        }
    }

    size_t due = 0;
    while (due < m_pending.size() && m_pending[due].time <= now) {
        const ScheduledEvent& event = m_pending[due];
        if (event.down && modeMacroOnly(layer, event.player2)) {
            ++due;
            continue;
        }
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

void MacroManager::refreshSettings(GJBaseGameLayer* layer) {
    if (!layer) return;

    if (!enabled()) {
        cancelPlayback(layer);
        releaseActiveInputs(layer);
        m_pending.clear();
        return;
    }

    // If a mode just became macro-only, discard any timing-assist substitution
    // in that mode before synchronizing the macro's current held state.
    for (int player = 0; player < 2; ++player) {
        if (!modeMacroOnly(layer, player != 0)) continue;
        for (int button = 1; button <= 3; ++button) {
            Slot& slot = m_slots[player][button];
            if (slot.macroHeld) inject(layer, false, button, player != 0);
            m_pending.erase(
                std::remove_if(m_pending.begin(), m_pending.end(), [player, button](const ScheduledEvent& event) {
                    return event.player2 == (player != 0) && event.button == button;
                }),
                m_pending.end()
            );
            slot = Slot{};
        }
    }

    // If a mode was turned OFF, release its active macro holds immediately,
    // rather than waiting for the next physics tick after the popup closes.
    if (m_playbackStarted) synchronizePlaybackHolds(layer);
}

void MacroManager::resetAttempt() {
    m_matcher.resetAttempt();
    m_pending.clear();
    for (auto& row : m_slots) {
        for (auto& slot : row) slot = Slot{};
    }
    for (auto& row : m_playbackDesiredHeld) {
        for (bool& held : row) held = false;
    }
    for (auto& row : m_playbackHeld) {
        for (bool& held : row) held = false;
    }
    m_hasAttemptTimeline = false;
    m_offsetSettingApplied = false;
    m_playbackStarted = false;
    m_playbackAttempted = false;
    m_playbackComplete = false;
    m_playbackIndex = 0;
    m_matched = 0;
    m_blocked = 0;
    m_passthrough = 0;
    m_hasLastDelta = false;
    m_hasLastTickTime = false;
}

} // namespace macroassist
