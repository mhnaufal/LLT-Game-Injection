# One tap, three engine families: what is universal and what is not

Research, 2026-11-05. The goal is one tool that reads a game's text on **Unity, Unreal and unknown/custom** engines,
re-implementing what XUnity and UE4SS do rather than shipping either. This note maps the three families onto a single
architecture, says which claims are measured and which are read from source, and names the two experiments still owed.

Nothing here needs a game except the `RX-` work already listed at the end.

---

## 1. What is already proven, by engine

| Family | State | Evidence |
|---|---|---|
| **Unity, Mono** | **Works.** Own loader, no BepInEx, no restart; 49/49 dialogue lines of the owner's scene | `RX-5`: `llt-inject` + `mono_*` + `PlayerLoop` hop, `README.md` |
| **Unity, IL2CPP** | **Works (menu only).** 201 distinct texts, output identical in shape to Mono | `RX-4`: native `il2cpp_*` API + `set_text` detours, `README.md` |
| **Unreal 4/5** | **Works.** Real dialogue out of Last Train Home, 841 `POLL` captures in 75 s; the `SetText` hook fired **0 times** on subtitles | `RX-6`: UE4SS 3.0.1 built from source + `tap-ue4ss/Scripts/main.lua`; numbers in `NOTES-UE4SS-BUILD.md` |
| **Unknown / custom** | **Nothing.** Only an idea: GDI text APIs and engine-specific reads (`RX-7`, unstarted) | `PLAN.md` |

## 2. The five jobs every tap has to do

Every engine needs the same five things. The families differ in *how* they answer 2, 3 and 4, and not at all in 1 and 5 —
which is what makes one tool possible.

| # | Job | Universal answer | Where the families differ |
|---|---|---|---|
| 1 | **Get code into the process, on the right thread** | `CreateRemoteThread(LoadLibraryW)` from outside (`RX-5`, 300 KB, works), then borrow a callback the engine already publishes on its main thread | Unity: `PlayerLoop.SetPlayerLoop` / `Camera.onPreCull`. Unreal: `ProcessEvent` on a known UFunction, or the game thread via `GEngine` tick. The *shape* is identical: publish a callback, then detach |
| 2 | **Enumerate text-bearing objects** | Ask the engine for its object graph | Unity Mono: assemblies + `Object.FindObjectsOfType`. Unity IL2CPP: **do not** walk arrays by hand (RX-4: the array-data offset was not 32 and could not be guessed). Unreal: `GUObjectArray` (`ForEachUObject` in unrealsdk handles **four** layouts by engine version) |
| 3 | **Read the text** | Either **poll a value** or **hook a setter** | Unity: property getter, or a detour on `set_text`. Unreal: `GetText()` by pointer swap, or a **`UFunction::Func` swap** which only sees Blueprint traffic (see §3) |
| 4 | **Attribute it** | Walk the parent chain to a stable path | Unity: `transform.parent` names. Unreal: `UObject::GetFullName()` / `GetOuterPrivate()` chain. Both give the same thing `classify.ps1` already consumes |
| 5 | **Emit** | One sink, JSONL, diagnostics on a different channel | Ours already: the pipe/file. The `# host started` bug is the reason this is a *rule*, not a detail |

## 3. Unreal, verified from the UE4SS v3.0.1 source

- **The hook replaces a pointer, it does not detour code.** `UFunction::RegisterHook` does
  `SetFuncPtr(&Internal::UnrealScriptFunctionHook)` (`deps/first/Unreal/src/UFunction.cpp:86`) and restores
  `GetOriginalFuncPtr()` on unregister (`:129`). So the *field inside the UFunction object* changes.
- **Therefore: Blueprint/`ProcessEvent` calls are caught, direct C++ calls are not.** A direct call
  `Text->SetText(x)` from C++ compiles to the function's real address and never reads `UFunction::Func`. This confirms —
  from source, with the line — the claim that prompted this research, which the summary had asserted and I had left open.
- **A real detour on the function's code address is what would catch both**, and that is exactly what our Unity tap does
  (`set_text` detoured at its address, RX-2/RX-4). UE4SS does not do that for UFunctions, so if a game sets subtitles from
  C++ the Unreal tap must **poll widgets** (`GetText()` each frame) instead — which is the same trade RX-5 already chose
  on Mono, and it is the cheaper one.
