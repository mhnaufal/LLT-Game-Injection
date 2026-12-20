# The wire: what a tap shim emits, and what the core answers

**RX-9.** This is the contract between the two halves of the tool. It exists because `RX-6` proved the two hard jobs belong
to different layers: *reading visible text* is per-engine and unavoidable, *deciding what is a caption* is universal and
was measured over six runs. The shim does the first and only the first.

Version `v = 1`. Changing a field name or its meaning is a breaking change: bump `v`, and both shims and the core move
together.

---

## 1. Raw events — shim to core

One JSON object per line, UTF-8, no BOM, `\n`-terminated.

```json
{"v":1,"kind":"raw","seq":41,"tick":7,"t":1234,"engine":"unreal","panel":"LabelBox","widget":"SpeakerNameLabel","text":"Speaker Name"}
{"v":1,"kind":"raw","seq":42,"tick":7,"t":1235,"engine":"unreal","panel":"LabelBox","widget":"SubtitleLabel","text":"Caption text goes here ..."}
```

| Field | Type | Meaning |
|---|---|---|
| `v` | int | contract version, `1` |
| `kind` | string | `"raw"` — anything else is a contract violation and must be ignored, not guessed at |
| `seq` | int | monotonically increasing within a session, starting at 1. Ordering is the only thing it guarantees |
| `tick` | int | poll-tick id. **Every event with the same `tick` was observed at the same instant** |
| `t` | int | milliseconds since session start, monotonic, not wall clock |
| `engine` | string | `unity.mono`, `unity.il2cpp`, `unreal`, `custom` |
| `panel` | string | the containing panel's identity, engine-native, stable for the session |
| `widget` | string | the widget's own name within that panel |
| `text` | string | exactly what was read: **no trimming, no newline replacement beyond JSON escaping, no normalisation** |

### What the shim MAY do

- Enumerate text-bearing widgets and read their text.
- Skip widgets that are not visible.
- Skip a text it has already reported unchanged for that widget (**suppression**, not classification: it is a cache, not a
  judgement).

### What the shim MUST NOT do

- **Classify.** No speaker detection, no "this looks like a caption", no pairing, no promotion. All of it is the core's,
  and a shim that helps is a shim that has to be re-tested per engine.
- **Normalise text.** If the game emits a leading space, the core sees the leading space. `RX-6`'s logs show `Label`
  values padded with spaces and that padding is evidence.
- **Write lifecycle markers on this channel.** `# host started`, `=== warm ===`, heartbeats: those go on the diagnostics
  channel (§3). This is the `# host started` bug from the browser work, promoted to a rule.
- **Emit an empty `text`.** Nothing to say is the absence of an event, not an event saying nothing.

### Why `tick` and not just `t`

Because the shim's iteration order is its object-cache order, which carries no meaning — the same lesson as the rejected
`RX-6` pairings: the speaker plate was visited *after* the caption it belonged to. A tick boundary is the only temporal
information that is trustworthy, so it is explicit in the wire.

**A push tap has no poll pass.** The IL2CPP tap hooks `set_text` instead of scanning, so its tick is a **50 ms window**
(`t / 50`). One frame's setter calls arrive microseconds apart, so a plate and its caption stay in one tick, and two
captions a second apart never share one. The guarantee is unchanged: same tick, same instant.

## 2. Verdict events — core to app

```json
{"v":1,"kind":"speaker","panel":"LabelBox","widget":"SpeakerNameLabel","text":"Speaker Name","seq":41}
{"v":1,"kind":"dialogue","panel":"LabelBox","speaker":"Speaker Name","tick":8}
{"v":1,"kind":"line","panel":"LabelBox","widget":"SubtitleLabel","speaker":"Speaker Name","text":"Caption text goes here ...","seq":42}
{"v":1,"kind":"text","panel":"HorizontalBox_1","widget":"SaveDistance","text":"39 km","seq":43}
```

| `kind` | Meaning | The app should |
|---|---|---|
| `speaker` | a name plate was recognised, standalone | record it as the panel's current speaker, not translate it alone |
| `dialogue` | this panel just became confirmed as a dialogue box | nothing; it is a confidence marker |
| `line` | a caption, with its speaker attached if one is known | **translate this** |
| `text` | visible text that is not a caption: menu labels, credits, HUD values | ignore, or show as diagnostics only |

`line` is the only kind the translator consumes. That is deliberate: the app's failure mode when a tap is wrong should be
silence, not sentence fragments from an options menu.

## 3. Diagnostics — a separate channel, always

Load, attach, scan, error and heartbeat events never travel on either channel above:

```json
{"v":1,"kind":"diag","level":"info","t":0,"msg":"shim attached, engine 4.27, 844 candidates"}
```

The browser add-on already learned this the expensive way. Same rule, no exceptions.

