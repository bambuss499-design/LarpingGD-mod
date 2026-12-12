# Macro Assist (Geometry Dash 2.2081)

A Geode mod for Geometry Dash 2.2081 that loads common replay formats and assists with their recorded input pattern across game modes.

## In-game controls

Open the level pause menu and press **Macro Assist** to open its popup.

- **Macro Assist** is the master on/off switch.
- **Timing assist** (Full pattern playback off) keeps the player in control. A press within the configured tolerance of an unconsumed macro press is replaced by the recorded press and hold duration; unmatched inputs pass through unchanged.
- **Full pattern playback** starts on your first press in an included mode, then feeds the macro's press/release stream to the game. Playback runs once per attempt. Excluded mode segments pass your controls through unchanged and only skip events for that mode; playback resumes when the player returns to an included mode.
- **Exclude Gamemodes** opens eight per-mode switches: Cube, Ship, Ball, UFO, Wave, Robot, Spider, and Swing. An enabled switch bypasses both timing assistance and full-pattern input in that mode, leaving the player's controls alone. Ship and Wave are excluded by default so rapid Wave taps stay under your control; turn either switch off if you want the macro to handle that mode.
- Macro button and player channels are preserved, including dual-player events and button IDs supported by the imported format.

## Macros folder

The popup creates a `macros` folder inside this mod's Geode save directory. Use **Open Folder** to find it, copy supported files into it, then press **Browse Macros**. A scrollable library lists every supported file by name; click any row to load it. **Import File** remains available for a one-off file.

## Experimental start-position support

The optional **Experimental start-position offset** toggle reads the actual level percentage when the macro timeline is initialized. Because most supported macro files contain input timestamps but no player-position samples, the mod estimates the offset as that percentage of the macro's event duration. For example, a detected 5% start advances to the macro's estimated 5% timestamp instead of treating it as a 1% start. This is approximate: speed changes, platformer levels, partial replays, and unusual level layouts can make a percentage-to-time estimate inaccurate. It is off by default.

## Import formats

Format detection is based on file contents, with the extension used only as a hint for ambiguous binary files. The picker includes an all-files option. The current parser supports:

- GDR JSON and MessagePack (`.gdr`, `.json`) and GDReplayFormat 2 binary (`.gdr2`)
- Mega Hack Replay JSON and binary (`.mhr`, `.json`)
- TASBot JSON
- Echo JSON and binary (`.echo`, `.json`)
- xdBot (`.xd`) and xBot (`.xbot`) text
- plain-text macro files (`.txt`)
- zBot (`.zbf`), KD-Bot (`.kd`), Rush (`.rsh` / `.rush`)
- ReplayBot, OmegaBot URL frame replay (`.replay`)
- Fembot (`.freplay`), Silicate v1/v2/v3 (`.slc`), and yBot 1/2 (`.ybf` / `.ybot`)
- GDMO (`.macro`) and ReplayEngine 1–4 (`.re`, `.re2`, `.re3`, `.re4`)

There are many incompatible and sometimes undocumented macro formats, so “all files” means the picker will accept any file and the parser will auto-detect the listed formats; unknown layouts are rejected with an explanation rather than guessed. Additional parsers can be added as their layouts are verified.

## Settings

- **Enabled**: master switch. When off, user inputs pass through and active pattern playback is stopped safely.
- **Match tolerance (seconds)**: symmetric early/late timing window in timing-assist mode, 0.05–2.00 seconds; default 1.00 second.
- **Full pattern playback**: optional one-press playback mode; off by default.
- **Exclude [gamemode]**: per-mode bypass switches shown in the pause-menu subtab. Ship and Wave default to excluded; excluded modes pass user input through.
- **Experimental start-position offset**: opt-in percentage-based timeline estimate; off by default.

## Build and CI

This targets Geode 5.11.2 and GD 2.2081. The GitHub Actions workflow builds Windows, macOS, iOS, Android 32-bit and Android 64-bit packages using `geode-sdk/build-geode-mod`, and runs host-side matcher tests on every push and pull request.
