# Attributions: third-party code and references

The tool reads, adapts and sometimes copies permissive-licence code, so this file records what and where.

**Status 2026-11-02 (when the research began):** no third-party code had been copied yet. Everything built then
(`endpoint.ps1`, `install.ps1`) downloaded and ran upstream binaries as-is. Rows marked "read only" are sources we
studied and intend to re-implement, not code we took.

## Permissive, may be adapted with a row here

| component | version / commit | licence | how it is used | code copied |
|---|---|---|---|---|
| XUnity.AutoTranslator | v5.6.3.1 (`08324a5`) | MIT | read only for RX-1: hook protocol (`HookingHelper.PatchType`), `UnityTypes.FindType`, `ComponentExtensions.GetText`/`GetPath`, `DefaultTextComponentManipulator` | none yet |
| HarmonyX / Harmony 2 | as bundled with BepInEx 5.4.23.6 | MIT | the hooking mechanism XUnity calls by reflection; planned for RX-2 | none yet |
| BepInEx | 5.4.23.6 (Mono) / 6 BE #704 (IL2CPP) | LGPL-2.1 | runtime that loads the RX-2 plugin; its doorstop `winhttp.dll` proxy is the thing RX-5 replaces | none yet |
| MonoMod.RuntimeDetour | as bundled with XUnity | MIT | XUnity's detour fallback (`MM_Detour`); candidate for RX-5 | none yet |
| MinHook | 1.3.4 (`<MinHook checkout>`, TsudaKageyu) | BSD-2-Clause | **vendored** at `loader/third_party/minhook/` (src + include + LICENSE.txt + AUTHORS.txt, unmodified): native detour on an IL2CPP method pointer for the frame hook RX-4 needs | yes, unmodified upstream sources |
| RE-UE4SS | — | MIT | RX-6, the Unreal track | none yet |
| REA | `<work folder>` | MIT | inspection only: `.NET` module on `Assembly-CSharp.dll`, `il2cpp` module on `global-metadata.dat` | none yet |
| Frida | via REA's `frida` module | wxWindows / LGPL-2.1 with a permissive linking exception | RX-7 prototyping | none yet |
| UnrealLocres, repak | — | MIT | string tables as ground truth, not live text | none yet |

## Never copy, read for ideas only (GPL-3.0)

| component | why it is here |
|---|---|
| Textractor | GPL-3.0; its ~300 per-engine hook codes are the reference for "which API does engine X use" |
| LunaHook / LunaTranslator | GPL-3.0; same reason |
| FModel | GPL-3.0; `.pak`/`.locres` layout notes only |
| Click-n-Translate, GameStringer (GPL parts) | GPL-3.0; never copy |

## Downloaded at run time by our own scripts

`install.ps1` fetches, pinned and checksum-printed, into `%TEMP%` and extracts into the game folder:

- BepInEx 5.4.23.6 — `https://github.com/BepInEx/BepInEx/releases/download/v5.4.23.6/BepInEx_win_x64_5.4.23.6.zip`
- BepInEx 6.0.0-be.704 — `https://builds.bepinex.dev/projects/bepinex_be/704/BepInEx-Unity.IL2CPP-win-x64-6.0.0-be.704%2B6b38cee.zip`
- XUnity.AutoTranslator 5.6.3.1 — `https://github.com/bbepis/XUnity.AutoTranslator/releases/download/v5.6.3.1/…`

Their licences travel inside those archives; the third-party licence texts the app itself ships are in
`Licenses/` at the repo root, and the app's own `ATTRIBUTIONS.md` is separate from this research log.