## 4. The classification ladder the core implements

Cheapest first; each rung removes a whole class of traffic the previous one could not.

| # | Signal | Removes | Where |
|---|---|---|---|
| 1 | visibility | everything preloaded but off-screen (96% of the traffic in `RX-6`) | shim |
| 2 | widget-name filter (`Debug`, `TxtText`, `UObjectName`, `FunctionName`) | the host tool's own debug UI | core |
| 3 | exactly two texts changed in one tick in one panel, exactly one of them short and unpunctuated | wide containers: options lists, inventory grids, credits *lists* | core |
| 4 | a second caption under an unchanged speaker | one-shot label/value rows: credits rows, save summary | core |

Rung 4 is the one that took the longest, and the reason it works is temporal, not structural: a credit row and a dialogue
box have the *same shape*, and differ only in whether they ever speak twice. **Nothing in a single tick can tell them
apart**, which is why the wire carries `tick` and why the core is stateful.

## 5. Where this is implemented

| Half | Location | State |
|---|---|---|
| Ladder + verdicts | `core/` (C++20, no dependencies) | **`RX-10`, this repo** |
| Adapters (`detect`) | `core/TapAdapter.*`, probe `core/AdapterProbe.cpp` | **`RX-14`** — see §6 |
| Receiver + driver (`attach`) | `core/tapdriver.exe` | **`RX-13`** — see §7 |
| Unreal shim | `shim-unreal/`, our own binary, no UE4SS in the loop (`RX-11`) | M0-M10c passed; a dialogue capture is open |
| Unity shim | `loader/LltTap.Native.dll` + `LltTap.Managed.dll` (`RX-5`) | emits §1 to the pipe or its capture file (`RX-13`) |
| Unity IL2CPP shim | `loader/out/LltTap.Il2Cpp.dll` (`RX-4`) | emits §1 to the pipe or its capture file (`RX-12`, 2026-11-20); setters work on Slime Rancher 2, its dialogue scene is uncaptured |
| Custom shim | none — `RX-16` decides whether one can honestly exist | not started |

The current Lua mod (`tap-ue4ss/Scripts/main.lua`) is the **reference implementation of the ladder**, not
of the wire: it classifies in-process because it predates this split. It is the thing `RX-10` ports and the thing `RX-11`
replaces.

## 6. Adapters — the `detect` half of `detect -> attach -> emit`

`core/TapAdapter.h`. The driver asks one question of a process image and gets either an adapter or a refusal:

```text
detect(image) -> Claimed(adapter) | NoClaim | Ambiguous | UnknownVersion | UnsupportedVersion
```

An adapter is data, not code: `id` (which must equal the `engine` value in §1), the binary that attaches, how it
attaches, the builds it has been verified against, what detection looks for, and the engine major it understands
(`0` = the claim ignores the version).

