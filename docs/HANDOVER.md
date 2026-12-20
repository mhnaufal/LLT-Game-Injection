# Handover: the game text tap research (for the next agent)

> Historical handover note, written during the research phase. Branch names, `src/` paths and "the app" in it refer
> to that time; the tool now lives in this repository on its own.

You are picking up `PLAN.md` in this folder. Read **this file first, then `PLAN.md`, then `RESEARCH.md`**. Take your time:
thoroughness matters more than speed here, and spending tokens on reading source is expected.

## What this is and is not

- **Goal:** get the exact transcript text of a running single-player game, before it becomes pixels. Capture only; the app
  already translates.
- **Branch:** `research/game-backbuffer`. Work only under `research/`. Never touch `src/`, `MainWindow*`, the `.sln`, or
  `docs/ARCHITECTURE.md` **on this branch** — the app-side change lands on `main` behind its own D-xx row.
- **Merge path, decided by the owner 2026-11-15** (this replaces the older "never merges" rule): the tap becomes an
  **optional** text source in the WinUI app, and **OCR stays the number one extractor**. The injector and everything added
  to a game folder never go inside the MSIX package — Q-10's separate companion still holds. Phase-2 tasks: `PLAN.md` §6.
- **Done** for each task = a number, a verdict, and a dated section appended to `README.md` (what ran, the exact command,
  the output, what failed). Commit after each task: `research: RX-n <what was learned>`, staging files **by path** (never
  `git add -A`), message ending with your own co-author line.

## Hard rules (do not break, do not argue)

1. **Single-player, offline, owner-owned games only.** Rogue Trader (Mono) is approved and installed. Last Train Home
   (Unreal 4) is approved. **Never** inject into or install anything in: GWENT, Yu-Gi-Oh! Master Duel, Crab Game,
   Helldivers, Stormgate, Concord, SUPERVIVE, Byte Wars, or anything online or with anti-cheat. If unsure, ask the owner.
2. **Read-only.** Capture text. Never write game memory, never patch files on disk beyond adding the mod loader to the
   game folder, never bypass DRM, licence or anti-cheat.
3. **Licences.** XUnity, Harmony, UE4SS, MinHook, BepInEx: MIT/BSD/LGPL — reading and adapting is fine, record any copied
   code in `ATTRIBUTIONS.md`. **Textractor, LunaHook/LunaTranslator, FModel are GPL: read for ideas, copy
   no code.**
