# RX-11 — the Unreal shim, ours, with no UE4SS in the loop

**Owner decision, 2026-11-06:** re-implement. UE4SS stays the research harness (it is what produced every measurement in
`NOTES-UE4SS-BUILD.md`) and is never linked, bundled or shipped.

Distribution shape, decided the same day (`Q-10`): this is a **separate DLL loaded by our own injector, outside the WinUI
package**. The Store app never contains any of it.

## What is reused, and what is new

| Piece | State | Source |
|---|---|---|
| Injector (`llt-inject.exe`) | **reuse as is** | `loader/llt-inject.cpp`, RX-5 |
| MinHook (BSD-2) | **reuse as is**, already vendored with its `LICENSE.txt` | `loader/third_party/minhook` |
| PE parsing, AOB scanning | **new** | this folder |
| `GUObjectArray` traversal and per-version layouts | **new** — four layouts exist in UE4 (`NOTES-ENGINE-STRATEGIES.md` §3) | this folder |
| `FText` → UTF-8 | **new** | this folder |
| Widget visibility, panel identity | **new** | this folder |
| Wire emission, classification | **already done** | `WIRE.md`, `core/` (`RX-9`, `RX-10`) |

The shim is deliberately dumb (`WIRE.md` §1): it reads visible text and emits tuples. Every judgement call lives in
`core/`, which already has 36 passing checks.

## Milestones, each with a gate that does not need a new idea