- **MEASURED 2026-11-06 on Last Train Home, and the prediction was exact.** Both hooks were registered against the live
  game (`[RegisterHook] Registered native hook (7, 8) for Function /Script/UMG.TextBlock:SetText`, same for
  `RichTextBlock:SetText`), the tap polled at 10 Hz, and the owner played the intro dialogue. Result:
  - **`hook_calls = 0` after 60 s and 397 poll ticks**, across a stretch that included 18 seconds of on-screen subtitle
    text. Every dialogue line arrived through the poll and **not one** through the hook.
  - **The hook is not broken, it is simply the wrong door.** At 07:43:48 it fired 11 times in a row — `Far From Home`,
    `Chapter 1`, `Load Mission`, `Legion Tales`, `1.0.0.32413` — all main-menu/loading-screen strings, i.e. widgets whose
    text is set from Blueprint. **Every one of those had already been emitted by the poll microseconds earlier**, so the
    hook adds nothing even where it works.
  - **So the Unreal provider is poll-only.** A code-address detour on the game's own setter would be the only way to get
    push semantics, and it is per-game-version work with an offset we are not allowed to hardcode (rule 1). Not worth it
    while polling delivers 100% of the lines.
- **Polling the object array is not free: `FindAllOf` costs ~50 ms per pass.** 397 ticks in 60 s against a 100 ms delay
  means the callback itself ran ~51 ms, and the game was already loaded. That is the per-tick price of "iterate every
  `TextBlock`". The cheap fix is to enumerate once with `FindAllOf` and then track new widgets with
  `NotifyOnNewObject("/Script/UMG.TextBlock")`, keeping a cached list and reading only those — the same shape as the
  Unity tap's cached instance list. **Not yet measured; the 50 ms is.**
- **Speaker and line are separate widgets.** The poll emitted `POLL Captain Langer` and then
  `POLL But we are stuck as the escalating civil war blocks the direct path to the west...` as two events, because the
  name plate and the caption are two `TextBlock`s. Any tap must pair them (same screen region, same frame, stable object
  path) or the translator receives a bare name as if it were a sentence — the same defect the app's `CaptionOverlap` work
  solved for OCR.
- **`GUObjectArray` has four layouts**, chosen by `Version::IsAtMost(4,7 / 4,10 / 4,19 / else)` (`UObjectGlobals.cpp`).
  This is the single best argument for the "ask the engine, never hardcode an offset" rule RX-4 learned the hard way.
- **Pattern scanning is the fallback that makes "unknown engine" plausible**: `deps/first/patternsleuth` (MIT, in-tree)
  finds `GUObjectArray`, `ProcessEvent` and `FName::AppendString` by signature, per engine version. That is a technique
  worth re-implementing for the custom-engine case.

## 4. What to copy from each tool, and what may not be touched

| Tool | Licence | Copy the **method** | Do not |
|---|---|---|---|
| XUnity.AutoTranslator | MIT | resolve targets **by name at runtime** rather than by offset; per-instance dedupe; the path as the classifier key | vendor the plugin or its Harmony/BepInEx dependency |
| UE4SS | MIT | object-graph enumeration with **per-version layouts**; the UFunction pointer-swap trick; a Live View that is itself a hook consumer; `patternsleuth` as the resolver | make UE4SS a dependency of our tap |
| Dumper-7 | **none (all rights reserved)** | *ideas read from the repo only*: what an SDK header kit buys a tap (typed getters instead of offsets) | copy any line of it; ship it; treat its absence of licence as permission |
| BepInEx / Harmony / MinHook | LGPL / MIT | MinHook already vendored unmodified (BSD-2), which is the sanctioned form | re-introduce BepInEx |

## 5. What "universal" should mean in our tool

One process, one sink, **one text-provider interface** — the same shape the app already uses for OCR and MT
(`IOcrEngine` / `ITranslator`, D-16):

```
  core (engine-agnostic)          provider (one per family)
  ---------------------           ---------------------------
  inject / attach                 unity.mono      il2cpp
  engine detect  ---------------> unreal
  main-thread hop                 custom.patterns
  dedupe + path walk
  JSONL sink, diagnostics apart
```

Rules that fall out of what has been measured:

