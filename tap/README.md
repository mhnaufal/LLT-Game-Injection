# RX-2: our own text tap

A BepInEx 5 plugin that does **capture only**: seven hooks, one reflective read, one JSON line per text change. No
translation, no `SetText` back, no cache, no endpoints, no font or resize work. RX-1 (`../README.md`) is the spec; this
is 4 source files and a **14 KB DLL**, against BepInEx + XUnity's ~15 MB and ~70 files.

| file | what it does |
|---|---|
| `TextTapPlugin.cs` | `BaseUnityPlugin`; starts the writer, installs hooks, retries once a second while TMP is unloaded |
| `Patches.cs` | the 7 hooks RX-1 kept: `ugui.text`, `ugui.onenable`, `tmp.text`, `tmp.settext`, `tmpugui.text`, `tmpmesh.text`, `tmp.onenable` |
| `Tap.cs` | cached `text` read, `transform.parent` path, per-component dedupe, JSONL writer (TCP + file mirror) |
| `build.ps1` | fills `refs\` from the game's `BepInEx\core` and `<Game>_Data\Managed`, then `dotnet build` |
| `tap-endpoint.ps1` | optional receiver: JSONL in, readable transcript out |

## Build and deploy

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tap\build.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File tap\build.ps1 -Deploy
```

`-Deploy` copies the single DLL to `<game>\BepInEx\plugins\LltTextTap\`. Nothing else is written to the game folder.

## Run

```powershell
# terminal A, optional but gives the readable transcript live
powershell -NoProfile -ExecutionPolicy Bypass -File tap\tap-endpoint.ps1
# then start the game and play a dialogue scene
Get-Content "$env:USERPROFILE\Documents\llt-tap.jsonl" -Tail 20
```

The tap mirrors every line to `Documents\llt-tap.jsonl` whether or not the receiver is running, so a run with no
terminal A still yields data. It listens on **7071**, not XUnity's 7070, so the two taps can coexist if needed.

**Disable XUnity for any comparison run:** rename `<game>\BepInEx\plugins\XUnity.AutoTranslator` to
`XUnity.AutoTranslator.off`. Two taps produce two transcripts and neither is clean.

## What one line looks like

```json
{"t":1762070400123,"hook":"tmp.text","type":"TMPro.TextMeshProUGUI","path":"/Canvas/DialogWindow/Text","text":"The cogitator's vid-screen ..."}
```

`t` is Unix ms (UTC), `path` is the `transform.parent` walk that RX-3 classifies on, and `text` is verbatim — TMP
markup intact, because stripping tags is the consumer's job (`tap-endpoint.ps1` and `endpoint.ps1` both do it).

## Verification for RX-2

- `BepInEx\LogOutput.log` must contain `[llt-tap] hooked …` for each of the seven, and `hooks bound: …` without
  `(pending)`. A `(pending)` label means that type/overload was not in the game at the time — expected for UGUI in a
  TMP-only title.
- Compare against the XUnity transcript for the same scene (`README.md` §Measured): same lines, in the same order, with
  the path added. Any line XUnity got and we did not is a hook we are missing.

## Not done here

- **IL2CPP** (RX-4): same design, but the plugin needs BepInEx 6 + Il2CppInterop and `il2cpp_class_get_method_from_name`
  for the method pointers (`../README.md` §RX-1.3).
- **No loader of our own yet** (RX-5): this still rides BepInEx's doorstop. That is the step that removes BepInEx.
