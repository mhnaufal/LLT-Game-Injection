# Our own text tap: what XUnity does, and the tasks to build the capture half

> Historical plan, written during the research phase; kept as the record of the decisions and the task list.

Branch-only research (D-07 bans injection in the app). Goal: **get the transcript text out of a running single-player
game**. No translation — we already have it. Sources: `<XUnity checkout>` (v5.6.3.1, MIT, commit 08324a5),
`<work folder>` (REA, MIT, reverse-engineering MCP).

## 1. How XUnity captures text (read from source, `src\`)

```
BepInEx (doorstop winhttp.dll proxy, loaded at process start)
  -> AutoTranslatorPlugin.Awake / Load            Plugin.BepInEx[-IL2CPP]\AutoTranslatorPlugin.cs
  -> PluginLoader.LoadWithConfig -> Bootstrapper  Plugin.Core\PluginLoader.cs  (a GameObject + MonoBehaviour)
  -> AutoTranslationPlugin.Initialize            Plugin.Core\AutoTranslationPlugin.cs ~107
  -> HooksSetup.InstallTextHooks                 Plugin.Core\Hooks\HooksSetup.cs
  -> HookingHelper.PatchAll(XxxHooks.All)        XUnity.Common\Utilities\HookingHelper.cs
       Harmony 1/2 by reflection; fallback MonoMod / XUnity.RuntimeHooker detours;
       IL2CPP: native detour on the il2cpp method pointer (TargetMethodPointer + ML_Detour)
  -> every hook is a setter / OnEnable POSTFIX that calls
     AutoTranslationPlugin.Hook_TextChanged(component, onEnable)   AutoTranslationPlugin.cs:765
```

