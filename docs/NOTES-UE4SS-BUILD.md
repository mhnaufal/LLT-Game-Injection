# Building UE4SS from source, and installing it beside a game

Measured on **M-B, 2026-11-06**. Owner's decision that day: **build from `<UE4SS checkout>` rather than use a prebuilt
release**, because the end goal is our own custom tool and we want the source, the build and the symbols under our
control. That also removes the "record a SHA-256 for the download" step, because there is no download.

Source state: `main` at **`2b8c7686`**, `git describe` → `experimental-latest-948-g2b8c7686`, and the build reports
itself as **UE4SS Version 3.0.1.0.0 (2b8c7686)**. Submodules already initialised and matching the commit:
`deps/first/Unreal` at `2b77aa1` (UEPseudo, `PDBs-591`), `deps/first/patternsleuth` at `1d90b02`.

Licence: MIT. Nothing is vendored into our repo; this is a tool we build beside the game, same rule as Dumper-7
("tool only, never vendored").

---

## Prerequisites, and the two that bite

| Requirement | This machine | Verdict |
|---|---|---|
| Windows, MSVC with C++23 | VS 2022 **Professional** 17.14.37806.7 | OK |
| **MSVC toolset >= 14.43** (compiler >= 19.43) | **14.44.35207** installed, but **not the default** | **Must be pinned — see below** |
| Rust >= 1.73 | `rustc 1.96.0` in `~\.cargo\bin` | OK |
| CMake >= 3.22 | 3.30.0 (pip) | OK |
| Ninja or MSVC generator | both) | OK |

**Bite 1: the default toolset is 14.40, and configure hard-errors.** A plain
`cmake -B build -G "Visual Studio 17 2022"` fails with:

```
CMake Error at cmake/modules/VersionChecks.cmake:44 (message):
  MSVC version 1940 (toolset 14.40) is too low.  Minimum required: 1943 (toolset 14.43)
```

`-DUE4SS_VERSION_CHECK=OFF` exists and is the wrong answer: the check is there because 14.43 is what the code needs.

**Bite 2: `-T version=14.44.35207` does not fix it.** Giving the VS generator the toolset produces the *same* 14.40
detection — CMake reports `cl.exe` from `14.40.33807` and fails identically. Pinning must happen in the **environment**,
through `VCToolsVersion`:

```powershell
$c = 'set VCToolsVersion=14.44.35207&& call "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" >nul && cd /d <UE4SS checkout> && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Game__Shipping__Win64 -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl'
cmd /c $c
```

Verified by `cl` printing `19.44.35229` inside that shell. **Ninja is the right generator here** because the environment
is already pinned; the VS generator re-resolves the toolset itself and ignores the pin.

## Build

Config name is `<Target>__<Config>__<Platform>`. Last Train Home is UE4, so the target is `Game` (not `LessEqual421`,
which is for <= 4.21).

```powershell
$c = 'set VCToolsVersion=14.44.35207&& call "C:\Program Files\...\vcvars64.bat" >nul && cd /d <UE4SS checkout> && cmake --build build'
cmd /c $c
```

- Configure is slow the first time (~4.5 min here) because FetchContent pulls the third-party deps; the build itself is
  ~514 targets.
