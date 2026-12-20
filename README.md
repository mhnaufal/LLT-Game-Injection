# LLT Game Injection

The game-tap companion for **Live Local Translator** — the Windows desktop app that translates the text on your
screen and shows the translation in its own overlay.

Live Local Translator reads subtitles off the screen with OCR by default. This tool is an **optional** second way in
for games: it reads the text the game itself is displaying — Unity and Unreal games so far — and hands each line to
the app. The app then translates the exact string the game holds instead of guessing it from pixels, which is faster
and survives a busy or animated background.

> **Single-player games only.** Never use this on an online game or one with anti-cheat: an injected DLL is what
> anti-cheat systems call cheating, and they can ban the account. The tool attaches to the game process, which is
> exactly why Live Local Translator itself never does this. This companion is separate, free, and started by you.

## Requirements

- Windows 10 (2004 or newer) or Windows 11, 64-bit.
- Live Local Translator installed — it does the translating; this tool only reads the game's text and passes it on.
- A supported game (below).

## Download and run

1. Download the latest release archive from the **Releases** page of this repository and unpack it into a folder you
   own, for example `Documents\LLT-Game-Injection`. There is no installer; the folder is the program.
2. Run `tapdriver.exe --check` in that folder. Every line must say `exists`, and the exit code must be 0. It prints
   the version first, then one line per tap and one for the injector.
3. Start your game, then run `tapdriver.exe <game process name>` (for example `tapdriver.exe Game_x64`). It finds
   the right tap, attaches, and starts sending lines.
4. In Live Local Translator: Settings → turn **Game tap** on, then start Live and pick **Game tap** as the source.
   The app translates each new line and updates its overlay. Stop Live or close `tapdriver.exe` to end the session.

`COMPANION.md` is the full guide: what every file does, how `--check` reads, the version/contract pin, what the
companion does and does not do, and what to include in a bug report.

## Which games work

The tool carries one tap per engine; `tapdriver.exe --check` lists the ones in the archive you downloaded.

| Engine | Tap | Notes |
| --- | --- | --- |
| Unreal Engine 4.27 and 5.4 | `LltUnrealShim.dll` (+ the UE4SS Lua mod in `tap-ue4ss/`) | tested on single-player titles |
| Unity, Mono | `LltTap.Native.dll` | |
| Unity, IL2CPP | `LltTap.Il2Cpp.dll` | |

Other engines are not covered: the tap is a hook on the engine's own text API, so a game whose text never goes
through it (or a game with custom UI drawing) yields nothing. If the transcript stays empty, the note in `docs/`
called `NOTES-ENGINE-STRATEGIES.md` covers what was tried per engine.

## Safety and privacy

- **No network.** The companion makes no network requests of any kind; it talks to Live Local Translator over a local
  named pipe on the same computer. There is no account, no telemetry, no update check.
- **No installer, no service, no background start.** One folder that you run by hand.
- **No game files are modified for the tap itself.** It works on the running process. (The optional UE4SS route for
  Unreal games does place a mod folder inside the game directory — follow `docs/NOTES-UE4SS-BUILD.md`.)
- **Antivirus note.** The binaries are not code-signed yet, so Windows Defender or SmartScreen can flag or quarantine
  `llt-inject.exe` — that is the nature of an injector, not a sign of something else. `COMPANION.md` explains what to
  do (report it as a false positive; a folder exclusion only as a last resort).

## What is in this repository

| Path | What |
| --- | --- |
| `core/` | `tapdriver.exe` — attaches to the game, reads the tap's pipe, classifies lines, publishes them to the app |
| `loader/` | `llt-inject.exe` — the injector that loads a tap DLL into the game process (vendors MinHook) |
| `shim-unreal/` | the Unreal Engine 4.27 / 5.4 tap |
| `tap/` | the Unity tap (C# plugin) and its build script |
| `tap-ue4ss/` | the UE4SS Lua mod for Unreal games |
| `ue5/` | Unreal 5 notes and captured wire logs |
| `docs/` | how it was built: the research log, plan, wire protocol, engine notes, attribution for the third-party pieces |
| `COMPANION.md` | the user guide: install, `--check`, the pipe contract in plain words |
| `ATTRIBUTIONS.md` | third-party licences (MinHook, UE4SS, XUnity and others) |

## Building from source

You do not need to build anything to use the tool: the release archive has the binaries. If you want to change a tap,
each folder has a `build.ps1` that needs Visual Studio 2022 (C++ toolset) on the machine; `docs/HANDOVER.md` lists
the build order and the traps.

Releases are built by GitHub Actions (`.github/workflows/build.yml`), for free on a public repository. Push a tag such
as `v0.1.0` and the workflow builds and tests `core/`, builds `loader/` and `shim-unreal/`, runs `tapdriver.exe --check`
on the staged folder, zips the release files with a SHA-256 file, and publishes them as a GitHub Release.

One file is not built there: `LltTap.Managed.dll`, the managed half of the Unity **Mono** tap. It compiles against the
game's own `UnityEngine` assemblies, which are not in this repository, so build it locally with
`loader\build.ps1 -GameDir "<game folder>"` and add it to the release zip next to `LltTap.Native.dll`. Until it is
there the workflow leaves the release as a **draft**.

## Licence

MIT — see `LICENSE`. Third-party components and their licences are in `ATTRIBUTIONS.md`.