**Hook targets** (`Plugin.Core\Hooks\`), each resolved **by name and signature at runtime**; a missing type or overload
makes `Prepare` return false and the hook is skipped, which is why there are numbered variants:

| framework | targets |
| --- | --- |
| UGUI | `UnityEngine.UI.Text.set_text`, `OnEnable` |
| TextMeshPro | `TMP_Text.set_text`, `SetText(StringBuilder / string,bool / string,float,float,float)`, `SetCharArray(char[] / char[],int,int / int[],int,int)`, `TextMeshProUGUI`/`TextMeshPro` `set_text` + `OnEnable`, `maxVisibleCharacters` |
| NGUI | `UILabel.set_text`, `OnEnable` |
| TextMesh | `set_text`, plus `GameObject.SetActive`/`active` (no `OnEnable` on TextMesh) |
| IMGUI (Mono only) | `GUI.DoLabel/DoButton/DoToggle/DoWindow/Box/…` via the `GUIContent` argument |
| others | UIElements `TextElement.text`, FairyGUI, Utage |

**The tap point is one line.** `Hook_TextChanged` (`:765`) has, commented out, `XuaLogger.AutoTranslator.Warn( ui.GetText( info ) );`
— the raw text of whichever component just changed, before any translation logic. Everything after it (rich-text parsers,
scoping, cache, web jobs, `SetText` back) is the translation half we do not need. No polling: capture is entirely
event-driven by the setter hooks; `ManualHook()` is the only tree walk.

**Confirmed by RX-1 (2026-11-02, `README.md`):** the inventory is **28 text hook classes over 7 frameworks** plus 9
managed-only ones, and only **7** are needed for a Unity RPG (2 UGUI + 5 TMP). Keep-list is 6 files plus
`Il2CppUtilities` for the IL2CPP branch. `GetPath` (the RX-3 key) is `ComponentExtensions.cs:618`, and XUnity already
uses that path for per-game classification at `:339` (`GameLogTextPaths`) — same idea, made a config instead of a hook.

**What we learned in Rogue Trader (README):** setter hooks see *every* string — UI, item names, developer placeholders —
and the dialogue history re-sets each line in an extra wrapper. Capture is the easy half; **classifying** the text is the
work.

## 2. Similar tools for other engines

| engine | tool | how it gets text | licence | use for us |
| --- | --- | --- | --- | --- |
| Unity Mono/IL2CPP | XUnity.AutoTranslator | Harmony/detour on text setters | MIT | the model to re-implement |
| Unreal 4/5 | **UE4SS** | finds `GUObjectArray`/`ProcessEvent` by AOB scan, Lua/C++ mods hook UFunctions (`RegisterHook("/Script/UMG.TextBlock:SetText")`) or read widget properties | MIT | the Unreal base; **no XUnity-style auto-translator exists for Unreal** (searched) |
| Unreal (offline) | UnrealLocres, repak | read `.locres` string tables from the `.pak` | MIT | ground truth / dictionary, not "which line now" |
| VN / GDI / emulators | **Textractor** → **LunaHook** (LunaTranslator) | GDI text APIs + ~300 per-engine hooks (KiriKiri, Ren'Py, RPG Maker, TyranoScript …), hook codes | GPL-3 | **ideas only, no code** (AGENTS.md) |
| Ren'Py / RPG Maker / Godot | renpy-translator, VN Translator, GameStringer, RuneTranslate | script/JSON/locres file extraction, some runtime extraction | mixed | data, not live text |
| any | Frida (via REA) | JS instrumentation of native/managed calls | wxWindows-ish (permissive) | fastest way to prototype a hook before writing one |

## 3. Research tasks

IDs are `RX-` (research, branch only). Each ends in a number and a verdict, per this folder's ground rules.

**RX-1 · Read XUnity's capture path end to end (docs only, ½ day).** Trace `HookingHelper.PatchAll`, one hook class per
framework, `ComponentExtensions.GetText`, and the IL2CPP branch (`Il2CppUtilities`, `CreateProxyComponentWithDerivedType`).
Output: a call graph and the list of what is *capture* vs *translation*. Done when every file we would keep is named.

**RX-2 · Minimal BepInEx tap plugin, Mono (1 day).** Our own `LltTextTap` BepInEx 5 plugin, C#: Harmony postfixes on
`UnityEngine.UI.Text.set_text`, `TMP_Text.set_text` + `SetText(string,bool)`, resolved by name exactly like XUnity, and on
each call send `{time, componentType, gameObjectPath, text}` to `127.0.0.1:7070` (or a named pipe). No translation, no
`SetText` back. Done when Rogue Trader produces the same dialogue lines as the XUnity run (`README.md`) plus the component
type and path for each.

**RX-3 · Classify: dialogue vs UI vs placeholder (1 day).** Using RX-2's `gameObjectPath`/component type, find what
distinguishes the dialogue panel in Rogue Trader (e.g. a parent named `*Dialog*`/`*Answer*`). Use REA's `.NET` inspector on
`WH40KRT_Data\Managed\Assembly-CSharp.dll` to find the game's own dialogue view class, and hook *that* setter instead of
every text component. Number: share of transcript lines that are dialogue, before and after.

**RX-4 · IL2CPP variant (1–2 days).** Same plugin on BepInEx 6 IL2CPP (Il2CppInterop). Needs an IL2CPP single-player
title on a dev machine (none installed on M-B today). REA's `il2cpp` module reads `global-metadata.dat` to find
`TMP_Text::set_text`'s RVA. Done when the plugin logs dialogue from one IL2CPP game.

**RX-5 · Drop BepInEx: our own loader (2 days, optional).** XUnity rides on BepInEx's doorstop (`winhttp.dll` proxy) and
Harmony. Re-implement only what capture needs: a doorstop-style proxy DLL or `CreateRemoteThread` (the branch already has
`tt-inject.exe`), `mono_get_root_domain` + `mono_runtime_invoke` to load a managed tap assembly (Mono), and MinHook on the
il2cpp method pointer (IL2CPP). Verdict: whether owning the loader buys anything over BepInEx for a research tool.

**RX-6 · Unreal spike with UE4SS (1–2 days).** C++ mod for Last Train Home: hook `TextBlock:SetText` /
`RichTextBlock:SetText`, and fall back to polling visible `UTextBlock` instances' `Text` each frame (native C++ calls skip
`ProcessEvent`). Send to the same endpoint. Done when one dialogue line from Last Train Home arrives as text.

- **[x] DONE 2026-11-06 — the poll works and the hook does not.** Verify: owner played the intro; `tap.log` 1541 lines /
  ~75 s, **841 `POLL` captures**, `hook_calls = 0` after 60 s and 397 ticks across 18 s of on-screen subtitles, and
  `POLL Captain Langer` + `POLL But we are stuck as the escalating civil war blocks the direct path to the west...`
  matching the subtitle box exactly. The hook fired **11** times, all at 07:43:48, all Blueprint-authored menu strings
  (`Far From Home`, `Load Mission`, `Legion Tales`, `1.0.0.32413`) — **every one already emitted by the poll**. Numbers in
  `NOTES-UE4SS-BUILD.md` §"E1 result", design consequences in `NOTES-ENGINE-STRATEGIES.md` §3.
- **Two things E1 exposed, both measured, neither fixed yet:**
  - `FindAllOf` costs **~50 ms per pass** (397 ticks / 60 s against a 100 ms delay), so the poll enumerates every object
    in the world ten times a second to find a handful of widgets. Fix: one `FindAllOf`, then
    `NotifyOnNewObject("/Script/UMG.TextBlock")` to append new instances, and re-read only the cache.
  - **Speaker and line are separate widgets**: `Captain Langer` arrives as its own event, immediately before the caption.
    They have to be paired by screen region and frame before the text is translatable.
- **Unblocked 2026-11-05: the game is installed** at `D:\SteamLibrary\steamapps\common\LastTrainHome` (180 files,
  21.46 GB). Recon: `Train\Binaries\Win64\Train-Win64-Shipping.exe` (99.7 MB), `Engine\Binaries\ThirdParty` holds
  DbgHelp / NVIDIA / Ogg / PhysX3 / Steamworks (UE4-era layout), `Train\Content\Paks` present, `crashpad_handler.exe`
  beside the game exe, and **no EasyAntiCheat or BattlEye file anywhere in the tree** — so attaching is safe and the
  `HANDOVER.md` rule 1 condition (single-player, offline, no anti-cheat) is met.
- **First blocker is a download, so it is the owner's call:** UE4SS as a **prebuilt named release**, or built from the
  source we already have at `<UE4SS checkout>`? The prebuilt route needs one zip and a SHA-256 recorded before use
  (rule 5). Installing it means adding files to the game folder (`winhttp.dll` proxy or `dwmapi.dll` + `ue4ss/`), which
  rule 2 allows because it is additive and reversible: the game folder is backed up first, and uninstalling is deleting
  the added files.
  **ANSWERED 2026-11-06: built from source at `<UE4SS checkout>`** ("we will customize our own tools at the end"), so
  there is no download and no SHA-256 to record. `Game__Shipping__Win64` at `2b8c7686`: 514 targets, zero failures,
  `UE4SS.dll` 19.8 MB. Recipe, and the two toolset traps, in `NOTES-UE4SS-BUILD.md`.
- **Installed and instrumented 2026-11-06.** `dwmapi.dll` + `ue4ss\` are beside `Train-Win64-Shipping.exe` (nothing
  overwritten; the pre-state is in `%TEMP%\lth-win64-before.csv`), and the tap mod is
  `tap-ue4ss\Scripts\main.lua`, deployed to `ue4ss\Mods\LLTTap\` and registered in `mods.txt` and
  `mods.json`. **What remains is the owner's half, because it needs the game:**
  1. Start Last Train Home from Steam (mods are additive; no Steam launch options needed).
  2. A UE4SS console window appears and the mod prints `starting: hook on UMG SetText + 100 ms poll`.
  3. Play to a scene with subtitle or dialogue text, and leave it up for ~10 seconds.
  4. Read `Train\Binaries\Win64\ue4ss\Mods\LLTTap\Scripts\tap.log` — `POLL` lines are captions, and the `STAT` heartbeat
     reports `hook_calls` vs `poll_ticks`.
  5. **Done when one dialogue line from Last Train Home is in that log.**
- **Expected result, and it was exact:** the UFunction hook sees only traffic that goes through `ProcessEvent`
  (`UFunction.cpp:86` sets the func pointer for native functions), so UMG text writes from the game's C++ never reach the
  hook and the per-frame `GetText()` poll is the part that produces text. Confirmed 2026-11-06.

**RX-7 · Frida prototype for custom engines (1 day).** Via REA's Frida module, script a hook on Control's string bank
reader (the heap bank found on 2026-10-24) and on the GDI text APIs, as the "custom engine" track. Verdict per engine
family: hook, data extraction, or OCR.

- **Scope is now the owner's, 2026-11-05:** "any game that are not unity or unreal", with **OCR the default and the last
  effort**. So RX-7 is not "make every engine work", it is "does the cheap generic route (public text APIs + pattern
  scanning) beat OCR often enough to be worth carrying". See `NOTES-ENGINE-STRATEGIES.md` §6.3.

**RX-8 · Transcript quality report.** Same scene through tap and OCR; CER of OCR against the tap's text on real game
footage. This is the number the main app actually needs from all of the above.

- **Now unblocked and cheaper than planned.** `RX-6` produced six recorded tap logs of the same scene, so the tap side of
  the comparison already exists as data; what is missing is the OCR side of the same frames.

## 3b. The universal tool: what exists, and what does not

**As of 2026-11-06 there is no plan for the universal tool — only an architecture sketch and three prototypes that do not
share a language or a host.** Naming that plainly, because the prototypes look further along than they are:

| Piece | State | Host | Language |
| --- | --- | --- | --- |
| Unity Mono tap (`RX-5`) | works, 49/49 lines | our injector + CLR | C++ loader + managed assembly |
| Unity IL2CPP tap (`RX-4`) | works, menus only | BepInEx still | C++ |
| Unreal tap (`RX-6`) | works, dialogue + speaker | **UE4SS** | Lua |
| Custom engines | nothing | — | — |
| Classification ladder | **proven, but trapped inside the Lua mod** | — | Lua |

**The one genuinely portable asset is the ladder** (visibility → name filter → two-widget pairing → temporal promotion),
and it currently exists only as ~60 lines of Lua inside a mod that only Unreal can load. That is the thing to lift out
first, because it is the part that took six runs to get right and the part every future engine needs unchanged.

### The decision the ladder forces: split at the wire, not at the language

`RX-6` showed the hard parts are *reading widgets* and *deciding what is a caption*, and that they belong to different
layers: reading is per-engine and unavoidable, deciding is universal and now measured. So the tool splits as:

```
  in-game shim (one per family, tiny, dumb)          our core (one, smart, testable)
  ----------------------------------------           ---------------------------------
  enumerate visible text widgets                     dedupe + ladder + pairing
  read their text                                    speaker/caption attribution
  emit  {engine, panel, widget, text, seq}   ---->   session assembly, diagnostics apart
                                                     JSONL / pipe -> the app
```

Consequences, and they are the plan's whole point:

1. **The shim never classifies.** It emits every visible text with its panel and widget name and nothing else. All the
   judgement moves to code we can unit-test on recorded logs, in one language.
2. **The shim stays small enough to rewrite per engine.** The Unreal one becomes "walk widgets, emit tuples"; the Unity
   one the same; a custom-engine one is the same shape again.
3. **The six recorded runs become test fixtures.** `tap-run1..6.log` are real-world data for the classifier: run 1 is the
   false-positive corpus (credits, menus, preloaded UI), run 6 is the true-positive corpus (seven captions, one speaker).
   A classifier that reproduces run 6's `LINE`s while rejecting run 1's junk is testable without a game.
4. **It joins the app's existing seam.** The browser add-on already speaks a pipe carrying a caption event; the tap should
   arrive on the same kind of channel rather than inventing a second one.

### Tasks, in order

| # | Task | Needs a game? | Gate it produces |
| --- | --- | --- | --- |
| **RX-9** | **Freeze the wire.** One doc: the tuple the shim emits, the verdicts the core assigns, and where diagnostics go. Nothing else starts until this is fixed, because both shims and the core depend on it | no | **[x] `WIRE.md`** |
| **RX-10** | **Lift the ladder into the core**, as pure functions over tuples, with tests replaying `tap-run1..6.log` | no | **[x] `core/`: 36 checks pass** |
| **RX-11** | **Unreal shim, our own host.** **Owner decided 2026-11-06: re-implement, do not link UE4SS.** Own traversal with pattern scanning, loaded by our own injector | yes | **[x] M0 passed** — see below |
| **RX-12** | **Unity shim on the same wire.** `RX-5`'s tap already writes JSONL; align it to the contract and delete its own classification | yes | a Mono game emits the same tuples |
| **RX-13** | **Custom-engine provider.** What `RX-7` learns, doing GDI/DWrite text and pattern reads for the non-Unity/non-Unreal family | yes | a verdict per engine family: tap, extract, or OCR |
| **RX-14** | **OCR as the wired fallback.** No provider claims text for N seconds → the app's existing region OCR takes over, which is the owner's "OCR is default and last effort" made real instead of aspirational | yes | a session where the tap dies and the app keeps translating |

### RX-9 and RX-10, done 2026-11-06

- **`WIRE.md`** fixes the contract: `{v, kind, seq, tick, t, engine, panel, widget, text}` per raw event, four verdict
  kinds back (`speaker`, `dialogue`, `line`, `text`), diagnostics on a separate channel, and the shim's allowed and
  forbidden behaviour written out — "classify nothing" is the rule the whole split depends on.
- **`core/`** is the ladder in C++20 with no dependencies: `Classifier::OnTick` takes one tick of raw tuples and returns
  verdicts. **Verify: `powershell -File build.ps1` → `36 checks, 0 failure(s)`, `classifier tests passed`.**
- **The tests earned their keep on the first run**: a multi-line credit name list counted as four words and was read as a
  name plate, because the word counter did not treat `\n` as whitespace. Fixed, and the fixture stays as the regression.
- The fixtures are synthetic copies of the *shapes* measured in the six runs (a save row, a 150-row options list, a credit
  row, a name plate plus caption, the same-tick ordering race, a mid-scene speaker change). Real dialogue text is not
  committed — the shapes are what the ladder has to survive, and the text is not ours.
- One **known limitation is asserted rather than hidden**: `LooksLikeSpeaker` only recognises ASCII sentence terminators,
  so a short caption ending in a multi-byte ellipsis reads as a speaker candidate. Real captions are longer than four
  words, so it has not bitten; the test makes fixing it a deliberate change.

**Next up, and it needs one more game run:** teach the Lua shim to emit `WIRE.md` §1 lines instead of classifying, so the
core can replay a *real* session end to end. That is the last step before `RX-11` replaces the shim entirely.

### RX-11 started 2026-11-06: `shim-unreal/`, **milestone 0 passed**

Our own DLL, our own injector, **no UE4SS linked or loaded**:

- `shim-unreal/UnrealShim.cpp` loads, waits on its own thread, dumps the image layout, and hooks `PeekMessageW` with the
  MinHook already vendored under `loader/third_party` (BSD-2, unmodified, licence in place).
- **Verify, run of 2026-11-06 09:30, pid 2160** (`powershell -File shim-unreal/inject.ps1`):
  `diag image: base 00007FF67F3B0000 size 0x66B5000 (expect 0x66B5000) sections 9`,
  `diag image: SIZE MATCHES the independent tool`, `diag tick: first tick on thread 29692`, then a heartbeat every
  3000 ticks up to `84000 ticks, thread 29692`. **One thread id throughout** — that is the game thread, and it is the
  prerequisite for every later milestone. Nothing is read from the game yet.
- **The run also cost a defect worth keeping:** the first attempt failed with `Remove-Item ... being used by another
  process`. The shim opened its log with `_wfopen("a")`, which takes the file exclusively, so a log written by a running
  game could not be read or rotated until that game exited — the tool wrote evidence nobody could look at. It now opens
  with `FILE_APPEND_DATA` plus `FILE_SHARE_READ|WRITE|DELETE`, one `WriteFile` per line, and `inject.ps1` reads from a
  byte offset instead of deleting the file.
- **The image dump hands M1 its scan range for free:** `.text` at RVA `0x1000`, `0x41CEC00` bytes; `.rdata` at
  `0x41D0000`. `GUObjectArray`'s RVA `0x5FC37B0` falls inside `.data` (`0x5B78000` + `0x5DAF64`), so the signature to
  find is the code that references its *address*, not the pointer itself.
- Then M2..M5 in `shim-unreal/README.md`: walk objects, read `FText`, apply visibility and panel identity, emit the wire.

### RX-11 M1 done 2026-11-06: the locator, and the arithmetic it corrected

`shim-unreal/SigScan.cpp` is our own scanner (no UE4SS AOB helper). It builds twice: into the DLL, and into
`out\llt-sigscan.exe`, so a signature can be derived from the exe on disk without launching the game. **Verify, offline:**

```
llt-sigscan refs  <exe> 5F9C9B0      -> 71 references (the array is a hot global, as it should be)
llt-sigscan refs  <exe> 5FC37B0      -> 1 reference, a mov-store at RVA 0x1F14DF4 (a different family)
llt-sigscan scan  <exe> "48 89 3D ?? ... 48 8D 0D ?? ?? ?? ??" 5FC37B0
                                     -> 5 candidates, one resolving to 0x5FC37B0
```

Four things this cost, each worth more than the milestone:

1. **A real tool bug, then a fake correction, then the truth.** `RvaOf` subtracted the section's raw file offset while
   every caller passed a 0-based index, so the tool resolved every target 0x600 too low. Chasing that, I computed the RVA
   from UE4SS's two numbers *by hand*, got `0x5FC37B0`, and wrote it down as a correction — it is **not** the object
   array. The true value is `0x5F9C9B0`, which `[uint64]$ue - [uint64]$base` prints in one line, and which M2 found
   independently in pass 2 before the arithmetic was ever re-checked. **RVAs get computed by the machine, never by eye.**
2. **A byte pattern cannot identify a global in this binary.** `mov rax,[global] / test / jnz` occurs 19 729 times —
   it is MSVC's lazy-init accessor, emitted once per lazily initialised global, and every one of them resolves its own
   slot consistently. Shape alone is not identity.
3. **The initialiser family is a dead end, and now documented as one.** The bytes around `mov [slot],rdi` / `0x132` / `1`
   match 5 sites 0x30 apart, and on two separate runs every one of them holds the same *code* pointer (RVA
   `0x198EE90`, a dispatch thunk: `mov r10,r9 / mov rdx,r8 / jmp [r10+20h]`). They are function-pointer slots, not
   arrays. Kept only as a layout-moved canary.
4. **The array is a global by value, and structure finds it.** M2's `.data` sweep reported
   `max=2162688 num=44626 maxChunks=33 numChunks=1 item0=FULL vtableInImage=yes` at **RVA `0x5F9C9B0`** — exactly the
   address UE4SS named, with 33 chunks reserved and 44 626 objects live. That run scored it 6/7, because the seventh
   invariant was mine: "item 0 is reserved, so it must be empty". This build leaves it full, so **an invariant the engine
   contradicts is not a check** — item 0 is logged now, not scored.

**M1's runtime half ran twice (pids 19160 and 24380) and did its job: it produced the measurement that killed its own
premise.** All five sites matched, the expected slot was present, and the values showed the family is not the array. That
is a cheaper way to be wrong than shipping a locator that reads a thunk and calls it an object array.

**M2's first run also cost 31 seconds of game-thread time** — 767 463 candidates x guarded reads, 3 million SEH frames,
because every read went through `__try`. The sweep now reads only the four fields inside the candidate with plain loads
(the window is in `.data` by construction) and follows pointers with guarded reads **only after the geometry agrees**.

So **M2 stops looking for a signature and makes the structure decide**: collect candidate pointers from the accessor
slots (~19 726 of them, deduplicated, non-null at attach time), then validate each as `FUObjectArray*` against the member
offsets UE4SS printed from reflection (`ObjObjects` at `0x10`, `Objects` at `+0x00`, `MaxElements` `+0x10`, `NumElements`
`+0x14`, `MaxChunks` `+0x18`, `NumChunks` `+0x1C`), using invariants that a wrong candidate cannot satisfy:
`0 < NumElements <= MaxElements`, `MaxChunks == (MaxElements + 0xFFFF) >> 16`, `NumChunks == (NumElements + 0xFFFF) >> 16`,
the chunk pointer readable, and item 0 empty (index 0 is reserved in every UE4 object array). One survivor is the array;
zero or two survivors is a refusal with the numbers printed. That is the rule the project already has — a layout that is
not known is a refusal, never a guess — applied to finding the object instead of reading it.

**M2 is built and passed (pid 33816).** `ObjectLayout.h`, `ReadGeometry`/`FollowPointers`,
`FindObjectArrayByStructure`:

- **A second pass for the by-value case.** If no pointer candidate validates, it sweeps `.data` every 8 bytes and tries
the structure in place, because "a global by value" has no pointer to follow. The log says which pass found it.
- **It runs on the game-thread tick, not on our own thread.** The object array is mutated by the engine; the first
  version read it from the worker thread, which is the exact race the project rules forbid. It now runs inside
  `PeekMessageW` at tick 60, and logs the wall-clock cost as "game-thread time" so a scan that hitches the game is a
  measured number rather than a suspicion.
- **A refusal still reports.** Near misses keep their numbers and the top seven are logged with `score=n/6`, so a failed
  run says how close it came instead of only that it failed.
- **A fast path first.** The documented RVA is validated before anything is swept, so a healthy run costs four loads and
  never pays for the 6 MB scan. The sweep remains as the discovery mechanism for a build whose RVA is unknown.

**And the gate that outranks all of it:** `Q-10` in `TODO.md`. Every task above builds a tool that cannot ship until the
Store shape is decided. Research continues; building a product around it does not.

## 4. Order and gates

1. RX-1 → RX-2 → RX-3 on Rogue Trader (installed, Mono, single-player). Gate: RX-3 gets dialogue-only text at > 90% of lines.
2. RX-8 as soon as RX-3 passes — it pays back into the shipping OCR work immediately.
3. RX-6 (Unreal) and RX-4 (IL2CPP) in parallel after that; RX-5 and RX-7 only if a concrete game needs them.

**Decided by the owner, 2026-11-02** (supersedes the ordering above where they differ):

- **Scope: Mono *and* IL2CPP.** Mono first (Rogue Trader is Mono and installed), IL2CPP immediately after — which means
  an IL2CPP title has to be found and approved before RX-4 can produce a number.
- **BepInEx is a stepping stone, not the destination.** RX-2 is a BepInEx 5 plugin of our own; RX-5 (own loader, no
  doorstop, no Harmony) is then mandatory rather than optional. The point of the whole exercise is a smaller tool than
  BepInEx + XUnity (~15 MB, ~70 files) that does capture only.
- **Output: research only.** JSONL plus console, reusing `127.0.0.1:7070` and `endpoint.ps1`'s file format. Nothing feeds
  the app live; that would need a new D-xx and a change to D-07 first.
- **RX-1 before any code.** Done 2026-11-02 (`README.md`).

**Decided by the owner, 2026-11-15** (this block supersedes the "research only, nothing feeds the app live" bullet above,
and the "never merges" rule in §5; the tasks it creates are §6):

- **The tap becomes an optional source in the WinUI app**, merged eventually -- but **OCR is always the number one text
  extractor**. The tap is what a user turns on for a game whose text the screen cannot give us cleanly; it is never the
  default path, and nothing in the app may depend on it being present.
- **The product is the conversation transcript**, not every string on screen: speakers and dialogue lines, in order, with
  the HUD, options lists, item names and placeholders dropped.
- **Universal across engines, custom ones included where an adapter can exist.** RX-16 decides what that can honestly
  mean, because a custom engine has no generic way to hand over its text.
- **UE 5 is unproven.** The shim's RVAs are verified for **UE 4.27 Shipping only**; the owner will install **Still Wake
  The Deep** (UE5) and, until it is installed, a UE5 build must be refused rather than misread (RX-15).
- **Schedule: work resumes mid next week, 2026-11-18 (Wednesday).** RX-12 needs the game, RX-14 does not.

## 5. Rules for all of it

- Single-player, offline, games the owner owns. Never an online title or anything with anti-cheat (GWENT, Master Duel,
  Crab Game are out).
- Read-only: capture text, never write game memory, never bypass DRM or licence checks.
- No GPL code (Textractor, LunaHook, FModel): architecture notes only. MIT/BSD (XUnity, UE4SS, MinHook, Harmony) may be
  reused with attribution in `ATTRIBUTIONS.md` if anything ever leaves this branch.
- **Merge path, decided 2026-11-15** (this replaces "nothing here merges into `main`"). The research code stays on this
  branch; what crosses to `main` is an **optional app feature**, and the first thing that crosses is a **D-xx row in
  `docs/ARCHITECTURE.md`** -- a second text source behind the existing Source switch, OCR still the default. The injector,
  the shim and everything added to a game folder **never go inside the MSIX package**: they are a separate companion the
  user installs, which is Q-10's answer and stays true after the merge.

## 6. Second phase: from a research tap to an optional app source

Owner direction, 2026-11-15. Phase 1 answered "can we read the text at all" -- and it can, on Unity Mono, Unity IL2CPP and
Unreal 4.27, with the classification ladder in `core/` running on captured lines. Phase 2 answers "is it good enough to be
a feature". Each task keeps this folder's rule: a number, a verdict, and a dated section in `README.md`.

**RX-12 · The transcript, measured.** Take one ~10-minute dialogue capture per engine we support (`shim-unreal` on Last
Train Home, `tap` on Rogue Trader) and score `core/`'s verdicts against a hand-labelled transcript.

- Accept: precision and recall of `LINE` per capture, the share of HUD/options/placeholder tuples dropped, and the
  speaker-line pairing rate. Phase 1's "dialogue: 49 of 49 body lines" was capture, not classification.
- Verify: the tables and the labelled files (game text stays out of git; labels as tuple indices) in `README.md`.
- Gate for the whole phase: **> 95% of dialogue lines kept, < 2% of non-dialogue lines kept** on Last Train Home.
- **Measured 2026-11-20 on Last Train Home (`shim-unreal`): the gate does not pass.** 13,851 raw events in 1,074 ticks,
  labelled as 32 captions and 19 name plates: recall **43.8 %**, precision **19.4 %**, leakage **0.7 %**, pairing
  **100 %**. Two causes, each shown by a `seq` in `README.md`: the name plate is re-set with every caption, so rung 3 takes
  the caption as `Text`; and `LooksLikeSpeaker` counts Latin words and ASCII terminators, so a short Japanese line is a name
  plate. The Rogue Trader half still needs a capture in the current wire format — its 2026-11-03 JSONL predates
  `WIRE.md` §1 (`t/hook/type/path/text`, no `tick`/`seq`).
- **IL2CPP tap verified live 2026-11-20 (M-B):** `tapdriver.exe SlimeRancher2` attached it, the game was restarted and
  re-attached, and the saved session replays as 111 events in 10 ticks -- 106 `TEXT`, 5 `SPEAKER`, 0 `LINE`, i.e. the
  main menu and options screen. The setter path, the contract, the pipe and the re-attach are proved; a dialogue scene is
  the one thing no run has seen.
- **Unity half fixed 2026-11-20 (owner's call: the line matters, the speaker does not).** A tick that changes exactly one
  short and one long text is a pair **whatever panels they sit in**, so the long text's panel learns the speaker and rung
  4 confirms it on the next caption. Rogue Trader **0 % -> 53.6 % recall at 93.8 % precision** (was 0 of 28 with nothing
  to measure); Last Train Home unchanged at 90.6 % / 42.6 %. `65 checks`.
  - **Two fixes were measured and rejected first:** "a widget that spoke twice is a caption widget" took Unity to 96.4 %
    recall but dropped Unreal precision to **7.7 %** (402 `LINE`s, **186 from one ammo counter**, leakage 2.8 %); and
    "the nearest ancestor holding two text widgets" still split the cue (`CuePlace`) from the speaker (`LeftSide`). Both
    are in `README.md` with their numbers.
- **Unity tap aligned 2026-11-20:** `TextPoller.cs` now emits `WIRE.md` §1, verified on Rogue Trader (40 tuples in 12 s,
  contract shape). A Rogue Trader dialogue capture and its labels are what remains for the second engine.
- **Both named defects fixed 2026-11-20, and the same capture re-scored.** The name test now decodes UTF-8 codepoints and
  rejects `。 、 ！ ？ ： ； …`, with a twelve-character CJK limit; a plate that repeats the panel's speaker is a repeat and
  not a new pair; and a confirmed panel remembers the widget that carried its first caption, so HUD text in the same panel
  stops becoming a `line`. Recall **43.8 % -> 90.6 %**, precision **19.4 % -> 43.3 %**, leakage **0.7 % -> 0.4 %**,
  pairing **100 %**. `59 checks`.
  - **The gate still fails on recall, and the reason is structural:** the three losses are `#603` (the caption on screen
    when the shim attached) and `#13179`/`#13181` (the opening of the box, before a second caption proves it dialogue).
    Two ways out are written down in `README.md` and **neither is taken**: a retroactive verdict for an older `seq`, or
    trusting the first pair -- which is the guess the ladder exists to avoid.
  - **The 38 false `LINE`s left** are panels confirmed by accident (a title/value row followed by another value tick).
  - **First live session after the fix, 2026-11-20:** same intro, three `--save` files (one per session), 846 events and
    11 `LINE` each -- the six captions (`#805`..`#810`) and five train-car descriptions from an info panel that was open
    at the same time (`#838`..`#846`). `0` unattributable events, and the shim's heartbeat records `47 refused for no
    name`, so the identity guard is doing its job. The five false lines are the limit WIRE.md §4 names: a repeating title
    beside a changing paragraph is a dialogue box, a credit row and a car description at once.

**RX-13 · Live delivery: a pipe, and a driver.** Off the JSONL file and onto `WIRE.md` §1 frames over a named pipe
(`\\.\pipe\llt-game-tap`, the shape the browser tap already proved), plus the process half the tool never had: find the
game, wait for it, attach, re-attach after a restart, and say "already loaded" instead of a false success.

- Accept: the same capture yields the same verdicts through the pipe as through the file; a game started after the tool
  is found; a restarted game is re-attached.
- Verify: one run of each, numbers in `README.md`. The app-side client is **not** in this task and needs the D-xx (RX-17).
- **Built 2026-11-20, M-B; the pipe half is verified and the game half is owed.** `WIRE.md` §7 is the transport contract,
  `core/WirePipe.h` is the tap's sink, `core/TapDriverHost.cpp` is the receiver and driver, and `core/TapDriver.cpp` holds
  the attach decisions as pure logic (73 checks).
  - **Verify: `build.ps1` -> `36`, `96` and `73 checks, 0 failure(s)`, zero warnings in new code.**
  - **The pipe equality holds on both engines**: Last Train Home 13,851 events / 1,074 ticks / 72 `LINE` and Rogue
    Trader 1,047 / 141 / 0, each replayed through the pipe with a verdict stream identical to `wirereplay.exe`'s.
  - **Found after the tool, and refused with evidence**: a stand-in process named `Train-Win64-Shipping.exe` started
    after the driver was found and refused once (`-Shipping.exe: yes, Engine\: no`), and `notepad.exe` likewise.
  - **Owed, and it needs a game run**: a live attach, a restart with a real re-attach, and a shim writing to the pipe
    from inside a game. The decisions are tested; the pair has not run together on a game yet.
  - **First live run, 2026-11-20, failed in the driver and not in the shim.** `AdapterSpec::tapBinary` is written relative
    to `.`; the driver resolved it against `core\build`, the injector answered 4 ("dll not found"), and it
    did that three times per pid before giving up. Fixed: the binary resolves from `..\..`, a missing binary is one
    refusal line naming the file and its `build.ps1`, and a failed attach waits four polls before the next attempt.
    `tapdriver.exe --check` prints every binary; `--save <capture.jsonl>` mirrors the raw stream, because the tap writes
    no capture file while a receiver listens. **89 checks, 0 failures**; `--save` reproduces the 13,851-line capture line
    for line.
  - **Verified live, 2026-11-20, on Last Train Home.** The fixed driver attached, the shim found the pipe, and the
    receiver classified **612 verdicts** through it: 610 `TEXT`, 2 `SPEAKER`, 0 `LINE`. That was a gameplay/HUD session,
    so the missing `LINE`s are the content and not the transport. 117 of the 612 were unattributable -- 70 `None/None`
    with text read from memory that was no longer a widget, and 47 with an empty panel. The shim now refuses the first
    kind and counts it; the second is recorded for RX-12, because the dialogue capture has 681 empty-panel events and
    refusing them could cost captions.
  - **Fully verified 2026-11-20 on Last Train Home.** The intro's captions came through the pipe (`LINE #805
    LabelBox/SubtitleLabel ヨーロッパの中心に生まれた新共和国へ…`, six per session, one `DIALOGUE`), and the saved capture holds
    **two sessions** -- 1,648 events with a `seq` reset at 824 -- because the game was restarted and the receiver kept
    listening. That is the re-attach. Each session replays to 709 `TEXT`, 106 `SPEAKER`, 6 `LINE`, 1 `DIALOGUE`.
  - **Two defects from that run, both fixed:** one `--save` file held two sessions, so `wirereplay` merged their ticks and
    doubled every verdict (2,964 lines from 1,648 events) -- `--save` is now one file per session and the classifier
    resets on every new connection; and the shim now refuses a widget whose name did not resolve (70 `None/None` events).
  - **For RX-12:** 106 of the `SPEAKER` verdicts are credits names (`Martin`, `Jan`, `Roman`), which is
    `LooksLikeSpeaker` admitting exactly what it was written to admit. Precision is the number to move, and it is now
    measured live, not only from a file.

**RX-14 · One adapter contract for every engine.** `detect -> attach -> emit`, with the engine-specific part behind it:
Unity Mono, Unity IL2CPP, Unreal 4, Unreal 5. Detection reads the process image (`MonoBleedingEdge\`, `GameAssembly.dll`,
a UE `*-Shipping.exe` with `Engine\`); an image that matches nothing is a **refusal with the evidence printed**.

- Accept: `core/TapAdapter.h` plus a registry; the four existing taps become adapters without losing a measurement; an
  unknown process produces one diagnostic line naming what was looked for.
- Verify: `build.ps1` green, the refusal demonstrated on a non-game process, and the four taps still emitting the same wire.
- **Done 2026-11-19, M-B.** `core/TapAdapter.{h,cpp}` is the contract and the registry (three families; the tap binaries
  it names are read off this branch, and a test fails if a rename breaks that). `core/AdapterProbe.cpp` is the only file
  in `core/` that calls Win32 -- its own exe, so the contract stays dependency-free -- and it fills a `ProcessImage` from
  a live process or from an install with no game running (`-path`), read-only.
  - **Verify: `build.ps1` -> `36 checks, 0 failure(s)` (RX-10) and `96 checks, 0 failure(s)` (RX-14).**
  - **All three installed games are recognised, and a non-game is refused with one line:**
    - `unity.mono` for Rogue Trader (`WH40KRT.exe`, `MonoBleedingEdge\ yes, Managed\ yes, GameAssembly.dll no`, 6000.0.64)
    - `unity.il2cpp` for **Slime Rancher 2** (`GameAssembly.dll yes`, 6000.0.73) -- the game RX-4 already used, so the
      family is not new; what is new is that detection names it without being told
    - `unreal` for Last Train Home (`-Shipping.exe yes, Engine\ yes`, version **4.27.2.0**)
    - `NoClaim` for `notepad.exe` and for a live `powershell.exe`, each naming all three rules and every marker
  - **Two defects found by running it on real installs, both now rules:** a Unreal Shipping exe is **not** beside its
    `Engine\` folder (Last Train Home's game is `Train\Binaries\Win64\…`, three levels down), so the probe judges from
    the highest ancestor that looks like a project root; and a marker list must be built from markers -- listing every
    file let one game's bundle folder contribute 5,000+ entries, and the cap starved `Managed\`, refusing a Mono game
    the tool has run for weeks.
  - **Not verified:** the attach half on a live game (nothing was injected here), and a Unity 6 IL2CPP **dialogue**
    scene -- RX-4 saw Slime Rancher 2's menu only, so the setter hooks are proved on that build but no caption has come
    through them. Both need a game run: `adapterprobe.exe <process>` while it plays.
  - **Live-process check, owner's run 2026-11-19: the detect half is done.** `adapterprobe.exe 34288` claimed the running
    `Train-Win64-Shipping.exe` (180 modules, 12 paths, `Engine\ yes`), `adapterprobe.exe 33068` claimed the running
    `SlimeRancher2.exe` (`GameAssembly.dll yes`, 6000.0.73), and `adapterprobe.exe 3804` -- the **launcher** `Train.exe`
    in the same folder -- was refused, with `Engine\: yes` in its evidence. That last run is the useful one: the exe
    name clause and the `Engine\` clause each hold on their own, and only both together claim a game.
  - **Hazard found in the same `-v` output, for M9:** `UE4SS.dll` is **loaded inside the running game**
    (`Train\Binaries\Win64\dwmapi.dll` proxy + `ue4ss\UE4SS.dll`). Two independent systems walking the same
    `GUObjectArray` is not a fair measurement of *our* shim, and the Lua tap may still be enabled. Disable UE4SS in that
    folder before the M9 capture and say so in the section.
- **Slime Rancher 2 re-approved by the owner 2026-11-19** (`<example game folder>`, Epic, Unity 6 IL2CPP, no
  anti-cheat). It is the game RX-4 already used on 2026-11-03, so nothing new needed approving; the owner's first
  reading of it that day was "a UE5 game", which it is not. **RX-15 still waits for a UE5 title:** `Still Wakes the Deep`
  is in the Steam library as an **empty folder**, so nothing UE5 is installed.

**RX-11 M9 · The wire is proven; the shim was classifying, and that is what hid the Japanese (2026-11-19).** Owner ran the
game in Japanese; the shim passed M0/M2/M3/M4/M5 on every attach, scanned 847-1,262 text widgets, and wrote a
correct-shaped `WIRE.md` §1 capture — in English, while the screen was Japanese (`TextLanguage=ja`, Japanese fonts
loaded, screenshot of 百科事典 / 列車 / 車両).

- **The cause, found in the code rather than guessed:** `IsTextWidgetNameInteresting` admitted a widget to the watch list
  only if its name contains `subtitle` or `speaker` — five widgets out of 862. The shim was **classifying**, which WIRE.md
  §1 forbids outright ("classify nothing" is the rule the whole split depends on), and it never read the menus, the
  encyclopedia or the HUD, which is where the Japanese was.
- **M10 half one, done: every non-CDO text widget is watched** (`kMaxWatched` 256 -> 4096; the name test survives only
  as a panel-chain log switch). Measured: 5 events -> **764 events**, 120 KB, on the same credits screen, UTF-8 intact.
- **M10 half two, and it is now required rather than optional.** With everything watched, the **Japanese main menu**
  (screenshot: 旅を続ける / 旅をロード / 新しい旅 / オプション / 百科事典 / ガイド / 旅の概要 / クレジット, chapter card 第1章
  遥かなる故郷) produced **0 CJK in 764 events**, and the same panel paths read `"Primary title"` / `"Side title"` /
  `"Item Name"` — the designer's **placeholder**, not the string on screen. Only 13 reads were refused (`not an FString
  shape`) against 806 that returned text, so the reader is not choking; it is reading the wrong string.
- **M10c, DONE 2026-11-20: the tap reads the game's own language.** `FText` resolves through `ITextData`, and
  `ITextData::GetDisplayString` is **vtable slot 2** on 4.27 (UE4SS's generated vtable map, the same source as the M2
  offsets). Measured on the same class of screen that gave 0 CJK the day before: **832 events, 66 containing CJK**
  (`百科事典`, `経過日数：`, `略歴`, `ミッション をロード`, a full Japanese privacy notice). Guards: vtable and slot
  entry must be inside the image, the call is SEH-guarded in its own function, and the measured `+0x28` read stays as the
  fallback.
- **Next for RX-11/RX-12: a capture of actual dialogue.** The M10c capture replayed as `832 raw events in 6 ticks, 0 LINE`,
  which is correct for a save/encyclopedia screen — the ladder only promotes a panel once a second caption arrives under
  the same speaker. RX-12's scoring needs dialogue, not a menu.
- **The pump half is answered and needs no work:** with the heartbeat at 600 ticks a menu session logged **114 heartbeats
  and 164 scans**, so the shim keeps watching while the window is unfocused. The earlier silence was the game being
  paused or closed. **Do not rewrite the scan off `PeekMessageW` without new evidence.**
- **RX-12 still cannot be scored**: precision and recall on placeholders would measure the shim, not the game.

**RX-15 · UE 5 layout proof. `[x]` done 2026-12-08 on M-A. Still Wakes the Deep (UE 5.4 Shipping): build identified,
  array walked, `Class` resolved, `TextBlock` found, `Text` at `0x1A0`, `FText`'s string at `+0x28`, 32 `LINE` verdicts from
  the owner's opening scene.** `GUObjectArray`, `FName`, `FText` and the widget offsets re-derived **from this build's own reflection**, the way
  M1-M7 did for 4.27; the two RVAs in `Signatures.h` become a version table, and a build whose version is unknown is
  refused with the numbers it did find.

- Verify: M3/M5/M6-equivalent counts against the independent tool, plus one real `LINE` from a dialogue capture.
- Until this passes, `shim-unreal` is a **UE 4.27-only** tool and says so. **Passed 2026-12-08: it is no longer 4.27-only.**
- **M10a measured 2026-12-06 (M-A).** `<game folder>` is a **UE 5.4 Shipping** build; UE4SS 4.0.0's own
  pattern scan named it and found `GUObjectArray` at RVA `0x999F6E0`, `FName::ToString` at `0x11E1160`,
  `StaticConstructObject_Internal` at `0x13DFC30`, `FUObjectHashTables::Get()` at `0x13E9860` and `GNatives` at
  `0x999E180`, and measured `FText` at `0x10` bytes. Evidence: `ue5/UE4SS-5.4-2026-12-06.txt`, README RX-15 M10a.
  **Still open:** the `UWidget` / `UUserWidget` / slot offsets for 5.4, the version-table entry that holds them, and one
  real `LINE` from a live dialogue capture.
- **M10d-M10g measured 2026-12-07 (M-A).** The RVAs and the widget offsets are in `BuildLayout.h` as a second table entry;
  the build is chosen by structure (`5.4 ACCEPTED at RVA 0x999F6E0`, `4.27 REFUSED`), `Class` resolves, the `TextBlock`
  class is found, `Text` is at `0x1A0` and **`FTextData`'s `FString` is at `+0x28`**, measured by the probe. One main-menu
  session produced **84 raw events on the wire** and the replay reproduced all 84, `0 ignored`. Evidence:
  `ue5/wire-5.4-main-menu-2026-12-07.jsonl`, README RX-15 M10d-M10g.
  - **One gate left: a `LINE` from a real caption.** `0 LINE verdict(s)` on that capture is correct rather than broken --
    the only dialogue widget live at a main menu carries the designer's placeholder. The 5.4 `GetDisplayString` getter is
    still underived (both call conventions refuse), which does not block reading text but is the reason a *localized*
    build would show the source culture, per M10b.
- **M10h, 2026-12-08 (M-A): the owner played the opening scene.** 37 caption events, 33 distinct real lines, speakers
  inline (`Trots:  ...`, `O'Connor:  ...`). Capture `ue5/wire-5.4-dialogue-2026-12-08.jsonl`. **Text acquisition on 5.4
  is proven.** The replay is still `0 LINE`: this game writes the speaker and the line into one string, and rung 3 wants
  two widgets in one panel; the game's own plate sits in a different panel from the caption.
  - **Blocking item at the time: a classifier rung for an inline caption** (`Name:  line`), with positive and negative
    cases in `ClassifyTest.cpp` (`FPS : 0` and `Date: 01/01/2001` must stay `TEXT`). **Landed in M10i.**
  - Also found: the plate and separator change but `IsEffectivelyVisible` refuses them (234 change lines, 139 events);
    evidence `ue5/shim-5.4-caption-changes-2026-12-08.txt`.
