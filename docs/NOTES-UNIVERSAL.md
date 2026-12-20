# Custom engines: what "universal" can honestly mean

**RX-16 memo.** 2026-11-20, M-B. No code, and no game needed. This note decides what the tool may *claim* about engines
that are neither Unity nor Unreal, using the numbers this branch already has. It is the input RX-17 needs before the app
grows a third Source entry.

The scope line it answers is the owner's, 2026-11-05: *"any game that is not unity or unreal. As always OCR be the
default & last effort."* That is a scope, not a promise. This memo states which part of it has evidence.

---

## 1. The three routes, side by side

| # | Route | Mechanism | Reaches | Cannot reach |
|---|---|---|---|---|
| a | **An adapter per engine** | Reverse one engine family: find its object graph or string store, read or hook it | Anything somebody has reverse-engineered, exactly | An engine nobody has opened; text built from the pack at draw time; anti-cheat titles (banned by rule) |
| b | **The OS-level paths** | UI Automation text, or our own OCR of the pixels | Anything visible on screen (OCR); anything the app or the OS already publishes to accessibility | Text that is not readable at the capture size; text replaced faster than a capture pass; UIA needs the game to publish it |
| c | **A shared text-API hook** | MinHook on `TextOut*`/`ExtTextOut*`/`DrawText*` | Engines that draw whole sentences through GDI | Unity and Unreal (glyph atlases): measured **zero** calls; most modern custom engines, which draw glyph runs through D3D |

Only (b) is universal. (a) and (c) are per-engine work with a population that shrinks as engines modernise. That is the
whole finding, and the rest of this memo is the evidence for it.

## 2. Route (a): an adapter per engine

**What is measured.**

- **Control (Northlight), 2026-10-23.** Injection worked on the first try (`CreateRemoteThread(LoadLibraryW)`, probe log
  written from inside `Control_DX12.exe`). UI text is **plain UTF-8 in the heap**: a scan for `Continue` found 5 hits, all
  in heap regions, none in a module. What the probe did **not** answer is "which line is on screen now": that needs a
  subtitle on screen during a text watch, and the watch was never run. The next step in that note was a hook on the writer
  of the string, "a day's work" **if** the strings appear at all.
- **Unreal 4.27, RX-11.** A family with a *documented* object graph still cost milestones **M0 to M10c** (M0–M10 plus
  two sub-milestones, spread over two weeks with owner game runs) and two hard defects before one Japanese line came out:
  the `FText` read gave the designer's placeholder (`Primary title` where the widget drew `第1章`), so the text had to be
  read through the engine's own `ITextData::GetDisplayString`; and a cutscene that destroyed widgets made the watch list
  hold dead pointers, which ended a session with UE's pure-virtual-func box. The result is a working tap **for 4.27
  Shipping only**. UE5 is refused until RX-15, because no UE5 title is installed.
- **Unity Mono, RX-5.** One managed assembly plus an injector, **two days as planned**, and it needed the game's own Mono.

**What that says about cost.** The cheap estimate in `PLAN.md` was one day per engine (RX-7). For a family with a
documented graph the real number is thirteen milestone labels and two defects. For a family **without** one, the first
step is not the tap; it is proving the text is readable at all, and Control's note stops exactly there.

**What route (a) cannot promise.** An engine whose strings live only in encrypted packs is not reachable by reading memory
at runtime unless the pack is decrypted first (Control ships per-language `.rmdp` packs). An engine that builds glyphs
directly is reachable only at its own string store, which is per-title work.

## 3. Route (b): the OS-level paths

### b1. UI Automation, two very different cases

| Case | What it gives | Evidence |
|---|---|---|
| the **game's own** accessibility tree (UE `ScreenReader`/`SlateScreenReader`, Unity 6 screen-reader API) | the exact text, no injection, no OCR — **if** the subtitle is a Slate/UMG widget and the player enabled the option | read in `research/text-tap/README.md` §"A game can expose its own subtitles"; the proposed `uia/probe-uia.ps1` test was **never run against a game** |
| **Windows Live Captions** (Windows 11 22H2+), read over UIA | any app's **audio**, transcribed on-device; one small window, one text element | mechanics measured for the browser case: a Firefox whole-tree walk costs **6.5 s**, a re-read **1.5–2 s**, a held element is frozen for **83,654 reads**, and a `NameProperty` handler received **0 events** — polling only. For Live Captions the tree is one window, so `LiveCaptions-Translator` (Apache-2.0) polls at **25 ms** |

The costs in the second row are why UIA is *not* a general route to a game's own text: a game's accessibility tree is a
large, changing tree, and UIA gives no push. It is a route to a *caption window*, which is small by construction.

Live Captions' price is not latency in the tree; it is ASR. Wording, punctuation and casing differ from the written line,
text lands about 1–2 s behind the audio, English is the reliable language, and the first run needs Windows' own consent
and a language-pack download.

### b2. Our own OCR, which is already the default

- **Cost, measured** (`docs/test-runs/2026-10-03-clickntranslate.md`): Windows OCR **29–64 ms** for a whole stage warm,
  **180 ms** cold, **2–35 ms** per call, and the app's 3–4 preprocessing variants stay under **65 ms**.
