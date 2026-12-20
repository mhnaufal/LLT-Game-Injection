# The game tap companion

The companion reads a game's own text and sends each caption to Live Local Translator. It is **separate software**:
the app never installs it and it does not ship inside the app's package. You download it and run it by hand.

## What it is made of

| File | Role |
| --- | --- |
| `tapdriver.exe` | attaches to a game, reads the tap's pipe, classifies lines, publishes verdicts to the app |
| `llt-inject.exe` | loads the tap DLL into the game process |
| `LltUnrealShim.dll` | the tap for Unreal 4.27 and 5.4 |
| `LltTap.Native.dll`, `LltTap.Il2Cpp.dll` | the taps for Unity Mono and Unity IL2CPP |

`tapdriver.exe` alone does nothing. It needs the injector and at least one tap DLL.

## Install by hand

1. Download the release archive and unpack it to a folder the user owns, for example `Documents\LltCompanion`.
2. Run `tapdriver.exe --check`. Every line must say `exists`, and the exit code must be 0.
3. Start the game.
4. Run `tapdriver.exe <game process name>`. The tool finds the tap DLL, injects it, and starts publishing.

The app does not know the folder, does not read it, and does not need it. The two programs meet on a named pipe.

## `--check`

`--check` answers one question: can this build attach to anything? It prints the version first, then one line per tap and
one for the injector.

```
version       0.1.0  contract 1
unity.mono    ...\LltTap.Native.dll  MISSING
unity.il2cpp  ...\LltTap.Il2Cpp.dll  MISSING
unreal        ...\LltUnrealShim.dll  exists
injector      ...\llt-inject.exe  exists
```

Exit code 0 means every file exists. Exit code 1 means at least one is missing, and the line says which. A release
archive ships every tap it claims, so `MISSING` on a downloaded release is a download problem, not a game problem.

## The version pin

The app cannot ask the companion anything: the pipe is one-way. So the companion speaks first. Before its first verdict
it sends one handshake line:

```json
{"v":1,"kind":"hello","tool":"tapdriver","version":"0.1.0","contract":1}
```

The app reads `contract`, compares it with its own copy, and logs both:

```
game tap: companion version 0.1.0, contract 1 (this app speaks 1)
```

When the two numbers differ, the app says so in the status line and keeps working: it already ignores any verdict kind it
does not know, so a newer companion is a warning, not a failure. `tapdriver.exe --check` prints the same two numbers, so a
support answer and a bug report start from the same place.

The contract number is the number of the verdict protocol, not the number of the program. It changes only when a verdict's
meaning changes.

## What the companion does not do

- **No installer.** No MSI, no MSIX, no service, no scheduled task. One folder, run by hand.
- **No update check.** The companion never asks the network for anything. Measured 2026-12-08: no `winhttp`,
  `InternetOpen`, `URLDownloadToFile`, socket or curl call exists in `core`, `shim-unreal` or `loader`.
- **No telemetry.** It writes one log file and a capture file if asked.
- **No self-install into a game.** The user starts the game and names the process, or passes the pid.

## Antivirus, and the one thing still missing: a signature

The binaries are unsigned today. Measured on 2026-11-22: `llt-inject.exe` vanished from disk between two runs on the
owner's machine, and the three DLLs beside it stayed. The driver then answered `cannot run ... (5)` and then `(2)`,
access denied and then not found, until `loader/build.ps1` rebuilt the file. A user who downloads an unsigned injector
will meet the same thing, and most of them will not have a build script.

What a release needs, in order:

1. **Sign the four binaries** with an OV or EV code-signing certificate. This is an owner purchase; it cannot be done in
   the repository.
2. **Submit each release to Microsoft for false-positive review.** This is free and it fixes Defender for the build that
   is submitted.
3. Document a folder exclusion as the last resort, and only for the folder the user unpacked into.

Until step 1 happens the companion is a development tool for a machine that already trusts it. That is the honest status,
and it is why this tool is marked experimental.

## Reporting a problem

Include:

- the `tapdriver.exe --check` output, which carries the version and the contract;
- the game, its engine, and its build if it is an Unreal game;
- the log line the app wrote when the companion connected, or the absence of one.