- **M10i, 2026-12-08 (M-A): rung 5, and the row closes.** `LooksLikeInlineCaption` splits `Name:  line`; a panel confirms on
  the second differing inline caption from the same widget. Five new tests, `95 checks, 0 failure(s)`. The owner's capture
  replays as `139 raw event(s) in 40 tick(s), 0 ignored, 32 LINE verdict(s)`, every `LINE` from `Border_Text/DialogueText`
  with its speaker split out, one `DIALOGUE` confirmation, nothing from the menu or the debug HUD.
  - **Verify met:** M3/M5/M6-equivalent counts against the independent tool, plus one real `LINE` from a dialogue capture.
  - **Still open, and not part of this row's verify:** the 5.4 `GetDisplayString` convention is underived (M10f/M10g), so a
    *localized* build would read the source culture rather than the display one; and `IsEffectivelyVisible` refuses the name
    plate (M10h finding). Both are new rows, not debts of this one.

**RX-16 · Custom engines: decide what "universal" can honestly mean.** A memo, no code, because the options cost very
different amounts: (a) an adapter per engine, days each, and only for engines somebody has reverse-engineered; (b) the
OS-level paths that are legal today -- UI Automation text and our own OCR; (c) hooking a shared text-API family
(GDI/DirectWrite) that some custom engines happen to use.