| # | Milestone | Gate |
|---|---|---|
| **M0** | **Attach and get main-thread execution.** Our DLL loads, dumps the image layout, and hooks `PeekMessageW` so we have a reliable game-thread tick | **[x] PASSED 2026-11-06 09:30, pid 2160:** `size 0x66B5000 (expect 0x66B5000) sections 9`, `SIZE MATCHES the independent tool`, `first tick on thread 29692`, then `84000 ticks, thread 29692` — one thread id throughout |
| **M1** | **Find `GUObjectArray` by our own signature.** Pattern scan over `.text` (RVA `0x1000`, `0x41CEC00` bytes, from M0's dump) with `llt-sigscan.exe`, offline | **[x] PASSED at runtime pid 19160:** `5 site(s) matched (expected 5)`, expected slot present. **The values falsify the premise:** all five slots hold the same code pointer (`0x198EE90`, a dispatch thunk), so UE4SS's number is not the array. M2 decides by structure instead |
| **M2** | **Locate the array by structure, not signature.** Pass 0 validates the documented RVA, pass 1 the pointer in all ~19 700 accessor slots, pass 2 sweeps `.data` by value. Runs on the game-thread tick, never on our own thread | **[x] PASSED 2026-11-06, pid 33816:** `pass 0 validated the documented RVA 0x5F9C9B0: held`, `1 candidate(s) satisfied every invariant`, `max=2162688 num=4011 maxChunks=33 numChunks=1 item0=FULL vtableInImage=yes score=6/6`, `finished in 110 ms of game-thread time` |
| **M3** | **Walk every object.** Chunk arithmetic over the validated array, vtable-inside-image check, and the self-referential-`UClass` trick to identify the class without resolving a name. No engine function is called; the walk runs twice per session so its counts can be shown to be live | **[x] PASSED 2026-11-06, pid 40512.** Early in the session: `4011 item(s)`, all with image vtables, `UClass instances 3881`, 3 distinct class pointers. Later in the same session: `26456 item(s)`, `26345` valid + 111 null, `UClass instances 3882 ... MATCH` against the independent tool, 3955 distinct class pointers. **The one-off was liveness, now proved rather than assumed** |
| **M4** | **Resolve `FName` to text.** Call `FName::ToString` (the first engine call in the shim) on the game thread, guarded by SEH, and print names of live objects | **[x] PASSED 2026-11-06, pid 40368:** `self-referential class object is named "Class" -- predicted "Class": MATCH`, then `[0] /Script/CoreUObject (class Package)`, `[1] Object (class Class)`, `[3] BlueprintFunctionLibrary (class Class)`. The engine call works and the name pool address is right |
| **M5** | **Identify widgets by class.** `TextBlock`/`RichTextBlock` filter via the class chain: both classes found by name in `/Script/UMG` once, then a pointer comparison up `SuperStruct` per object, cached per class | **[x] PASSED 2026-11-06, pid 16608:** `M5 class gate PASSED: TextBlock class 0x191066F3C40, RichTextBlock class 0x1910898CE80` after scanning 3881 UClasses in 15 ms. Live scans: **847 text widgets (846 TextBlock + 1 RichTextBlock)** at the menu against the Lua tap's `widgets=844`, `1255` with the credits screen also resident, `18` during loading. Names include `WidgetTree/SubtitleLabel`, `WidgetTree/SpeakerNameLabel`, `WidgetTree/AshTextSubTitle`. **Cost 0–15 ms per scan over 50 714 objects**, against the tap's 3.7 ms average tick over a cached list of 844 |
| **M6** | **Read `FText`.** The `Text` offset is read from the class's own `FProperty` chain, never copied from a wiki; then the `FText`'s string is found by probing for an `FString` shape and **proving it by content** | **[x] PASSED 2026-11-06, pid 40728 + 11:26 run.** `TextBlock property "Text" at offset 0x128`, and inside the pointee exactly one `FString` shape validated — `+ 0x28: "Retro Debug"` for the widget named `DebugMenu`, then `/BUTTON/`, `/SLIDER/`, `1`. **String at `FTextData + 0x28`, measured, not copied.** Live: `WidgetTree/SubtitleLabel = "One morning, when Gregor Samsa woke from troubled dreams, he found himself transformed in his bed into a horrible vermin."` against the tap's `TEXT LabelBox/SubtitleLabel` line — identical. `SpeakerNameLabel = "Karel VaÅ™buchta"` where the tap lost the character (`Karel Va?buchta`), so the UTF-8 path is correct too |
| **M7** | **Panel identity and visibility.** `UWidget::Slot` is the reverse link to the panel that owns the widget (`UPanelSlot::Parent`), and `UWidget::Visibility` is a one-byte enum; both are read from the property chain | **[x] PASSED 2026-11-11, pid 154768.** `LabelBox/SubtitleLabel` and `LabelBox/SpeakerNameLabel`, the tap's own ids, from the chain `AnimatedContentSlot <- CanvasPanel_0 <- SizeBox_0 <- Overlay_0 <- LabelBox <- SubtitleLabel`. Two different real panels were disambiguated by the chain: `Overlay_0/SubtitleLabel` is a second widget with the same name, and `VerticalBox_0/AshTextSubTitle` is `Collapsed`. **Own-enum visibility was not the tap's quantity** (8 hidden of 862, against the tap skipping ~836 per tick): a child of a collapsed panel still reports `Visible`, so the filter is now ancestry-based |
| **M8** | **Emit `WIRE.md` §1** to `%USERPROFILE%\Documents\llt-unreal-shim.jsonl`, one JSON object per line, UTF-8, no BOM, facts only; then replay it through `core/` | **built, contract verified offline:** a hand-written capture in the shim's exact format replayed through the classifier produces `SPEAKER LabelBox/SpeakerNameLabel Captain Langer`, `DIALOGUE LabelBox`, then `LINE LabelBox/SubtitleLabel [Captain Langer] …` — the tap's verdicts. Awaiting a real capture |
| **M9** | **Same game, both tools:** capture a session with the shim, replay it, and compare the `LINE`s against the tap's log for the same dialogue | **`[ ]` OPEN.** The two must carry the same caption text in the same order |
| **M10** | **UE 5 layouts (RX-15).** Re-derive `GUObjectArray`, `FName`, `FText` and the widget offsets from a UE5 build's own reflection, keep the two RVAs in a version table, and refuse an unknown version with its numbers | **`[x]` 2026-12-08 on Still Wakes the Deep (UE 5.4 Shipping).** `BuildLayout.h` holds both builds, the structure check chooses between them, and the owner's opening scene gave `32 LINE verdict(s)` |

**M0 and M1 are passed. Everything after them needs a game run, and none of it needs UE4SS running.**

To re-test after a rebuild, close the game first: `LoadLibrary` on an already-loaded module returns the existing handle
without running `DllMain`, so a second inject into the same session produces nothing. `inject.ps1` detects that case and
says so rather than reporting a false success.

## Rules this shim inherits

- Read-only. It never writes game memory, never patches game code beyond its own hook in `user32`, and never touches
  anti-cheat (`HANDOVER.md` rule 1).
- Single-player, offline, owned titles only. Last Train Home has no EasyAntiCheat or BattlEye anywhere in its tree.
- No offsets guessed. A layout that is not known for the running version is a **refusal with a diagnostic**, never a
  best guess — the IL2CPP lesson from RX-4.
- Diagnostics never share the capture channel.

## Where this branch stops

M0–M8 are done and the read path is proven end to end **without UE4SS**: attach → object array → class filter → widget →
`FText` → wire file → classifier verdicts. The one thing not yet demonstrated on real data is a `LINE` verdict from a live
capture. The first attempt produced `5 raw event(s) in 1 tick(s)` and `0 LINE verdict(s)` because the scan loop retired
after 60 scans — a probe setting — and the dialogue had not started yet. That cap is gone and the watch list is 256 deep,
so the next capture should carry many ticks. **Verify with a capture through the whole intro dialogue before trusting it.**

Deliberately **not** done here — and each one now has an owner decision and a phase-2 task (2026-11-15):

| Not built here | Now | Note |
|---|---|---|
| No pipe, file only | **RX-13, done 2026-11-20** | the shim now writes to `\\.\pipe\llt-game-tap` while a receiver is listening and to its capture file when one is not (`WIRE.md` §7). A live attach is the run still owed |
| No process management | **RX-13, done 2026-11-20** | `core/tapdriver.exe` finds, waits, attaches and re-attaches, and says "already loaded" instead of a false success. The decisions are tested; the pair has not yet run on a game |
| Only `subtitle`/`speaker`-named widgets | **RX-12** | the product is the **conversation transcript**, not every string on screen; widening the watch list is a wire-volume decision now measured against a labelled capture |
| Offsets verified for UE 4.27 Shipping only | **RX-15 / M10** | blocked on the owner installing **Still Wake The Deep** (UE5). A UE5 build is refused, not misread, until then |

Still true: nothing in this folder governs what the app ships. The merge path is an optional third text source behind the
Source switch, OCR stays the default, and the first thing that crosses is a `docs/ARCHITECTURE.md` D-xx row (RX-17).

`ATTRIBUTIONS.md` holds nothing for this work: MinHook is BSD-2 and vendored under `loader/third_party`, and no code was
taken from UE4SS — its reflection dump was used as *documentation of this build's layout*, which is what
`ObjectLayout.h` cites.

## Next branch: `research/capex`

Priority there is the OCR path, not this one. What carries over verbatim: `WIRE.md` (the contract), `core/`
(the classifier and its 36 checks), `core/build/wirereplay.exe` (replay without a game), and this shim as the reference
Unreal tap.

