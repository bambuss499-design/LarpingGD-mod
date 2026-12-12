#pragma once

// Macro file parsing + click matching.
//
// This header intentionally has NO Geode dependencies (only the standard
// library and matjson, which Geode bundles) so the parsers and the matcher
// can be unit-tested on the host without the game. See tests/.

#include <cstdint>
#include <string>
#include <vector>

namespace macroassist {

// One input event from a macro file.
struct MacroEvent {
    int frame = 0;     // frame number in the macro's own framerate
    bool down = true;  // true = press, false = release
    bool player2 = false;
    int button = 1;    // GD button id (1 = jump, 2 = left, 3 = right)
    bool hasExplicitTime = false;
    double explicitTime = 0.0; // used by formats with variable FPS segments
};

// A parsed macro, normalized from whatever format it was imported as.
struct Macro {
    std::string format; // human-readable source format, e.g. "GDR JSON"
    double fps = 240.0; // frames per second the frame numbers are counted in
    std::vector<MacroEvent> events; // sorted by frame
    int levelId = 0;    // 0 = unknown
    std::string levelName;

    // Frame number -> seconds since attempt start.
    double timeOf(const MacroEvent& event) const {
        return event.hasExplicitTime ? event.explicitTime : static_cast<double>(event.frame) / fps;
    }
};

// Parse macro file bytes into a Macro. The format is detected from the file
// contents (with the file extension as a hint for ambiguous binary formats),
// not from the extension alone, so a macro saved with the wrong extension
// still loads. Returns false and sets `error` if no parser accepts the data.
bool parseMacro(
    const std::vector<uint8_t>& bytes,
    const std::string& extensionHint,
    Macro& out,
    std::string& error
);

// Matches user clicks against macro presses.
//
// The mod never plays a macro on its own. This class only answers one
// question: "the user just clicked at time T - is there an unconsumed macro
// press within `tolerance` seconds of T?" If yes, the caller blocks the
// user's click and plays the macro click instead. If no, the user's own
// click goes through untouched.
class MacroMatcher {
public:
    void setMacro(const Macro* macro);
    void resetAttempt();

    // After a time rewind (e.g. a practice-mode checkpoint respawn), make
    // macro presses that lie after `now` available again.
    void onTimeRewind(double now);

    // Find the unconsumed macro press closest to `userTime` for the given
    // button/player within `tolerance` seconds. Returns the event index, or
    // -1 if there is no match. Does not consume the event.
    int findPress(double userTime, int button, bool player2, double tolerance) const;

    // Find the release event that pairs with the press at `pressIndex`
    // (same button/player, first release after the press). -1 if none.
    int findReleaseAfter(int pressIndex) const;

    void consume(int eventIndex);
    bool isConsumed(int eventIndex) const;

private:
    const Macro* m_macro = nullptr;
    std::vector<char> m_consumed;
};

} // namespace macroassist
