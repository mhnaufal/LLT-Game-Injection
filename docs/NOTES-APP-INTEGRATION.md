# App integration: the game tap as an optional source

**RX-17 working note.** 2026-11-20. This is the design the owner asked for, written down before any app code. It lives on
`research/game-backbuffer` because `docs/ARCHITECTURE.md` is not edited on this branch.

**Status 2026-11-21:** the decision is written as **D-45** on branch `docs/d45-game-tap-source` (worktree
`<work folder>`), committed and **not pushed**. It becomes the contract when that branch is merged into `main`.

## 1. What the owner decided (2026-11-20)

1. **The companion is separate and free.** The injector and the tap DLLs are published on GitHub for a manual download.
   They never go inside the MSIX package. Q-10's answer, unchanged.
2. **A switch, off by default.** A setting turns the game tap on. When it is on, Live mode uses the tap instead of OCR.
   When it is off, nothing about the app changes.
3. **The user starts the game first and picks the process.** The tap attaches to a running process. The user chooses
   which one.
4. **The app reads text and nothing else.** It never injects, never enumerates processes and never installs anything.
5. **Fallback on silence.** If the injector sends no text while the setting is on, the app goes back to OCR on the region
   the user already defined, and the status line says why.

## 2. The decision row, as written

Committed as **D-45** on `docs/d45-game-tap-source` (from `main` at `1831966`), ready to merge:

> **D-45 · The game tap is an optional text source, and OCR stays the default (owner, 2026-11-20).**
> The Live window gains a third source, **"Game tap (experimental)"**, next to OCR and the browser tap. It is enabled only
> when the user turns on `tap.enabled` in Settings **and** a companion process is publishing on `\\.\pipe\llt-game-tap`.
> The app connects to that pipe, reads `WIRE.md` §1/§2 lines from `WIRE.md`, and feeds every `line` into
> the same `CaptionEvent` path the browser source uses. The app **must not** inject, hook, open a process handle,
> enumerate processes or install anything: the companion (a separate, user-installed binary outside the MSIX) owns all of
> that, and D-07 therefore stays untouched — nothing in the package injects into another process. With the setting off, or
> with no companion running, the app behaves exactly as it does today: OCR is the extractor.
> **Fallback:** if the pipe disconnects, or no `line` arrives for `tap.silenceSeconds` (default 10) while the source is
> the tap, the app returns to OCR for the current region and says so in the status line. A silent cutscene is not a
> failure, so silence alone does not switch while the pipe stays connected; a missing pipe or a lost connection does.

## 3. Component shape

```
companion (user-installed, GitHub, free)              WinUI app (package unchanged, same capabilities)
  tapdriver.exe   owns \\.\pipe\llt-game-tap          src/GameTap/GameTapPipe.cpp   reads the pipe, one line per frame
  LltTap*.dll     injected into the game              src/GameTap/GameTapSource.cpp turns `line` into a CaptionEvent
  --check         lists what can attach               Settings: tap.enabled (bool, default false)
  prints status   attach / lost / attached            Live: Source = [OCR] [Browser] [Game tap (experimental)]
```

The pipe protocol is already frozen and proven: the browser source reads `\\.\pipe\llt-tap` today
(`src/Browser/CaptionPipe.cpp`), and the game pipe carries one JSON object per line with a `kind` field. The app ignores
every `kind` except `line`, and reads `text` and `speaker` from it.

## 4. Tasks

| id | task | verify |
|---|---|---|
| RX-17a | D-45 merged into `main` and pushed | the row is in `docs/ARCHITECTURE.md` on `main` |
| RX-17b | `tap.enabled` setting (default `false`), the Live source entry with its hint, the app's pipe server and the parser in Core | the switch exists, is off by default, and an existing settings file still loads |
| RX-17c | the companion publishes §2 verdicts on `\\.\pipe\llt-game-lines` | a `line` arrives with its speaker; the kinds the app does not act on are published too and counted |
| RX-17d | fallback: pipe absent or lost → OCR; `tap.silenceSeconds` → status line only | a session where the pipe is killed mid-run continues translating by OCR |
| RX-17e | companion release: `tapdriver.exe --check`, version pin, README, no auto-install, no update check | a clean machine installs it by hand and the app finds the pipe |
| RX-17f | owner session: one tap session and one OCR session on the same scene | the overlay behaves the same; with no companion installed nothing regresses |

RX-17a is the gate. Nothing in `src/` changes before the row is accepted.

**Status 2026-11-20.** RX-17a and **RX-17b** are done on `main` (`feat(ui): RX-17b ...`). **RX-17c** is done here:
`tapdriver.exe` publishes every verdict on `\\.\pipe\llt-game-lines` by default, and `--no-publish` turns it off. The
publisher is the same overlapped sink the taps use, so a verdict the app is not reading is dropped, never waited on.
Verified with a synthetic four-tick capture through `--replay`: **8 verdicts published, 0 dropped**, one of them a
`line` carrying its panel's learned speaker; the same run with `--no-publish` published nothing. What is left is D-45's
own fallback (RX-17d) and the owner's two-session run (RX-17f).

## 5. What the measurements already say

- **The tap is exact and slower to notice.** Median delay to a new line is about 0.5 s (p90 1.6 s), against 30–70 ms for
  OCR; the cost is paid by the game thread (0–31 ms per scan) and no GPU. A fallback timer shorter than 2 s would flip
  to OCR during normal play.
- **Precision on real captures is 42.6 % (Unreal) and 93.8 % (Unity).** The Unreal misses are panels confirmed by
  accident: info panels and credits, which translate into text the user is already looking at, shown in the overlay.
- **The first caption of a box is lost** (recall 90.6 % / 53.6 % against the 95 % gate). The owner accepted this on
  2026-11-20: one line per conversation, rather than the guessing alternatives.
- **The speaker is optional.** The owner's product answer: the line is what gets translated, and names do not survive
  translation. `line` with an empty `speaker` is valid.

## 6. Risks, named

| risk | why it matters | what we do |
|---|---|---|
| antivirus flags the injector | a `CreateRemoteThread` injector looks like malware | sign the companion, publish the source, document it, and let the user download it themselves |
| a game update changes layouts | the tap reads memory | the adapter table refuses an unproven build with its numbers instead of guessing (`RX-14`, `RX-15`) |
| the user expects OCR to stop working | surprise | the setting is explicit, off by default, and the status line names the active source |
| the companion is stale | a pipe that never connects | `--check`, one clear diagnostic line, and the app falls back to OCR |
