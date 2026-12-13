#include "Macro.hpp"

#include <cmath>
#include <cstddef>
#include <iostream>

using namespace macroassist;

// Keep checks active under Release/NDEBUG so CI exercises every expectation.
#define CHECK(condition) do { \
    if (!(condition)) { \
        std::cerr << "CHECK failed: " << #condition << " at " << __FILE__ << ':' << __LINE__ << '\n'; \
        return 1; \
    } \
} while (false)

int main() {
    // Keep the mode list exhaustive and make the intended safe defaults part
    // of the host-side regression suite.
    CHECK(GAME_MODE_OPTIONS.size() == 8);
    CHECK(GAME_MODE_OPTIONS[static_cast<std::size_t>(GameMode::Ship)].macroOnlyByDefault);
    CHECK(!GAME_MODE_OPTIONS[static_cast<std::size_t>(GameMode::Wave)].macroOnlyByDefault);
    CHECK(!GAME_MODE_OPTIONS[static_cast<std::size_t>(GameMode::Cube)].macroOnlyByDefault);
    CHECK(!GAME_MODE_OPTIONS[static_cast<std::size_t>(GameMode::Swing)].macroOnlyByDefault);

    Macro macro;
    macro.fps = 240.0;
    macro.events = {
        MacroEvent{240, true, false, 1},  // player 1 press at 1.00s
        MacroEvent{252, false, false, 1}, // player 1 release at 1.05s
        MacroEvent{480, true, true, 1},   // player 2 press at 2.00s
        MacroEvent{492, false, true, 1},
    };

    MacroMatcher matcher;
    matcher.setMacro(&macro);

    // Start-position alignment uses the actual progress percentage, not a
    // hard-coded assumption about the first percent of a level.
    Macro longMacro;
    longMacro.fps = 1.0;
    longMacro.events = {
        MacroEvent{0, true, false, 1},
        MacroEvent{100, false, false, 1},
    };
    CHECK(std::abs(estimateMacroOffsetForPercent(longMacro, 5.0) - 5.0) < 1e-9);
    CHECK(std::abs(estimateMacroOffsetForPercent(longMacro, 1.0) - 1.0) < 1e-9);
    CHECK(std::abs(estimateMacroOffsetForPercent(longMacro, 150.0) - 100.0) < 1e-9);

    // OFF-mode timing assist accepts an exact one-second-early click at the
    // configured default tolerance, then matches other early/late input too.
    CHECK(matcher.findPress(0.00, 1, false, 1.00) == 0);
    CHECK(matcher.findPress(0.50, 1, false, 0.50) == 0);
    CHECK(matcher.findPress(1.25, 1, false, 0.25) == 0);
    // Events before the detected start position are not eligible matches.
    CHECK(matcher.findPress(1.00, 1, false, 1.00, 1.10) == -1);

    // A click 1.50 seconds late is outside the default one-second window and
    // therefore has no macro match; production code passes the user's click on.
    CHECK(matcher.findPress(2.50, 1, false, 1.00) == -1);

    // Button and player must both agree; a player-2 event cannot replace a
    // player-1 click, and vice versa.
    CHECK(matcher.findPress(2.00, 1, false, 0.10) == -1);
    CHECK(matcher.findPress(2.00, 1, true, 0.10) == 2);
    CHECK(matcher.findPress(2.00, 2, true, 0.10) == -1);

    // Matching is non-consuming until the input layer accepts the substitution.
    int press = matcher.findPress(1.00, 1, false, 0.01);
    CHECK(press == 0);
    CHECK(!matcher.isConsumed(press));
    matcher.consume(press);
    CHECK(matcher.isConsumed(press));
    CHECK(matcher.findPress(1.00, 1, false, 0.01) == -1);

    // The paired release is the next release for that player/button.
    CHECK(matcher.findReleaseAfter(0) == 1);
    CHECK(matcher.findReleaseAfter(2) == 3);

    // Attempt reset makes consumed events available again; a practice rewind
    // only unconsumes events after the rewind point.
    matcher.resetAttempt();
    matcher.consume(0);
    matcher.consume(2);
    matcher.onTimeRewind(1.50);
    CHECK(matcher.isConsumed(0));
    CHECK(!matcher.isConsumed(2));
    matcher.resetAttempt();
    CHECK(!matcher.isConsumed(0));

    std::cout << "MacroMatcher tests passed\n";
    return 0;
}
