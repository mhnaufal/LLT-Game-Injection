// RX-11 M2: what an object array looks like, and how a wrong candidate is rejected.
//
// Every offset below was printed by UE4SS's own reflection dump for this exact build and engine version
// (4.27 Shipping), in the same log that named the engine functions:
//
//   FUObjectArray::ObjFirstGCIndex = 0x0      FUObjectArray::ObjObjects = 0x10
//   FUObjectArray::ObjLastNonGCIndex = 0x4    FUObjectArray::OpenForDisregardForGC = 0xC
//   FUObjectArray::MaxObjectsNotConsideredByGC = 0x8   FUObjectArray::UEP_TotalSize = 0xB8
//   TUObjectArray::Objects = 0x0              TUObjectArray::PreAllocatedObjects = 0x8
//   TUObjectArray::MaxElements = 0x10         TUObjectArray::NumElements = 0x14
//   TUObjectArray::MaxChunks = 0x18           TUObjectArray::NumChunks = 0x1C
//   FUObjectItem::Object = 0x0                FUObjectItem::Flags = 0x8
//   FUObjectItem::ClusterRootIndex = 0xC      FUObjectItem::SerialNumber = 0x10
//   FUObjectItem::UEP_TotalSize = 0x18
//
// Reading a layout from another tool is not the same as guessing it: the offsets are documented, and the invariants below
// are what make a *wrong* base address fail loudly instead of returning plausible noise. The same offsets are unusable
// on another engine version, which is why the check refuses rather than adapts.
#pragma once

#include <cstddef>
#include <cstdint>

namespace llt::shim
{
    constexpr std::size_t kObjObjectsOffset = 0x10; // FUObjectArray::ObjObjects, i.e. the TUObjectArray inside it
    constexpr std::size_t kObjectsOffset = 0x00;    // TUObjectArray::Objects, an array of chunk pointers
    constexpr std::size_t kMaxElementsOffset = 0x10;
    constexpr std::size_t kNumElementsOffset = 0x14;
    constexpr std::size_t kMaxChunksOffset = 0x18;
    constexpr std::size_t kNumChunksOffset = 0x1C;
    constexpr std::size_t kItemStride = 0x18; // FUObjectItem
    constexpr std::uint32_t kElementsPerChunk = 0x10000;

    // UObjectBase fields, same reflection dump: every object starts with a vtable pointer, then
    // ObjectFlags 0x8, InternalIndex 0xC, ClassPrivate 0x10, NamePrivate 0x18, OuterPrivate 0x20.
    constexpr std::size_t kClassPrivateOffset = 0x10;
    constexpr std::size_t kInternalIndexOffset = 0x0C;
    constexpr std::size_t kNamePrivateOffset = 0x18;
    constexpr std::size_t kOuterPrivateOffset = 0x20;

    // UStruct::SuperStruct = 0x40, same reflection dump. M5 walks this to turn "is this object a TextBlock" into a
    // pointer comparison instead of a name resolution per object per tick.
    constexpr std::size_t kSuperStructOffset = 0x40;

    // The property chain, from the same dump. This is how M6 learns where `UTextBlock::Text` lives without anyone
    // copying an offset off a wiki: every FProperty carries its own name and its own Offset_Internal, and UStruct keeps
    // the list for us. UStruct::ChildProperties = 0x50 would also work; PropertyLink is used because it is the FProperty
    // chain, so each element's Offset_Internal means what it says.
    constexpr std::size_t kChildPropertiesOffset = 0x50;
    constexpr std::size_t kPropertyLinkOffset = 0x70;
    constexpr std::size_t kFieldNextOffset = 0x20;
    constexpr std::size_t kFieldClassPrivateOffset = 0x08;
    constexpr std::size_t kFieldNamePrivateOffset = 0x28;
    constexpr std::size_t kPropertyOffsetInternalOffset = 0x4C;

    // **The chain a `PropertyLink` element belongs to is threaded by this pointer, not by FField::Next.** FField::Next
    // (0x20) threads ChildProperties, which holds only the properties *that struct itself* declares. Walking it from a
    // PropertyLink element therefore loses every inherited property -- and that is exactly what happened: UTextBlock found
    // its own `Text` at 0x128 while UAshTextBlock, a subclass, reported "no Text property on the class" for all 40 of its
    // widgets. Both fields hold real FProperty pointers, so the wrong one walks *plausibly* instead of crashing, which is
    // why it took a subclass-heavy screen to show up.
    constexpr std::size_t kPropertyLinkNextOffset = 0x58;