- Accept: the three options with what each can and cannot reach, the per-engine cost measured on one example, and a
  recommendation. **No promise of "any engine" survives this task unless a number says so.**
- **Done 2026-11-20, M-B.** `NOTES-UNIVERSAL.md` is the memo. Verdict: **only OCR reaches every engine**; the tap routes
  reach named populations. Cost anchors, all previously measured on this branch: Unreal M0-M10c with 2 defects for 4.27
  only, Unity Mono two days, Control injection plus "plain UTF-8 in the heap" and then no further, OCR 29-64 ms a stage
  warm, UIA 6.5 s a whole-tree walk with no push events, and the GDI hook logging four APIs on a self-test target and
  zero on Unity or Unreal.
  - **Recommendation:** claim the three adapters that exist, keep OCR as the answer to everything else, keep the GDI hook
    as evidence for a named title only, and treat a custom-engine tap as a per-title project whose first deliverable is
    the text watch Control's probe never ran.
  - **Not claimed, and written down as not claimed:** no custom-engine game probed end to end, DirectWrite unmeasured, the
    game-accessibility UIA probe never run, OCR quality on game text unquantified (RX-8).

**RX-17 · App integration: the optional third source.** After the `docs/ARCHITECTURE.md` D-xx row: the Live window's
Source switch gains a third entry, "Game tap (experimental)"; it is disabled when no tap is running, the app never
installs the companion, OCR stays the default, and a tap line enters the same `CaptionEvent` path the browser source uses.

