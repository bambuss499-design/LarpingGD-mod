#pragma once

// Macro file parsing + click matching.
//
// This header intentionally has NO Geode dependencies (only the standard
// library and matjson, which Geode bundles) so the parsers and the matcher
// can be unit-tested on the host without the game. See tests/.

#include <array>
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

// Geometry Dash's eight playable icon modes. The setting metadata is shared by
// the popup and playback code so every mode has one stable persisted toggle.
enum class GameMode : uint8_t {
    Cube,
    Ship,
    Ball,
    UFO,
    Wave,
    Robot,
    Spider,
    Swing,
};

struct GameModeOption {
    GameMode mode;
    const char* label;
    const char* macroOnlySetting;
    bool macroOnlyByDefault;
};

inline constexpr std::array<GameModeOption, 8> GAME_MODE_OPTIONS{{
    {GameMode::Cube,   "Cube",   "exclude-mode-cube",   false},
    {GameMode::Ship,   "Ship",   "exclude-mode-ship",   true},
    {GameMode::Ball,   "Ball",   "exclude-mode-ball",   false},
    {GameMode::UFO,    "UFO",    "exclude-mode-ufo",    false},
    {GameMode::Wave,   "Wave",   "exclude-mode-wave",   false},
    {GameMode::Robot,  "Robot",  "exclude-mode-robot",  false},
    {GameMode::Spider, "Spider", "exclude-mode-spider", false},
    {GameMode::Swing,  "Swing",  "exclude-mode-swing",  false},
}};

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

// Experimental estimate used when a macro recorded from 0% is started from a
// Geometry Dash start position. Macro files generally do not store player
// position, so this maps the reported progress percentage linearly onto the
// macro's event duration. The feature is opt-in because speed changes and
// non-linear level layouts can make that estimate imperfect.
double estimateMacroOffsetForPercent(const Macro& macro, double percent);

// Matches user clicks against macro presses.
//
// The timing-assist mode asks whether an unconsumed macro press is close to a
// user press. Full-pattern playback uses the same normalized event timeline,
// but does not require a separate user press for every macro event.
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
    int findPress(
        double userTime, int button, bool player2, double tolerance,
        double earliestMacroTime = 0.0
    ) const;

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