    // What the independent tool counted on this build, at a comparable point in a session. These are the numbers our walk
    // has to agree with without sharing a line of its code: 3882 UClass instances, 492 AActor instances, 4254 classes
    // with instances. A walk that disagrees is wrong even if it does not crash.
    constexpr std::uint32_t kExpectedUClassInstances = 3882;

    // The tool's "4254 classes with instances" is NOT comparable to a count of distinct class pointers, and it cannot be:
    // this session has 4011 objects in total, so at most 4011 distinct classes could have an instance. Whatever the tool
    // counts there, it is not what the words suggest. Recorded as a number to think about, never as a gate -- the first
    // version of M3 compared against it and printed a meaningless "differs".
    constexpr std::uint32_t kToolReportedClassesWithInstances = 4254;

    // An object count above this is not an object count; it is a wrong address that happened to read as a number.
    constexpr std::uint32_t kMaxPlausibleElements = 0x1000000; // 16M

    // FText is 0x18 bytes on 4.27 -- UE4SS detected it as 0x18 in the same log that produced the offsets above, and the
    // M6 probe checks the shape rather than trusting the size alone.
    constexpr std::size_t kFTextSize = 0x18;

    // How far into an FTextData the probe looks for the string. Bounded so a wrong pointer costs a handful of reads instead
    // of a walk through arbitrary memory.
    constexpr std::size_t kFTextProbeWindow = 0x60;

    // **Measured, not copied.** The M6 probe tried every 8-byte alignment inside the FText pointee and found exactly one
    // FString shape that validated, at +0x28, holding "Retro Debug" for the widget named `DebugMenu` -- a value nobody
    // could have produced by accident. The two class default objects that the probe picked first shared one pointee with no
    // shape at all, which is the empty text (an FString of length 0 has count == 1, which the shape check rejects).
    //
    // **And it is the SOURCE string, not the displayed one** (M10b, 2026-11-20): on a Japanese screen the same offset holds
    // `Primary title` while the widget draws `第1章`, and no other offset in either FText word holds the Japanese. This is
    // the fallback path now, kept because it still answers for text with no localization data behind it.
    constexpr std::size_t kFTextStringOffset = 0x28;

    // M10c: **how the displayed string is actually obtained.**
    //
    // UE4's `FText` holds a `TSharedRef<ITextData>`; `ITextData` is the interface that resolves the text for the current
    // culture, and FText itself calls it when the widget draws. Its vtable is fixed per engine version, and UE4SS's
    // generated 4.27 map -- `deps\first\Unreal\generated_include\FunctionBodies\4_27_VTableOffsets_ITextData_FunctionBody.cpp`
    // -- puts `GetDisplayString` at **0x10**, i.e. slot 2 after the two destructor entries. Their `ITextData.hpp` declares
    // it `const FString& GetDisplayString() const`, so on x64 the call is the default instance convention: `rcx` = this,
    // `rax` = the address of the FString to read.
    //
    // This is the same source the M2 offsets came from, and the same rule applies: it is a documented number for this
    // build, checked at runtime (vtable and function pointer must land inside the game image), and refused when it does
    // not hold. It is emphatically not an offset guessed from a wiki.
    constexpr std::size_t kITextDataGetDisplayStringSlot = 2;

    // What a candidate looked like. `score` counts the invariants that held, so a refusal can say *how* close a candidate
    // came instead of only that it failed.
    //
    // Item 0 is **not** an invariant here. It was, on the theory that index 0 is reserved and therefore empty; the real
    // array on this build reports it full (`item0=FULL` on the 6/7 candidate at RVA 0x5F9C9B0, which is the address UE4SS
    // named). A theory about engine behaviour that the engine contradicts is not a check, so it is logged and not scored.
    struct ObjectArrayFacts
    {
        std::uint32_t maxElements = 0;
        std::uint32_t numElements = 0;
        std::uint32_t maxChunks = 0;
        std::uint32_t numChunks = 0;
        std::uint64_t chunkZero = 0;
        std::uint64_t itemZeroObject = 0;
        std::uint64_t itemOneObject = 0;
        std::uint64_t itemOneVtable = 0;
        bool geometryHolds = false;
        bool chunkZeroReadable = false;
        bool itemZeroEmpty = false;
        bool itemOneVtableInImage = false;
        int score = 0;

        bool Accepted() const { return score == kMaxScore; }
        static constexpr int kMaxScore = 6;
    };
}