- Accept: the D-xx row written and approved first; a tap session and an OCR session produce the same overlay behaviour;
  with no companion installed nothing regresses.
- Verify: the pipeline/overlap tests on `main`, plus one session of each on this machine.

**Schedule.** Work resumes **mid next week, 2026-11-18 (Wednesday)**. Queue: RX-14 first (no game needed, so it fits a work
day), then RX-12's captures, then RX-13; RX-15 waits on the owner, RX-16 is a reading task for a quiet hour.

**Updated 2026-11-19: RX-14 is done** (see above), so the queue is now RX-12 (the transcript, measured -- needs a game
run on Last Train Home and Rogue Trader), then RX-13, then RX-16. **RX-15 is still blocked**: no UE5 title is installed.
Slime Rancher 2 is the game RX-4 already used, so it adds no new family; what it adds is an **optional third RX-12
capture** -- a Unity 6 IL2CPP dialogue scene, which is the one thing RX-4 never saw (menus only).

**Updated 2026-11-20 (end of day): RX-13 is verified end to end, RX-16 is answered, and RX-12 has new numbers.**
The pipe carried real captions (`LINE #805`..`#810`, Japanese, `LabelBox/SubtitleLabel`), a restart re-attached while the
receiver kept listening, and the two named classifier defects are fixed (recall **43.8 % -> 90.6 %**, precision
**19.4 % -> 43.3 %**). What is left:

