#pragma once

#include "Macro.hpp"

#include <string>
#include <vector>

class GJBaseGameLayer;

namespace macroassist {

// Owns the loaded macro and supports timing assist or full-pattern playback.
// A selected macro-only mode blocks physical input and receives the recorded
// events; OFF modes keep the timing-assist matcher active.
class MacroManager {
public:
    static MacroManager& get();

    bool loadMacro(
        const Macro& macro, const std::string& sourceName,
        GJBaseGameLayer* activeLayer = nullptr
    );
    void unloadMacro(GJBaseGameLayer* activeLayer = nullptr);
    bool hasMacro() const { return m_hasMacro; }
    const Macro& macro() const { return m_macro; }
    const std::string& sourceName() const { return m_sourceName; }

    // Called from GJBaseGameLayer::handleButton for USER input. Returns true
    // when the input must be swallowed (a matched substitution or active
    // full-pattern playback).
    bool onButton(
        bool down, int button, bool isPlayer1, double now, double levelPercent,
        GJBaseGameLayer* activeLayer
    );

    // Called every physics tick. Advances timing substitutions or, when
    // enabled, feeds the complete pattern to the game's ordinary input handler.
    void tick(GJBaseGameLayer* layer, double now, double levelPercent);

    void resetAttempt();

    // Apply settings changes immediately, releasing macro-held buttons when a
    // mode or the master switch is turned off from the pause popup.
    void refreshSettings(GJBaseGameLayer* layer);

    // Re-entry guard: injected input is forwarded by the hook without being
    // interpreted as fresh user input.
    bool injecting() const { return m_injecting; }
    void setInjecting(bool injecting) { m_injecting = injecting; }

    int matchedCount() const { return m_matched; }
    int blockedCount() const { return m_blocked; }
    int passthroughCount() const { return m_passthrough; }
    double lastDelta() const { return m_lastDelta; } // macro-time delta, seconds
    bool hasLastDelta() const { return m_hasLastDelta; }

private:
    struct ScheduledEvent {
        double time = 0; // PlayLayer time, seconds
        bool down = true;
        int button = 1;
        bool player2 = false;
    };

    struct Slot {
        bool macroHeld = false;
        bool blockUserRelease = false;
    };

    bool enabled() const;
    bool fullPlaybackEnabled() const;
    bool startPositionEnabled() const;
    bool modeMacroOnly(GJBaseGameLayer* layer, bool player2) const;
    double tolerance() const;
    void ensureTimeline(double now, double levelPercent);
    double macroTimeAt(double now) const;
    void schedule(double time, bool down, int button, bool player2);
    void inject(GJBaseGameLayer* layer, bool down, int button, bool player2);
    void releaseActiveInputs(GJBaseGameLayer* layer);
    void beginPlayback(GJBaseGameLayer* layer, double macroTime);
    void seekPlayback(GJBaseGameLayer* layer, double macroTime);
    void tickPlayback(GJBaseGameLayer* layer, double macroTime);
    void synchronizePlaybackHolds(GJBaseGameLayer* layer);
    void cancelPlayback(GJBaseGameLayer* layer);

    Macro m_macro;
    MacroMatcher m_matcher;
    bool m_hasMacro = false;
    std::string m_sourceName;
    std::vector<ScheduledEvent> m_pending;
    Slot m_slots[2][8] = {}; // [player2][button]
    bool m_injecting = false;

    int m_matched = 0;
    int m_blocked = 0;
    int m_passthrough = 0;
    double m_lastDelta = 0;
    bool m_hasLastDelta = false;

    // Map the game's current timer to a macro timestamp. With the optional
    // start-position setting, the initial percentage is converted to an
    // estimated macro offset (macro formats do not generally record position).
    double m_attemptStartTime = 0.0;
    double m_attemptStartPercent = 0.0;
    double m_macroOffset = 0.0;
    bool m_hasAttemptTimeline = false;
    bool m_offsetSettingApplied = false;

    // Full-pattern playback is armed by the first player press and runs only
    // once per attempt. Held states are tracked so practice rewinds and toggles
    // can safely release/reconstruct the active macro buttons.
    bool m_playbackStarted = false;
    bool m_playbackAttempted = false;
    bool m_playbackComplete = false;
    size_t m_playbackIndex = 0;
    // Logical macro state advances through OFF/timing-assist modes too;
    // injected state tracks only buttons currently held inside the game.
    bool m_playbackDesiredHeld[2][4] = {};
    bool m_playbackHeld[2][4] = {};

    double m_lastTickTime = 0.0;
    bool m_hasLastTickTime = false;
};

} // namespace macroassist
