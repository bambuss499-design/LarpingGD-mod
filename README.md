# Macro Assist (Geometry Dash 2.2081)

A Geode mod for Geometry Dash 2.2081 that helps the player keep a human-played run close to an imported macro. It does **not** auto-play a macro.

## How matching works

1. Pause a level and choose **Import Macro** in the pause menu.
2. Resume and play the level yourself.
3. When your press is within the configured **Match tolerance** of an unconsumed macro press for the same player and button, Macro Assist swallows your press and substitutes that macro press. If you clicked early, the substituted press waits until the macro's timestamp. If you clicked late but are still inside the window, the press is sent immediately and uses the macro's recorded hold duration.
4. If your click is outside the window, it passes through unchanged. The default window is 1.00 second, so a click 1.50 seconds late is not substituted.

Macro presses are never injected until you make a matching user press. Releases for a substituted press are also taken from the macro so the game does not receive the original user hold.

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

- **Enabled**: master switch. When off, user inputs pass through.
- **Match tolerance (seconds)**: symmetric early/late timing window, 0.05–2.00 seconds; default 1.00 second.

## Build and CI

This targets Geode 5.11.2 and GD 2.2081. The GitHub Actions workflow builds Windows, macOS, iOS, Android 32-bit and Android 64-bit packages using `geode-sdk/build-geode-mod`, and runs host-side matcher tests on every push and pull request.