- **Owner decisions, no game needed.** (1) The opening line of a dialogue box is structurally lost -- a retroactive
  verdict, or trusting the first pair; (2) five false `LINE`s from an info panel open beside the captions -- a per-game
  panel allow-list, a caption-length ceiling, or dropping `TEXT` panels; (3) the Unity tap's panel granularity, which is
  the contract's `panel` definition.
- **A labels file for the live capture**, so the pipe's transcript is scored and not merely counted.
- **RX-15** when a UE5 title exists, and **RX-17** after **D-45** lands on `main` -- the row is committed on
  `docs/d45-game-tap-source` (worktree `<work folder>`) and waits for the owner's merge and push. The **IL2CPP tap**
  speaks the contract and is verified live on Slime Rancher 2 (111 events, 5 SPEAKERs, 0 LINE -- menus);
  what it lacks is a dialogue scene in that game.

Sources: XUnity source (above); [XUnity.AutoTranslator](https://github.com/bbepis/XUnity.AutoTranslator);
[RE-UE4SS](https://github.com/UE4SS-RE/RE-UE4SS); [UE4SS Lua API](https://docs.ue4ss.com/dev/lua-api.html);
[LunaTranslator](https://github.com/HIllya51/LunaTranslator/blob/main/README_en.md);
[GameStringer](https://github.com/rouges78/GameStringer); [RuneTranslate](https://alternativeto.net/software/runetranslate/about/);
[renpy-translator](https://www.sourcepulse.org/projects/21674338); [VN Translator](https://vntranslator.pages.dev/docs).