1. **No offsets in the core.** Every family has at least one layout that varies by version (Unreal's four
   `GUObjectArray`s, IL2CPP's array-data offset). Resolve by export, by name, or by pattern — never by a constant.
2. **Poll first, hook second.** Polling won on Mono (RX-5) because it needs no runtime cooperation, survives a missing
   hook target, and has no per-overload work. Hooking wins only where precision matters. **Unreal then proved it a second
   time, and more bluntly:** the same tap polled and hooked side by side, and across 18 seconds of subtitles the poll
   produced every line while the hook produced zero (`RX-6`). The hook only ever fired on Blueprint-set menu strings,
   which the poll had already reported. *Two engines, one answer: the poll is the mechanism, the hook is an optimisation
   that has not yet earned its place.*
3. **One sink, and diagnostics never share it.** Proven the hard way in the browser work.
4. **The provider may not leak into the core**, exactly like engines may not leak into the app (D-16). That is also what
   keeps the licences clean: a provider is our code reading a documented mechanism, not a wrapped third-party library.
5. **Classification belongs to the core, not the provider — and `RX-6` is why.** The ladder that separates captions from
   screen furniture (visibility, name filter, two-widget pairing, temporal promotion) took six runs to get right, needed
   nothing engine-specific at any point, and is the single most valuable thing this research produced. Left inside a
   provider it has to be rewritten per engine and can only be tested by playing a game; moved into the core it is one
   implementation, unit-testable against recorded sessions. So the provider's contract is deliberately **dumb**: emit
   every visible text with its panel and widget name, classify nothing. The split is at the wire, not at the language.

## 6. Owner decisions this raises

1. **Scope order.** Unity (proven) → Unreal (mechanism known, **and Last Train Home is now installed**: 21.46 GB,
   `Train\Binaries\Win64\Train-Win64-Shipping.exe`, `Engine\` and `Content\Paks\` present, **no EasyAntiCheat or
   BattlEye anywhere in the tree**) → custom (needs a target and `RX-7`). Confirm that order, or swap the last two.
2. **What the tool is for.** Research only, like everything on `research/game-backbuffer`, or a future *companion* to the
   app? `D-07` already forbids injection inside the shipped app, so a product use needs its own decision row first. The
   owner is taking this to the PM; the policy basis is written up in `NOTES-STORE-POLICY.md`.
3. **How far "custom" goes — ANSWERED by the owner, 2026-11-05:** *"Any game that are not unity or unreal. As always OCR
   be the default & last effort."* So the tool claims **three families** and nothing more ambitious:
   - **Unity** (Mono + IL2CPP) — proven.
   - **Unreal** (UE4/UE5) — proven on Last Train Home, 2026-11-06: dialogue text via widget polling.
   - **Everything else** — best effort through generic text APIs and pattern scanning (`RX-7`), with **OCR as the default
     and the final fallback**. That is not a promise of "any game"; it is "we try the cheap generic route, and the screen
     path always works". The scope line to repeat to anyone: *the tap is an optimisation over OCR, never a requirement.*

## 7. Owed experiments

| # | Needs | Question | Cost |
|---|---|---|---|
| E1 | an Unreal game | Does a `SetText` `UFunction` hook fire on the game's dialogue? (Expected **no** if it sets text from C++ — then poll `GetText()` per frame and compare.) | 1–2 h once installed |

**E1 — ANSWERED 2026-11-06, on Last Train Home: no, it does not, and the poll does. See §3 for the counts.**
| E2 | any Unreal game + Dumper-7 | What does the generated SDK buy us over pattern scanning: typed getters, or just offsets we must not hardcode? | 1 h |
| E3 | a custom-engine target | Do the GDI text APIs cover it, or is it engine-specific/extraction? | `RX-7` |

**E3 — ANSWERED AS FAR AS THIS BRANCH'S EVIDENCE GOES, 2026-11-20, and the answer is "it depends on how the engine
draws".** The GDI hook covers engines that draw whole sentences through GDI (visual novels, older RPGs) and fires zero
times on Unity or Unreal. Control (Northlight) needed engine-specific work and its probe stopped before a subtitle was
ever read. `NOTES-UNIVERSAL.md` (RX-16) is the memo: only OCR reaches every engine, so the tap stays an optimisation and
never a promise.

**E1 is the only one that changes a design decision**, and it is now **done**: the Unreal provider polls widgets, and the
`UFunction` hook is recorded as a dead end for subtitles (`RX-6`). What that costs per tick is the next thing worth
knowing, and it is `E1b` in `PLAN.md`.