- **Budgets** (`docs/TESTING.md` §benchmarks): GPU p50 **≤ 300 ms**, CPU p50 **≤ 600 ms** for the whole pipeline.
- **Reach:** everything visible, including canvas/HUD text that no widget route sees. That is why it is the default and
  the last effort.
- **Missing number:** there is **no CER** of OCR against a tap on game footage. RX-8 owns that measurement and it has not
  run. So OCR's *quality* on game subtitles is unquantified in this folder, while its *cost* is measured.

## 4. Route (c): a shared text-API hook

**Measured 2026-10-31, `research/text-tap/README.md`.** MinHook DLL, four known strings, `gdi-target.exe` as the target:

```
TextOutW|LLT hook self-test: the train leaves at dawn.
ExtTextOutW|ExtTextOutW path reaches the hook.
DrawTextW|DrawTextW path reaches the hook too.
TextOutA|TextOutA path (ANSI) reaches the hook.
```

Two facts from that run decide what this route costs: `TextOutW` and `DrawTextW` call `ExtTextOutW` internally, so a
thread-local nesting counter is required or every line is logged twice (and an ANSI `DrawTextW` produces mojibake before
the font is set); and the ANSI entry points must be hooked too, because older engines call them.

**What it covers.** Engines that draw whole sentences through GDI: most visual novels and older RPGs. That is Textractor's
niche and it is a real one. It gives the exact sentence at **0 ms**, with no OCR error at all.

**What it does not cover.** Unity and Unreal fire **zero** of these calls — both rasterise glyphs from their own atlases,
which is why the same hook was worthless there. A modern custom engine that draws glyph runs through Direct3D is the same
shape. **DirectWrite was not measured here**: it draws laid-out runs, and whether a layout-level hook yields a sentence is
an open question, not a claim.

## 5. The cost of each route, on the numbers this branch owns

| Route | Measured | Estimated | Coverage it buys |
|---|---|---|---|
| GDI hook (c) | 1 hour spike, 4 APIs, self-test only | a day per engine to handle its wrappers and dedupe | VN/legacy engines that draw sentences with GDI |
| Unity Mono adapter (a) | two days as planned, 49/49 lines | — | Unity Mono games |
| Unity IL2CPP adapter (a) | works, menus only | per-build setter resolution | Unity IL2CPP games |
| Unreal adapter (a) | M0–M10c, 2 defects, **4.27 only** | UE5 needs RX-15's re-derivation | Unreal 4.27 Shipping |
| Custom adapter (a) | injection + "text is plain UTF-8 in the heap" (Control) | **unknown** until a subtitle is watched; RX-7's 1 day was never spent | one engine, after per-title RE |
| UI Automation (b) | tree cost 6.5 s / 1.5–2 s per re-read; no push | a probe per game | games that publish subtitles; the Live Captions window |
| OCR (b) | 29–64 ms per stage warm, 180 ms cold; ≤ 65 ms for a variant sweep | CER unknown (RX-8) | every engine, every game |

## 6. Recommendation

1. **Claim three families and no more:** `unity.mono`, `unity.il2cpp`, `unreal` (4.27 today; 5 after RX-15). That is what
   `core/TapAdapter.*` already says, and a refusal with evidence is the correct answer to everything else.
2. **"Everything else" is OCR.** Not a fourth adapter, not a promise. The screen path works on any engine, and it is the
   only route whose population does not shrink.
3. **Do not carry route (c) as a feature.** Keep the self-test and the table as evidence. Spend a day on it only for a
   **named** GDI title the owner is playing, and record the number then.
4. **A custom-engine tap is a per-title project, not a family.** If one is ever wanted, the first deliverable is the text
   watch Control's note never ran: does the line appear in memory while it is on screen? Anything else is guessing.
5. **For RX-17, the third Source entry must name its families.** "Game tap (experimental)" is honest only if the adapter
   table is what decides whether it is enabled, and an unclaimed process leaves OCR in place.
6. **If more reach is wanted, the honest channel is audio, not more injection.** Live Captions over UIA, or our own
   loopback ASR, is generic across custom engines; the price is ASR wording and 1–2 s of latency. That is T-40's ground
   and it needs its own decision, not a tap.

## 7. What this memo does not claim

- **No custom-engine game was probed end to end.** Control was probed for injection and for the shape of its strings only;
  the text watch, the hook, and any line of Control's dialogue were never captured.
- **DirectWrite was not measured.**
- **The game-accessibility UIA test was never run.** It is cheap and it is still the best unknown here: if one installed
  game publishes its subtitles, that is exact text with zero injection for the cost of a probe.
- **OCR quality on game text is unquantified** (RX-8 has not run), so "OCR is the fallback" is a statement about reach and
  cost, not yet about accuracy.
- **UE5 remains unproven** (RX-15 blocked: `Still Wakes the Deep` is an empty folder as of 2026-11-20).

Sources, all on this branch: `research/text-tap/README.md` (Control probe 2026-10-23, MinHook run 2026-10-31, UIA
mechanics, Live Captions route), `README.md` (RX-4, RX-5, RX-6, RX-11 M0–M10c, RX-14),
`NOTES-ENGINE-STRATEGIES.md` (§3 Unreal, §5 rules, §7 owed experiments),
`docs/test-runs/2026-10-03-clickntranslate.md` (OCR cost), `docs/TESTING.md` (budgets).
