// RX-15 M10d: **the build table.** Every number below was printed by an independent tool running inside the actual
// build, and the source is named beside it, because a layout copied off a wiki is the one thing this file must never
// contain.
//
// 4.27 Shipping (Last Train Home, RX-11 M2-M10c):
//   UE4SS's reflection dump, quoted at length in ObjectLayout.h and in `README.md` RX-11 M2.
//
// 5.4 Shipping (Still Wakes the Deep, RX-15 M10a-M10c, 2026-12-06/07):
//   * the two RVAs and the array layout: UE4SS 4.0.0's pattern scan and offset finder, `ue5/UE4SS-5.4-offsets-2026-12-07.txt`
//     (`[PS] Found GUObjectArray: 0x7ff6c24cf6e0` against base `0x7FF6B8B30000`; `UObjectBase::NamePrivate = 0x18`;
//     `FUObjectArray::ObjObjects = 0x10`; `FUObjectItem::UEP_TotalSize = 0x18`; `TUObjectArray::*`).
//   * `UTextBlock::Text = 0x1A0`, `UUserWidget::WidgetTree = 0x278`, `UWidgetTree::RootWidget = 0x30`,
//     `UWidget::Slot = 0x30`: `ue4ss\UE4SS_ObjectDump.txt`, kept as `ue5/UMG-5.4-offsets-2026-12-07.txt`.
//   * **the FString inside `FTextData`, at +0x28**: measured 2026-12-07 by the M6 probe on three live debug HUD widgets,
//     which printed `Version 1.0 B1234` / `Date: 01/01/2001` / `FPS : 0` -- the panel's own on-screen text. The 4.27 value
//     did not move, and `FText` itself shrank from 0x18 to 0x10 because UE5 dropped its type-hash word.
//
// **Five numbers moved between the two builds**, and each would have produced plausible noise rather than a fault if it
// had been carried over: FField::Next, FField::NamePrivate, FProperty::Offset_Internal, FProperty::PropertyLinkNext and
// the size of FText. The rest did not move, which is why the same structural invariants accept both arrays.
#pragma once

#include <cstddef>
#include <cstdint>

namespace llt::shim
{
    struct BuildLayout
    {
        const char *name;

        // Image facts.
        unsigned long long objectArrayRva;  // GUObjectArray, a global by value, validated by structure before use
        unsigned long long fnameToStringRva; // FName::ToString, called through SEH and validated by its answer
        unsigned long long expectedImageSize; // 0 when the tool that named the RVAs did not print SizeOfImage

        // FUObjectArray / TUObjectArray / FUObjectItem. Identical on both builds, kept in the table because a third build
        // must be able to differ.
        std::size_t objObjectsOffset;
        std::size_t objectsOffset;
        std::size_t maxElementsOffset;
        std::size_t numElementsOffset;
        std::size_t maxChunksOffset;
        std::size_t numChunksOffset;
        std::size_t itemStride;
        std::uint32_t elementsPerChunk;

        // UObjectBase and UStruct. Identical on both builds.
        std::size_t objectFlagsOffset;
        std::size_t internalIndexOffset;
        std::size_t classPrivateOffset;
        std::size_t namePrivateOffset;
        std::size_t outerPrivateOffset;
        std::size_t superStructOffset;
        std::size_t propertyLinkOffset;

        // FField and FProperty. **These are the ones that moved.**
        std::size_t fieldClassPrivateOffset;
        std::size_t fieldNamePrivateOffset;
        std::size_t fieldNextOffset;
        std::size_t propertyOffsetInternalOffset;
        std::size_t propertyLinkNextOffset;

        // FText and the interface it resolves through.
        std::size_t ftextSize;
        std::size_t ftextStringOffset; // 0 asks the probe to search the window, which is how 4.27's 0x28 was found
        std::size_t itextDataGetDisplayStringSlot;

        // 0 = the getter **returns a reference** to the FString (4.27, the answer arrives in rcx/rax). 2 = it **returns the
        // FString by value** (UE5), which on MSVC x64 means the caller supplies a hidden return buffer in rcx and `this`
        // moves to rdx. Calling 2 the 0 way makes the callee write through a register this process does not own.
        int itextDataGetterStyle;
    };