| `id` | attaches | understands |
|---|---|---|
| `unity.mono` | `loader/out/LltTap.Native.dll` (starts `LltTap.Managed.dll` in the game's own Mono) | any Unity Mono |
| `unity.il2cpp` | `loader/out/LltTap.Il2Cpp.dll` (native setters) | any Unity IL2CPP |
| `unreal` | `shim-unreal/out/LltUnrealShim.dll` | **4.27 Shipping only**; a UE5 build is refused until RX-15 |

### The rules

- `unity.mono`: `MonoBleedingEdge\` **and** `Managed\`, and **no** `GameAssembly.dll`. The last clause is what keeps a
  Mono game from also claiming the IL2CPP rule, so the two Unity rules cannot both fire.
- `unity.il2cpp`: `GameAssembly.dll`, loaded or on disk.
- `unreal`: the exe name ends `-Shipping.exe` **and** an `Engine\` folder is present.
- Names are compared **by path segment**, case-insensitively: any segment may name the marker. A last-segment rule misses
  `Engine\Binaries\Win64\`; a substring rule accepts `notes\Managed.txt`.

### The refusals are the point

- **`Ambiguous`** — two adapters claimed one image. Refused rather than "first match wins", because the registry grows
  (RX-15 adds a UE5 entry, RX-16 may add a custom one) and a table that resolves ties silently is a table that one day
  reads the wrong engine's memory.
- **`UnknownVersion` / `UnsupportedVersion`** — RX-15's rule applied to every family, not just Unreal: a layout that has
  not been proved is not guessed at. An Unreal image that states no version, or a major other than 4, is refused.
- Every refusal prints **one** line naming what was looked for and what each marker was. `RX-6`'s lesson in a different
  place: a failure that only says "no" is a failure the owner reports as a crash.

### What the probe measures, and one trap it found

`core/build/adapterprobe.exe <process|pid>` reads a live process; `-path <exe>` reads an install with no game running.
It is read-only: `PROCESS_QUERY_LIMITED_INFORMATION`, a module snapshot, the folder listing and the exe's version
resource. No injection, no allocation in another process.

Two facts measured on 2026-11-19 that the rules had to be built around:

1. **A Unreal Shipping exe is not beside its `Engine\` folder.** Last Train Home's game is
   `Train\Binaries\Win64\Train-Win64-Shipping.exe`, three levels below `LastTrainHome\Engine\`. The probe therefore
   walks up to the highest ancestor that still looks like a project root (an `Engine\` folder or a `*_Data\` folder) and
   judges from there; judging from the exe's own folder refuses every standard Unreal game.
2. **A marker list has to be built from markers.** Listing every file made one game's bundle folder contribute 5,000+
   entries, an arbitrary cap cut the list off before `Managed\`, and a Mono game the tool has run for weeks was refused.
   The probe now collects **directories** plus the two named marker files, and prints a line if it ever hits its cap,
   because a verdict reached on a truncated list is not a verdict.


## 7. Transport — a named pipe, and who is on each end

**RX-13.** Sections 1 to 3 say what is said. This section says where it is said.

| End | Who | Why this end |
|---|---|---|
| server | the receiver: `core/build/tapdriver.exe` | it must be up before the game starts |
| client | the tap inside the game: `shim-unreal/out/LltUnrealShim.dll`, `loader/out/LltTap.Native.dll` | it lives and dies with the game |

The app is **not** a second server on this pipe. It reads verdicts on a pipe of its own; see "The app's pipe" below.

- **Name:** `\\.\pipe\llt-game-tap`. One pipe carries all three kinds; `kind` says which one a line is.
- **Framing:** one JSON object per line, UTF-8, no BOM, `\n`-terminated, byte mode. This is the capture file's shape, so a
  capture is a pipe session with the socket swapped for a file.
- **Order:** the receiver creates the pipe and waits. A tap that finds no receiver writes its capture file instead. The
  pipe is preferred whenever it is listening. One sink at a time: the file exists so a session with no receiver still
  produces the capture RX-12 scores.
- **The game thread never waits on the receiver.** A tap writes with an overlapped write. If the write would wait, the tap
  cancels it, drops that line and counts the drop. The count goes on the diagnostics channel (§3). A slow reader costs
  lines; it never costs frames.
- **Reconnect:** a tap with no receiver asks again at most every 2 s. A restarted game is a new tap process, so it
  connects afresh; the driver does not have to inject anything twice into one process.
- **Receiving:** the receiver groups events by `tick` and releases a tick when the next tick arrives, or after 250 ms of
  silence. Live delivery is therefore never more than one tick behind. Ticks arrive in ascending order, so a capture
  replayed through the pipe must yield the same verdicts as the same capture read from the file. That equality is
  RX-13's verification.

### Why the receiver is the server

The browser tap proved this shape: `research/text-tap/native/host/llt-tap-host.cpp` writes and
`src/Browser/CaptionPipe.cpp` reads. A tap can attach at any moment, sometimes in the middle of a cutscene, and a server
that appeared later would miss the line already on screen. The receiver is the half the user starts first, so the
receiver owns the pipe.

### The app's pipe, and why it is a second one (RX-17c, D-45)

The receiver owns `\\.\pipe\llt-game-tap`, so it cannot serve another pipe with the same name and the app cannot serve
that one too: one pipe has one server. The verdicts therefore travel on a second pipe.

| End | Who | Why this end |
|---|---|---|
| client | `core/build/tapdriver.exe`, when it publishes a verdict | it is the only process that has a verdict |
| server | the app (`src/GameTap/GameTapPipe.cpp`) | the app is the half that must always be there |

- **Name:** `\\.\pipe\llt-game-lines`.
- **Payload:** one §2 verdict per line. UTF-8, `\n`-terminated, byte mode, and nothing else. Diagnostics stay on the
  channel in §3.
- **Every verdict is published, not only `line`.** A `text` or `speaker` verdict the app never sees looks the same as a
  tap that stopped working. The app counts each kind it does not act on.
- **Nothing waits.** The publisher uses the overlapped sink the taps already use: a write that would wait is cancelled,
  counted and lost. A stopped app costs verdicts, never a frame.
- **Default:** publishing is on, so the user's command stays `tapdriver.exe <game>`. `--no-publish` keeps the tool to
  stdout.
- **Measured end to end (2026-11-20):** a synthetic capture of four ticks through `--replay` produced **8 verdicts
  published, 0 dropped**, including one `line` with its panel's speaker. The same run with `--no-publish` published
  nothing.

### What the tap says when the pipe is not there

Nothing on the pipe, because there is no pipe. The tap writes its capture file and its diagnostics log exactly as before.
A missing driver is not an error in the game; it is a session that produced a file.
