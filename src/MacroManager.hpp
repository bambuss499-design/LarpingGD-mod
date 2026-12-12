#pragma once

#include "Macro.hpp"

#include <Geode/Geode.hpp>
#include <string>
#include <vector>

class GJBaseGameLayer;

namespace macroassist {

// Owns the loaded macro and decides, for every user click, whether the click
// should be blocked and replaced by the macro click.
//
// The mod NEVER plays a macro on its own: macro clicks are only ever played
// in response to a user click that landed within the tolerance window of a
// macro click. Clicks outside the window go through untouched.
class MacroManager {
public:
    static MacroManager& get();

    bool loadMacro(const Macro& macro, const std::string& sourceName);
    void unloadMacro();
    bool hasMacro() const { return m_hasMacro; }
    const Macro& macro() const { return m_macro; }
    const std::string& sourceName() const { return m_sourceName; }

    // Called from the GJBaseGameLayer::handleButton hook for USER input.
    // Returns true if the user's input must be blocked (swallowed).
    bool onButton(bool down, int button, bool isPlayer1, double now);

    // Called every physics tick. Plays scheduled macro clicks whose time has
    // come by routing them back through GJBaseGameLayer::handleButton.
    void tick(GJBaseGameLayer* layer, double now);

    void resetAttempt();

    // Re-entry guard: true while the manager itself is injecting a click, so
    // the handleButton hook forwards injected clicks instead of re-matching
    // them against the macro.
    bool injecting() const { return m_injecting; }
    void setInjecting(bool injecting) { m_injecting = injecting; }

    int matchedCount() const { return m_matched; }
    int blockedCount() const { return m_blocked; }
    int passthroughCount() const { return m_passthrough; }
    double lastDelta() const { return m_lastDelta; } // user time - macro time, seconds
    bool hasLastDelta() const { return m_hasLastDelta; }

private:
    struct ScheduledEvent {
        double time = 0;
        bool down = true;
        int button = 1;
        bool player2 = false;
    };

    struct Slot {
        bool macroHeld = false;       // a macro press we injected is currently held
        bool blockUserRelease = false; // swallow the user's key-up after their matched key-down
    };

    bool enabled() const;
    double tolerance() const;
    void schedule(double time, bool down, int button, bool player2);
    void inject(GJBaseGameLayer* layer, bool down, int button, bool player2);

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
    double m_lastTickTime = 0.0;
    bool m_hasLastTickTime = false;
};

} // namespace macroassist
