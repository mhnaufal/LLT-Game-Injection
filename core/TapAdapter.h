// RX-14: one adapter contract for every engine family, so the driver never has to learn an engine's name.
//
// PLAN.md §6 asked for `detect -> attach -> emit` with the engine-specific part behind it. This header is the
// `detect` and the start of `attach`, as pure data: it takes a *description* of a process image and answers which
// adapter claims it -- or refuses, with the evidence, when the image cannot say.
//
// Nothing here calls Win32, opens a process or reads a byte of a game. The description is filled in by whichever half
// already has the handles (`loader/llt-inject.exe` for a Unity game, `shim-unreal/inject.ps1` for Unreal), which is
// what makes the rule testable on this machine with no game running -- and that is the whole reason RX-14 comes before
// RX-12's captures: a decide-step you can run in a second is cheaper to get right than one that needs a game.
//
// The refusal is the feature, not the error path. A tap that attaches to the wrong engine reads another process's
// memory looking for structures that are not there; the honest answer to an unreadable image is "here is what I looked
// for", because that is the line the owner can act on (install check, wrong game, a new build).
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace llt::tap
{
    // What the probe managed to see. Two name lists and not one, because "loaded" and "on disk" are different facts:
    // `GameAssembly.dll` is both, `MonoBleedingEdge\` is only ever a folder, and the refusal line has to say which one
    // was missing.
    struct ProcessImage
    {
        std::string exeName;              // file name only, e.g. "Train-Win64-Shipping.exe"
        std::string installDir;           // for the log line; never parsed
        std::vector<std::string> modules; // loaded module file names, e.g. "GameAssembly.dll"
        std::vector<std::string> files;   // notable paths under installDir, e.g. "MonoBleedingEdge\" or "Engine\"
        std::string engineVersion;        // as the image states it ("4.27.2"), empty when it states nothing
    };

    // One entry per family the tool can attach to. `id` is the `engine` value this adapter puts on the wire, so
    // WIRE.md §1 and this table cannot drift apart: the test compares them.
    struct AdapterSpec
    {
        const char *id;         // "unity.mono", "unity.il2cpp", "unreal"
        const char *tapBinary;  // what attaches, relative to .
        const char *attachment; // how it attaches, one phrase, for the log
        const char *trusts;     // the builds this adapter has been verified against
        const char *needs;      // what detection looks for, in words, for the refusal line
        std::uint32_t knownMajor; // engine major this adapter understands; 0 = the claim ignores the version
        // RX-15's second half: Unreal now has **two** proved majors, 4 and 5, so the gate is a range rather than one number.
        // `knownMajorLast == knownMajor` means a single major, and `knownMajor == 0` means the claim ignores the version.
        std::uint32_t knownMajorLast;
    };

    enum class Outcome
    {
        Claimed,            // exactly one adapter claimed it and the version is one it understands
        NoClaim,            // nothing claimed it: not an engine we read
        Ambiguous,          // two families claimed it, which means the probe is wrong, not the game
        UnknownVersion,     // the family is known and the image states no version (RX-15's rule, applied early)
        UnsupportedVersion  // the family is known and this build's layout has not been proved
    };

    struct Match
    {
        Outcome outcome = Outcome::NoClaim;
        const AdapterSpec *adapter = nullptr; // set for Claimed only
        std::vector<std::string> claims;      // adapter ids that claimed it, in registry order
        std::vector<std::string> evidence;    // every marker that was checked, and what it was, in a fixed order
        std::uint32_t engineMajor = 0;        // 0 when the image states no version
    };

    [[nodiscard]] std::span<const AdapterSpec> Adapters();

    // Decide who claims this image. Pure: the same image always answers the same way, and every field the decision
    // used is in `evidence`, so a refusal can be argued with instead of trusted.
    [[nodiscard]] Match Detect(const ProcessImage &image);

    // Exactly one line, WIRE.md §3, naming what was looked for. Never empty: a refusal nobody can read is a refusal
    // that gets reported as a crash.
    [[nodiscard]] std::string DiagnosticLine(const Match &match, const ProcessImage &image);
}