4. **Privacy.** Transcripts stay on this machine (`Documents\`). Never paste game text into a web search or an issue.
5. **Ask before** anything that changes the owner's machine outside the repo and the approved game folders (installing
   SDKs system-wide, registry edits, downloads of executables you have not named to the owner).
6. **Stop and write `[!]` in `README.md`** after two failed attempts at the same step, with what failed. Do not guess.

## Machine facts (M-B, `Naufal-Pratama-AB`)

- Windows 11, **Windows PowerShell 5.1 only (no `pwsh`)**. Git Bash also available. Run `.ps1` with
  `powershell -NoProfile -ExecutionPolicy Bypass -File <script>`.
- VS 2022 **Professional** (`C:\Program Files\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe`).
  .NET SDK present (check `dotnet --list-sdks`); BepInEx 5 plugins target **netstandard2.0 / net35-net472**.
- **Rogue Trader:** `<example game folder> 40,000 Rogue Trader\` (GOG), `WH40KRT.exe`, Unity **6000.0.64**, **Mono**
  (`MonoBleedingEdge\`, no `GameAssembly.dll`). Managed code: `WH40KRT_Data\Managed\Assembly-CSharp.dll` and `Code.dll`
  et al. Unity log: `%USERPROFILE%\AppData\LocalLow\Owlcat Games\Warhammer 40000 Rogue Trader\Player.log`.
- BepInEx 5.4.23.6 + XUnity 5.6.3.1 are **currently installed** in that folder (from `install.ps1`). For RX-2 you will
  want XUnity **disabled** so two taps do not fight: move `BepInEx\plugins\XUnity.AutoTranslator` out, or run
  `install.ps1 -GameDir <dir> -Uninstall` and reinstall BepInEx alone.
- **Last Train Home:** `D:\SteamLibrary\steamapps\common\LastTrainHome\` (UE4). The **game** executable is
  `Train\Binaries\Win64\Train-Win64-Shipping.exe`; `Train.exe` at the root is only the launcher, so probing it refuses
  (correctly) with `-Shipping.exe: no`. `Engine\` sits at the root, three levels above the game exe.
- **Slime Rancher 2:** `<example game folder>\` (Epic), `SlimeRancher2.exe`, Unity **6000.0.73** **IL2CPP**
  (`GameAssembly.dll`, no `Managed\`), no anti-cheat. This is the game RX-4 used. It is **not** a UE5 game.
- **Still Wakes the Deep (UE5):** installed on M-A at `<game folder>` (Epic). The Shipping exe is
  `Habitat\Binaries\Win64\Habitat-Win64-Shipping.exe`, `Engine\` sits at the root, and the content is IoStore
  (`Habitat-Windows.utoc/.ucas`). No anti-cheat. UE4SS 4.0.0 loaded into it on 2026-12-06 and reported
  **UE 5.4 Shipping**: see `ue5/UE4SS-5.4-2026-12-06.txt` and README RX-15 M10a. Nothing was installed in the M-B Steam
  folder, which never received the game.
- XUnity source: `<XUnity checkout>` (v5.6.3.1; moved from `<work folder>` on 2026-11-04). REA: `<work folder>` (MCP server; modules `dotnet`,
  `il2cpp`, `frida`, `ghidra`, `windows`, `process` …; read its `README.md` and `docs/` to run it).
- Existing branch tools: **there is no game injector on this branch.** `research/text-tap/injector/` does not exist and
  `tt-inject.exe` / `minhook-hook.cpp` / `tap-probe.cpp` are not tracked on any branch (`main`, `research/game-backbuffer`,
  `research/text-tap`) nor present on disk — they are only described in `research/text-tap/README.md`, so treat that
  tooling as gone and RX-5 as from scratch. What does exist: `research/text-tap/native/build.ps1` →
  `out\llt-tap-host.exe`, a **browser native-messaging host** (CDP route), unrelated to games; and
  `endpoint.ps1` (the receiver), which RX-2 reuses as-is.
- Licence log for anything adapted from MIT/BSD code: `ATTRIBUTIONS.md`.

## Machine facts (M-A, `LENOVO`, 2026-12-06)

The research above ran on M-B. This is the second machine, and these are the facts that differ.

- Windows 11, **PowerShell 5.1 only (no `pwsh`)**. VS 2022 **Community**
  (`C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe`).
- `core/build.ps1` works unchanged, because it finds VS through `vswhere`. Measured 2026-12-06:
  **65 / 96 / 89 checks, 0 failures**.
- **Still Wakes the Deep is installed:** `<game folder>` (Epic install, `.egstore` manifest).
  The layout is the shape the adapter looks for: `StillWakesTheDeep.exe` (launcher, 347 KB) at the root,
  `Habitat\Binaries\Win64\Habitat-Win64-Shipping.exe` (169 MB), and `Engine\` at the root.
  The game's content is IoStore: `Habitat\Content\Paks\Habitat-Windows.utoc` and `.ucas`, whose TOC header
  carries version **6**. There is **no anti-cheat** binary anywhere in the install.
- **The Shipping executable carries no version resource.** `ProductVersion` is empty, and the file holds no
  `++UE5+Release-x.y` marker in ASCII or in UTF-16. `ProcessImageWin32::ProductVersion` therefore answers
  empty, and `TapAdapter` **refuses** the game. That is RX-15's rule working (refused, never misread), not a defect.
- **The game has never run on this machine** (no `Q:\...\Habitat\Saved`, no `%LOCALAPPDATA%\Habitat`), so no engine
  log exists yet. The engine log is the cheap version source that is not a guess: it prints
  `LogInit: Engine Version: 5.x.y-...` and `Build: ++UE5+Release-5.x`.
- Tools the owner points at: `the UE4SS release`, `the UE4SS 4.0.0 release`,
  `UVTD` (UnrealVersionedTypeDump) and `the XUnity.AutoTranslator checkout`.

## Traps already paid for (do not rediscover them)

- **The game must be fully restarted** for BepInEx to load. Check `Get-Process WH40KRT | select Id,StartTime` against the
  time you installed; a "restart" that keeps the same PID loaded nothing. Two instances can end up running — close one.
- `BepInEx\LogOutput.log` existing = BepInEx loaded. Absent = it never ran (the game was not restarted, or the proxy
  `winhttp.dll` did not load: check the process modules for `<game>\WINHTTP.dll`).
- **XUnity caches:** it never re-requests a line already in `BepInEx\Translation\<lang>\Text\_AutoGeneratedTranslations.txt`.
  Clear it before any rerun.
- **`UE4SS.dll` is loaded inside the running Last Train Home** (2026-11-19, from `adapterprobe -v`): the proxy is
  `Train\Binaries\Win64\dwmapi.dll` and the mod system is `ue4ss\UE4SS.dll`. **Disable it before any RX-11 M9 / RX-12
  capture** — our shim and UE4SS would both walk `GUObjectArray`, so the numbers would describe the pair rather than
  us, and the Lua tap may still be writing its own lines.
- **The text is read through the engine now (M10c, 2026-11-20).** Reading a string out of the `FText` gave the designer's
  placeholder (`Primary title` while the widget drew `第1章`). `FText` resolves through `ITextData`, and
  **`ITextData::GetDisplayString` is vtable slot 2 on 4.27** — measured from UE4SS's generated map at
  `<UE4SS deps>\first\Unreal\generated_include\FunctionBodies\4_27_VTableOffsets_ITextData_FunctionBody.cpp`,
  with the signature in their `ITextData.hpp` (`const FString& GetDisplayString() const`, so `rcx` = this, `rax` = &FString).
  Same capture class: 0 CJK before, **66 CJK events after**. The `+0x28` read is only the fallback now; do not "fix" this
  by hunting offsets again.
- **The watch list used to be five widgets (fixed).** `IsTextWidgetNameInteresting` admitted a widget only when its name
  contained `subtitle` or `speaker` — 5 of 862 — which was the shim classifying, forbidden by WIRE.md §1. Every non-CDO
  text widget is watched now, which took one credits screen from 5 wire events to 764.
- **`HandleRichText=False`** gives whole lines; `True` splits sentences at glossary links (`machine spirits`, `cogitator`).
- Lines arrive **tagged** (`<color>`, `<link>`, `<indent>`, `<alpha>`) and the **dialogue history panel re-sets every line**
  with an extra wrapper → strip tags, collapse whitespace, dedupe on the plain text (`endpoint.ps1` does this).
- Setter hooks see **everything**: UI labels, item names, and developer placeholders that never render (`Bark text…`,
  `Hint text…`, `Test object name`). Classifying is the real work (RX-3).
- The endpoint's console shows `?????` for non-Latin text — that is the console code page; the file is correct UTF-8.
- A background `endpoint.ps1` looks "stuck waiting for input" to tools; it is a server waiting for connections.

## Where to start (phase 2; RX-12 next, RX-11 M9 still open)

**RX-14 is done** (2026-11-19): `core/TapAdapter.h` + `core/AdapterProbe.cpp` decide which tap claims a process, and all
three installed games are recognised while a non-game is refused with one line. `WIRE.md` §6 is the contract, and the
README section records the two defects the real installs found — read it before touching the probe.

**RX-13 is built** (2026-11-20): `WIRE.md` §7 is the transport contract, `core/tapdriver.exe` owns
`\\.\pipe\llt-game-tap` and drives attach/re-attach, `core/TapDriver.cpp` holds the decisions (89 checks) and
`core/WirePipe.h` is the sink both taps use. The pipe equality is measured on both engines, and **RX-13 is fully verified
on Last Train Home**: the intro's captions came through the pipe (6 `LINE`s per session), and the saved capture holds two
sessions -- the game restarted and the receiver kept listening, which is the re-attach. Run it with `--save <file>` --
the tap writes no capture file while a receiver listens, so `--save` (one file per session) is where RX-12's capture now
comes from.

**RX-16 is answered** (2026-11-20): `NOTES-UNIVERSAL.md` is the memo. Only OCR reaches every engine. Claim the three
adapters that exist, keep OCR as the answer to everything else, and treat a custom-engine tap as a per-title project.
Nothing on the list can advance further without a game run, so that run is the next step.

Two gates are still open and both need a **game running**:

- **RX-11 M9**: capture a real intro dialogue with `shim-unreal`, replay it through `core/`, compare the `LINE`s against
  the Lua tap's log. This is what closes RX-11.
- **RX-12**: the transcript scored against a hand-labelled capture, one per engine (`shim-unreal` on Last Train Home,
  `tap` on Rogue Trader, and optionally `LltTap.Il2Cpp.dll` on Slime Rancher 2, whose dialogue scene RX-4 never saw).

After those, `PLAN.md` §6 reads **RX-16** (what "universal" can honestly mean) → **RX-15** when a UE5 title exists →
**RX-17** (app integration, after the D-xx). **RX-15 is still blocked**: `D:\SteamLibrary\steamapps\common\Still Wakes the
Deep` was an **empty folder** when it was checked again on 2026-11-20.

**RX-1 finished 2026-11-02** — `README.md` §"RX-1" has the call graph, the keep-list (6 files + `Il2CppUtilities`), the
28-hook inventory and the file:line for every fact we need. Do not re-read XUnity end to end; read that section and the
six files it names.

Owner decisions that shape RX-2 (2026-11-02, also in `PLAN.md` §4): scope is **Mono then IL2CPP**; **a BepInEx plugin of
our own first**, own loader after; output is **JSONL on `127.0.0.1:7070`**, research only. So RX-2 is a BepInEx 5 plugin
with our own five hook types — not a copy of XUnity's 28 — and it must not carry any translation code.

1. `src\XUnity.AutoTranslator.Plugin.Core\AutoTranslationPlugin.cs:765` `Hook_TextChanged` — every hook ends here; the
   commented `//XuaLogger.AutoTranslator.Warn( ui.GetText( info ) );` is the capture point.
2. `src\XUnity.AutoTranslator.Plugin.Core\Hooks\` — `UGUIHooks.cs`, `TextMeshProHooks.cs` first; see how `Prepare` /
   `TargetMethod` resolve by name (`AccessToolsShim`, `UnityTypes`).
3. `src\XUnity.Common\Utilities\HookingHelper.cs` — Harmony-by-reflection and the detour fallback.
4. `src\XUnity.AutoTranslator.Plugin.Core\Extensions\ComponentExtensions.cs` — `GetText`, `IsKnownTextType`,
   `IsComponentActive`, and `GetPath` at `:618`.

For RX-2, keep the plugin **tiny**: one C# file, BepInEx 5 `BaseUnityPlugin`, `HarmonyX` postfixes on `UnityEngine.UI.Text`
`set_text` and `TMPro.TMP_Text` `set_text` / `SetText(string,bool)`, resolved by name (do not reference TMP at compile time),
and per call send `time | componentType | gameObject path (walk transform.parent) | text` to the endpoint (extend
`endpoint.ps1` to accept those fields, or use a new port). The **gameObject path is the key output**: it is what RX-3
classifies on.

## Reporting back to the owner

The owner (Naufal) reads `README.md`. Each dated section: what was tried, exact command, real output (trimmed), numbers,
verdict, next step. Say plainly what failed and what was not verified. Use English in files even if the owner writes in
Indonesian.