- Output root is `build\<Config>\bin\`, `build\<Config>\lib\`, per `CMAKE_RUNTIME_OUTPUT_DIRECTORY` in the root
  `CMakeLists.txt`.
- Warnings are expected and are not ours to fix: `C4996` on `FNameEntryId` implicit conversion in
  `cppmods\EventViewerMod\src\StringPool.cpp`.
- `build` is git-ignored (`/build` in `.gitignore`), so building does not dirty the UE4SS repo.

## Build result, measured 2026-11-06

514 targets, zero failures. Binaries in `build\Game__Shipping__Win64\bin\`:

| File | Size | Purpose |
|---|---|---|
| `UE4SS.dll` | 19.8 MB | the injector and Lua host |
| `UE4SS.pdb` | 88.4 MB | symbols, kept because our own tool will want them |
| `dwmapi.dll` | 0.26 MB | the proxy, generated from `C:\Windows\System32\dwmapi.dll` |
| `EventViewerMod.dll` / `KismetDebuggerMod.dll` | 0.58 / 0.69 MB | stock C++ mods |
| `UnrealVTableDumper.exe` | 0.88 MB | UVTD, the vtable dumper we may use instead of Dumper-7 |

## Installing beside the game (RX-6, step 2)

Additive and reversible, which is what rule 2 of `HANDOVER.md` asks for: the game folder gets a proxy DLL and one
folder, and uninstalling is deleting exactly those. The game's own files are never modified.

Target: `D:\SteamLibrary\steamapps\common\LastTrainHome\Train\Binaries\Win64\` — the folder holding
`Train-Win64-Shipping.exe` (99.7 MB). Note the **`Train\Binaries\Win64`** level, not the install root: UE4 games load the
proxy from beside the game executable.

**Installed 2026-11-06.** The folder held 13 files, listed beforehand to `%TEMP%\lth-win64-before.csv`; it had **no**
`dwmapi.dll` and **no** `ue4ss\`, so nothing was overwritten and the uninstall is "delete the two additions".

| From the build | To the game folder | Result |
|---|---|---|
| `dwmapi.dll` | beside `Train-Win64-Shipping.exe` | present, 0.26 MB |
| `UE4SS.dll` | `ue4ss\` | present, 19.8 MB |
| `assets\UE4SS-settings.ini` | `ue4ss\` | present; defaults are `ConsoleEnabled=1`, `GuiConsoleEnabled=1`, `GuiConsoleVisible=1`, `EngineVersionOverride` empty (auto-detect) |
| `assets\Mods\*` (12 folders) | `ue4ss\Mods\` | present |
| `tap-ue4ss\Scripts\main.lua` | `ue4ss\Mods\LLTTap\Scripts\` | present, registered in **both** `mods.txt` (`LLTTap : 1`) and `mods.json` |

## The tap itself

`tap-ue4ss\Scripts\main.lua` — Lua, so it is edited and re-run without a rebuild. It is the source of
record; the copy inside `ue4ss\Mods\LLTTap\` is a deployment of it, and edits go to the repo copy first.

Two capture paths, because the source says they see different things:

- `RegisterHook("/Script/UMG.TextBlock:SetText")` and `RichTextBlock:SetText` — only sees calls that go through
  `ProcessEvent`; native C++ writes bypass it entirely.
- `LoopInGameThreadWithDelay(100, poll)` walking `FindAllOf("TextBlock")` and reading `GetText()` — sees whatever the
  widget holds, whoever wrote it. Slow by UE4SS's own documentation (a full object-array pass per tick), which is why it
  ticks at 10 Hz and not per frame.

Every line is `HH:MM:SS HOOK|POLL <text>` in `ue4ss\Mods\LLTTap\Scripts\tap.log`, plus a `STAT` heartbeat once a minute
carrying `hook_calls`, `poll_ticks` and the line count. **The heartbeat is the part that answers the question:** if
`hook_calls` stays 0 while `POLL` lines arrive, the `ProcessEvent` finding is confirmed on a real game and RX-6's design
follows from it.

## E1 result: it works, and the hook is a dead end — measured 2026-11-06

Owner ran the game, played the intro. `tap.log`, 1541 lines / ~75 s:

| Measurement | Value |
|---|---|
| `POLL` captures | **841** |
| Dialogue text captured | **yes** — `POLL Captain Langer`, then `POLL But we are stuck as the escalating civil war blocks the direct path to the west...`, matching the on-screen subtitle box exactly |
| `hook_calls` after 60 s / 397 poll ticks | **0** |
| Hook fires, ever | **11**, all at 07:43:48, all main-menu/loading strings: `Far From Home`, `Chapter 1`, `Current Journey Slot:`, `0 07:49`, `39 km`, `1h 1m 13s`, `Nov 6, 2026, 7:40:17 AM`, `Sukhinichi`, `Load Mission`, `Legion Tales`, `1.0.0.32413` |
| Were those 11 already polled? | **Yes** — every one appeared as a `POLL` line in the same second |

**Three conclusions, in order of how much they change the design:**

1. **The poll is the Unreal mechanism.** The `ProcessEvent` prediction was exact: 18 seconds of on-screen subtitles went by
   without a single hook call, because the game's C++ writes text through the native function pointer that UE4SS's
   pointer-swap cannot see. The hook is not broken — it fired 11 times the moment Blueprint-authored menu widgets set
   text — it is simply the wrong door for dialogue, and it reports duplicates even when it does open.
2. **`FindAllOf` costs about 50 ms per pass.** 397 ticks in 60 s against a 100 ms delay means the callback itself is
   ~51 ms on an already-loaded world. At 10 Hz that is half a frame budget spent enumerating objects. The fix is not a
   smaller interval but a smaller candidate set: enumerate once, then `NotifyOnNewObject("/Script/UMG.TextBlock")` to
   track new widgets and re-read only the cached ones. Unmeasured — the 50 ms is the measured part.
3. **Speaker and line arrive as two separate widgets.** `POLL Captain Langer` is its own event, separate from the caption
   body, so the tap must pair them before anything downstream sees a bare name as a sentence.

**No engine-version override was needed** — auto-detect worked, and the object graph came up on the first launch.

## v2: cached poll — built 2026-11-06, **not yet measured**

Run 1 paid `FindAllOf` on every tick. v2 enumerates once, then:

- `NotifyOnNewObject("/Script/UMG.TextBlock")` appends widgets built later (dialogue boxes are created on demand), so the
  cache keeps up without a sweep.
- A rescan every 30 s is the safety net, deduped against a `known` set keyed by full name.
- Each rescan compacts the list, dropping widgets that fail `IsValid()` — **a dead pointer read from the game thread is a
  hard crash, not a Lua error**, so validity is checked before every read, not just before every new widget.
- The hook is behind `USE_HOOKS = false`. Kept because it documents the negative result in one line.
- Every capture is labelled with the **owning widget** (`GetOuter()`'s short name), because the speaker plate and the
  caption are separate `TextBlock`s and pairing needs the object graph — there is **no** geometry API in UE4SS's Lua
  (`GetCachedGeometry`/`GetAbsolutePosition` are not exposed), so screen position cannot be used to pair them.
- `STAT` now carries `widgets=<cache size>` and `avg_tick_ms=<measured cost per tick>`. **That number is the whole point
  of the run**: run 1 was ~51 ms per tick, and the claim to test is that the cached read is a small fraction of it.

Syntax-checked before deploying with `luaparser` (`python -c "from luaparser import ast; ast.parse(...)"`), because the
game has no standalone Lua interpreter and a syntax error would only surface as a silent mod load failure. Run 1's log is
kept beside the new one as `tap-run1.log`.

## v2 measured: caching works, and it exposed two defects

Run 2, 2026-11-06 08:05. Two `STAT` lines, a minute apart:

| | run 1 | run 2 (cached) |
|---|---|---|
| `avg_tick_ms` | **~51 ms** | **8.5 ms**, then **8.1 ms** |
| ticks per minute | 397 | 406 → 856 (steady ~450/min) |
| `widgets` (cache size) | — | 844, then 859 |
| `hook_calls` | 0 | **0** |
| lines written | 1541 in 75 s | 825 in the first second, **17 more in the next minute** |

**Caching holds: the per-tick cost fell 6× with the same text arriving.** The loop period is still ~133 ms rather than
100 ms, so the tick rate is capped by UE4SS's in-game-thread timer, not by our work — the 8 ms is real and the ceiling
belongs to the host.

**Defect 1 — the first tick reads the entire preloaded UI.** 825 lines arrived within one second, and they are the
credits roll, the legal notice, every menu label template (`Text Block`, `Item Name`, `Chapter name`) and the full list
of voice actors, because this game builds every menu widget up front and `GetText()` returns a value whether or not the
widget is on screen. **The fix is a visibility filter** (`IsVisible()`), and only then does the log contain captions.

**Defect 2 — `GetOuter()` is a useless pairing key.** All 841 captures in run 2 reported the same owner, `WidgetTree`,
because that is the widget tree every TextBlock belongs to, not the panel it sits in. Pairing a speaker with a line needs
`GetParent()` (the containing panel) plus the widget's own name, which is what v3 labels with.

**Non-ASCII survives.** `Vojtěch Effenberger`, `Jiří`, `Kateřina` all read correctly from the file as UTF-8. The `?` seen
in the console is the console's rendering, not the capture — no encoding work is needed before this feeds a translator.

## v3 measured: the visibility filter is the whole game

Run 3, 2026-11-06 08:11, six `STAT` lines over ten minutes of the intro plus the main menu:

| | run 1 | run 2 | **run 3** |
|---|---|---|---|
| `avg_tick_ms` | ~51 | 8.5 | **3.7** |
| lines in the first minute | 1541 (75 s) | 825 | **14** |
| lines after the first minute | — | 17 | **1 per minute** |
| `vis` | n/a | n/a | **on** — `IsVisible()` exists and works |
| `skipped_invisible` | n/a | n/a | **342 760 in the first minute**, 2 603 341 by minute ten |

- **`IsVisible()` is exposed and is the entire difference.** 2.6 million skips over 3110 ticks against 857 cached
  widgets is arithmetic, not a guess: essentially *every* widget in this game is invisible except a handful, and reading
  them was 96% of the junk and most of the cost. Per-tick cost fell 51 → 8.5 → **3.7 ms** — a 13× improvement over the
  first version — and the log became captions instead of credits.
- **The 3.7 ms is the cached-read cost, not the loop period.** The loop still runs at ~133 ms because UE4SS's
  in-game-thread timer caps it; the tick rate is the host's, and there is no reason to fight it at 10 Hz.
- **Ellipses and Czech diacritics survive intact** (`…` appears 15 times, `Vojtěch` reads correctly), so the capture path
  is clean UTF-8 end to end.

## Pairing: the data answered it, no heuristic needed

Run 3 labelled captures with their parent panel, and the label turned out to be the pairing key:

```
08:11:43 POLL LabelBox/SpeakerNameLabel  Captain Langer
08:11:43 POLL LabelBox/SubtitleLabel     The Great War is over… All we want is to return home…
08:11:51 POLL LabelBox/SubtitleLabel     To the new republic, born in the heart of Europe…
```

**The name plate and the caption are siblings under one `LabelBox`**, so the parent identifies the dialogue box and the
widget name identifies which half it is. v4 exploits exactly that: a short text with no sentence punctuation is recorded
as the speaker for its parent, and the next longer text from that same parent is emitted as
`[Captain Langer] The Great War is over…`. No screen geometry is needed, which is fortunate because UE4SS exposes no
geometry API to Lua.

**One class of junk remains and is filtered by name**: `CanvasPanel_6/TxtText`, `Overlay_6/DebugMenu`,
`VerticalBox/UObjectName`, `FunctionName`, `Path:` — those are **UE4SS's own Live View and object-dumper widgets**, which
are genuinely on screen and genuinely visible. They are not the game's text and must never reach the translator.

## Run 4: pairing fired, and did not attach — two bugs worth keeping

v4 emitted `SPEAKER LabelBox/SpeakerNameLabel Captain Langer` and then the caption with **no** speaker on it. Both defects
were ordering bugs, invisible from the log unless you look at the timestamps:

1. **Same-tick race.** The speaker and its caption arrived in the *same* tick (08:21:24.6267 and .6272), and the caption
   was visited earlier in the widget cache than the name plate, so the line was emitted before the speaker was known. Fixed
   by splitting the tick in two: collect every changed text first, then decide pairs.
2. **Every short text became a speaker.** `39 km`, `Chapter 1`, `Day:` and `Save date:` were all logged as `SPEAKER`,
   because "short and unpunctuated" alone describes a save-row value as well as a name plate. Fixed by requiring the
   *pair*: a panel only teaches a speaker when the same tick shows a short unpunctuated text **and** a longer one in that
   panel. A lone short text is now `TEXT`, and a line that has a remembered speaker is `LINE [name] caption`.

Also fixed: the Live View filter missed `VerticalBox/UObjectName`, `VerticalBox/FunctionName` and `CanvasPanel_6/TxtText`,
because it only matched `Debug` in the panel name. It now matches the widget's own name too.

**Lesson for the provider design:** a poll tick is not an event. Anything that needs two widgets to be read *together* must
be buffered for the whole tick, because cache order is not screen order and carries no meaning.

## Run 5: the pairing key was wrong, and a panel is not always a dialogue box

v5 logged every caption as `TEXT` — no `LINE [speaker]` at all — and then produced 150 nonsense lines the moment the
options screen opened. Two more defects, both mine:

1. **Grouped by the whole label instead of the panel.** The label is `parent/own`, so the speaker was
   `LabelBox/SpeakerNameLabel` and the caption `LabelBox/SubtitleLabel`. Grouping on that string can never put the two
   halves together — pairing was structurally impossible. The group key is now the **parent panel alone** (`LabelBox`),
   and the widget name is used only to label the output line.
2. **A panel can hold a list, not just a dialogue box.** With pairing on any short text in a panel that also had a long
   one, the options screen — one `VerticalBox_0` holding ~150 rows — produced `LINE [Text Language] Audio Language`,
   `[Text Language] Subtitles`, `[Text Language] Shadows Quality`… The rule is now strict: a panel is a dialogue box only
   when **exactly two** of its texts changed in that tick and **exactly one** of the two is short and unpunctuated. That
   is precisely what a name plate plus a caption looks like, and it excludes a save row (both short) and a menu list
   (many long).

Once a panel has been seen as a dialogue box, its speaker is remembered, so a later caption that changes alone still
emits `LINE [Captain Langer] …` even though only one widget moved in that tick.

**Design consequence for the provider:** "find the dialogue panel" is not a property of a widget, it is a property of a
*panel observed over time*. Neither the label nor the parent name tells you what a panel is for — the shape of the change
does. Menu screens are genuinely visible UI, so they cannot be filtered out by visibility at all; they are separated only
by that shape.

## Run 6: it works — dialogue arrives with its speaker

v6, 2026-11-06 08:27, and this is the first run where the output is what the app actually needs:

```
08:28:10 SPEAKER LabelBox/SpeakerNameLabel  Captain Langer
08:28:10 LINE    LabelBox/SubtitleLabel     [Captain Langer] The Great War is over… All we want is to return home…
08:28:18 LINE    LabelBox/SubtitleLabel     [Captain Langer] To the new republic, born in the heart of Europe…
08:28:26 LINE    LabelBox/SubtitleLabel     [Captain Langer] But we are stuck as the escalating civil war blocks…
08:28:57 LINE    LabelBox/SubtitleLabel     [Captain Langer] It might be our Last Train Home?
```

`STAT`: `hook_calls=0 poll_ticks=425 widgets=844 avg_tick_ms=3.6 lines=9 vis=on skipped_invisible=355300`. Seven captions,
one speaker, no junk in the dialogue stream. **RX-6's done-criterion is met with the speaker included, which is more than
it asked for.**

**The last false positive was the credits screen**, and it is instructive: a credit row is also exactly two texts — a short
role (`Test Associates`) plus a long name list — so `[Test Associates] Łukasz Motyl…` and `[Save date: ] Nov 6, 2026` were
being paired as dialogue. Shape alone cannot separate them, because the shape is identical to a name plate plus a caption.

**What separates them is time, and that is now the rule.** A dialogue box produces a *second* caption while the speaker
plate holds still; a credit row and a save row appear once and never send a follow-up. So a panel is promoted to
`DIALOGUE` only when a caption arrives under an unchanged speaker, and only then does it emit `LINE [speaker] …`. The
cost is that the very first caption of a scene logs as `TEXT`, with its `SPEAKER` line immediately before it — which is
honest, because at that instant the tap genuinely does not know yet.

The full classification ladder, cheapest first:

| Signal | Kills |
|---|---|
| `IsVisible()` | everything preloaded but off-screen (96% of the traffic) |
| widget name is not `Debug`/`TxtText`/`UObjectName`/`FunctionName` | UE4SS's own Live View widgets |
| exactly two texts changed in one panel, one short and unpunctuated | wide containers: options lists, inventory grids |
| **a second caption under an unchanged speaker** | **one-shot label/value rows: credits, save summary** |

Menu screens still log as `TEXT`, which is correct — they are genuinely on screen and genuinely not captions. Nothing
here can filter them out without also filtering the first caption of a scene.

## Run 7: the promotion rule behaves; RX-6 is closed

v7, 2026-11-06 09:13. The scene played out exactly as designed, and the negative cases are the interesting part:

```
09:13:33 SPEAKER LabelBox/SpeakerNameLabel  Captain Langer
09:13:33 TEXT    LabelBox/SubtitleLabel     The Great War is over… All we want is to return home…
09:13:41 DIALOGUE LabelBox                 confirmed as a dialogue box, speaker: Captain Langer
09:13:41 LINE    LabelBox/SubtitleLabel     [Captain Langer] To the new republic, born in the heart of Europe…
...
09:14:32 SPEAKER VerticalBox_2/AshTextBlock_1  Save date:            <- candidate only
09:14:32 TEXT    VerticalBox_2/SaveDateTime     Nov 6, 2026, 7:40:17 AM   <- never promoted
```

- **Dialogue is promoted on the second caption and stays `LINE`** for the rest of the scene.
- **The credits screen and the save summary no longer produce a single `LINE`.** They emit `SPEAKER` + `TEXT` and are
  never promoted, which is the whole point of rung 4.
- **One residual label worth knowing:** a short text in a two-text panel is still emitted as `SPEAKER`, so `Save date:` is
  a "speaker" that never speaks. It is a *candidate*, not a claim — `WIRE.md` should ideally call the verdict `candidate`
  rather than `speaker` when this is ported, because the app must never join a candidate to a line on its own.
- `STAT`: `hook_calls=0 poll_ticks=416 widgets=844 avg_tick_ms=3.7 lines=10 vis=on skipped_invisible=347776`.

**`RX-6` is complete and repeatable.** Runs 7 and 8 (09:13 and 09:25) produced the identical shape — `SPEAKER`/`TEXT`
for the first caption, `DIALOGUE` on the second, `LINE` for every caption after it, and `TEXT` for every credits and save
row — so the ladder is not a one-off on a lucky scene.

Reference implementation of the ladder: the Lua mod. Reference implementation of classification: `core/`, which encodes
the same rules and passes 36 checks without a game.

## Hazards worth naming
- **The proxy is loaded by every process that loads `dwmapi.dll`** from that folder. UE4SS scopes itself to the game by
  name, but this is why an injector gets Defender's attention; keep the install confined to this one game folder.
- **`Train-Win64-Shipping.exe` is 99.7 MB with no version resource**, so engine version must be read from
  `Content\Paks`/`Engine` layout or from UE4SS's own log, not from file metadata.
- **No EasyAntiCheat/BattlEye files exist anywhere in this game tree** (checked 2026-11-05), which is the condition
  `HANDOVER.md` rule 1 sets.
