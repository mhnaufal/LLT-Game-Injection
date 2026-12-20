// RX-11 M1: where the engine's object array lives in Last Train Home (Unreal 4.27 Shipping).
//
// Nothing here is guessed. Each value has a derivation, and the derivation is what makes a wrong build loud instead of
// silent:
//
//   kObjectArrayRva 0x5F9C9B0
//       = 0x7ff6b0adc9b0 (the address UE4SS printed for GUObjectArray) - 0x7ff6aab40000 (the module base it printed).
//       The array is a global **by value**, so there is no pointer to follow: M2 pass 2 finds it in .data by structure,
//       and reports num=44626 objects with 33 chunks reserved -- the shape of a live UE object array.
//
//       This value has been wrong twice in these notes for the same reason both times: arithmetic done by hand.
//       0x5FC37B0 was entered as a "correction" and is 0x26E00 off; the tool accepted it because the five sites it led to
//       were a lazy-init family that happens to look like an initialiser. Compute RVAs with 64-bit integer subtraction
//       (`[uint64]$ue - [uint64]$base`), never by eye.
//
//   kObjectArrayInitialiser
//       the bytes around the single reference to 0x5FC37B0: `mov [slot],rdi` then 0x132, then 1, then a zero word. It
//       matches 5 sites, 0x30 apart, and the shim reads all five every run. **They are not the object array** -- every one
//       of them holds the same code pointer (RVA 0x198EE90, a dispatch thunk). Kept because reading them costs nothing and
//       a change in that family is a useful early warning that the layout moved.
//
// If a future build changes any of this, the structure check refuses and the log says which invariant broke.
#pragma once

namespace llt::shim
{
    // RVA measured on Last Train Home, UE 4.27 Shipping: 0x7ff6b0adc9b0 - 0x7ff6aab40000.
    constexpr unsigned long long kObjectArrayRva = 0x5F9C9B0;

    // Not the object array; see the note above. Read only for the layout-changed warning.
    constexpr unsigned long long kInitialiserFamilyRva = 0x5FC37B0;

    // FName::ToString, reported by the independent tool as 0x7ff6ac4e6230 against base 0x7ff6aab40000.
    // Computed with [uint64] subtraction, not by eye: `0x7ff6ac4e6230 - 0x7ff6aab40000` in PowerShell prints this.
    //
    // This is the first place the shim **calls engine code** instead of reading memory, and that is a real change in risk
    // class: every read so far could fault harmlessly, while a call can run arbitrary game code. It is justified because
    // resolving an FName requires the name pool, whose address is not derivable from what we have, and this function is a
    // read-only accessor. The call is wrapped in SEH, happens on the game thread, and everything else stays read-only.
    constexpr unsigned long long kFNameToStringRva = 0x19A6230;

    // The initialiser stores a pointer into the slot, then sets 0x132, then 1, then a zero word. The disps are wildcards:
    // they are the part that legitimately changes between builds.
    constexpr const char *kObjectArrayInitialiser =
        "48 89 3D ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 32 01 00 00 C7 05 ?? ?? ?? ?? 01 00 00 00 66 C7 05 ?? ?? ?? ?? 00 00 "
        "48 8D 0D ?? ?? ?? ??";

    // How many sites the pattern matched on the build it was derived from. A different count is not an error by itself, but
    // it is the first thing to look at when a candidate list stops making sense.
    constexpr int kObjectArrayCandidateCount = 5;

    // The generic lazy-init accessor: load a global, test it, initialise it once, load it again, return. MSVC emits this
    // 19 726 times in this .text, once per lazily initialised global, which is why M2 uses the family as a *source of
    // candidates* and lets structure pick -- one of these accessors is the object array's, and the bytes cannot say which.
    constexpr const char *kGlobalAccessor =
        "48 8B 05 ?? ?? ?? ?? 48 85 C0 75 1A 48 8D 15 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? "
        "48 83 C4 28 C3";

    // .text for this build, from the M0 image dump.
    constexpr unsigned long long kExpectedImageSize = 0x66B5000;
}