    // Last Train Home, UE 4.27 Shipping. Unchanged from ObjectLayout.h, and the values the shipped shim was built on.
    inline constexpr BuildLayout kBuild427{
        /*name*/ "UE 4.27 Shipping (Last Train Home)",
        /*objectArrayRva*/ 0x5F9C9B0,
        /*fnameToStringRva*/ 0x19A6230,
        /*expectedImageSize*/ 0x66B5000,
        /*objObjectsOffset*/ 0x10,
        /*objectsOffset*/ 0x00,
        /*maxElementsOffset*/ 0x10,
        /*numElementsOffset*/ 0x14,
        /*maxChunksOffset*/ 0x18,
        /*numChunksOffset*/ 0x1C,
        /*itemStride*/ 0x18,
        /*elementsPerChunk*/ 0x10000,
        /*objectFlagsOffset*/ 0x08,
        /*internalIndexOffset*/ 0x0C,
        /*classPrivateOffset*/ 0x10,
        /*namePrivateOffset*/ 0x18,
        /*outerPrivateOffset*/ 0x20,
        /*superStructOffset*/ 0x40,
        /*propertyLinkOffset*/ 0x70,
        /*fieldClassPrivateOffset*/ 0x08,
        /*fieldNamePrivateOffset*/ 0x28,
        /*fieldNextOffset*/ 0x20,
        /*propertyOffsetInternalOffset*/ 0x4C,
        /*propertyLinkNextOffset*/ 0x58,
        /*ftextSize*/ 0x18,
        /*ftextStringOffset*/ 0x28,
        /*itextDataGetDisplayStringSlot*/ 2,
        /*itextDataGetterStyle*/ 0,
    };

    // Still Wakes the Deep, UE 5.4 Shipping. The RVAs are this build's, so they do not survive a game patch -- the
    // structure check is what says so, and a refused candidate means "re-derive", never "widen the check".
    inline constexpr BuildLayout kBuild54{
        /*name*/ "UE 5.4 Shipping (Still Wakes the Deep)",
        /*objectArrayRva*/ 0x999F6E0,
        /*fnameToStringRva*/ 0x11E1160,
        /*expectedImageSize*/ 0, // the tool printed no SizeOfImage for this build
        /*objObjectsOffset*/ 0x10,
        /*objectsOffset*/ 0x00,
        /*maxElementsOffset*/ 0x10,
        /*numElementsOffset*/ 0x14,
        /*maxChunksOffset*/ 0x18,
        /*numChunksOffset*/ 0x1C,
        /*itemStride*/ 0x18,
        /*elementsPerChunk*/ 0x10000,
        /*objectFlagsOffset*/ 0x08,
        /*internalIndexOffset*/ 0x0C,
        /*classPrivateOffset*/ 0x10,
        /*namePrivateOffset*/ 0x18,
        /*outerPrivateOffset*/ 0x20,
        /*superStructOffset*/ 0x40,
        /*propertyLinkOffset*/ 0x70,
        /*fieldClassPrivateOffset*/ 0x08,
        /*fieldNamePrivateOffset*/ 0x20, // was 0x28
        /*fieldNextOffset*/ 0x18,        // was 0x20
        /*propertyOffsetInternalOffset*/ 0x44, // was 0x4C
        /*propertyLinkNextOffset*/ 0x48, // was 0x58
        /*ftextSize*/ 0x10,              // was 0x18: UE5 dropped the type-hash word
        /*ftextStringOffset*/ 0x28,      // measured on 5.4 by the M6 probe (RX-15 M10g), same place as 4.27
        /*itextDataGetDisplayStringSlot*/ 2, // tried 2 first: UE5 splits source/display into two virtuals
        /*itextDataGetterStyle*/ 2, // returns FString by value: the buffer we pass is the hidden return slot
    };

    // Order matters only for the log: the shipped build is tried first, so an unchanged install behaves exactly as before.
    inline constexpr const BuildLayout *kBuilds[] = { &kBuild427, &kBuild54 };
}
