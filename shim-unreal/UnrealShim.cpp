// RX-11, milestone 0: our own Unreal shim, no UE4SS.
//
// This milestone does three things and nothing else:
//   1. proves our own DLL runs inside the game process, loaded by our own injector;
//   2. dumps the image layout, so the size can be cross-checked against the number an independent tool printed for the
//      same build (MainExe size 0x66b5000, from UE4SS's own log);
//   3. takes a game-thread tick, by hooking PeekMessageW with the MinHook already vendored under loader/third_party.
//
// The tick is the point. Everything after this needs to run on the game thread, and a thread that merely happens to be
// ours is not the game thread: the object array mutates under it and any read can fault.
//
// Read-only: this file never writes to the game's memory. The one code hook is in user32, and it is ours.
//
// Build: build.ps1. Inject once the game is running: inject.ps1 (it waits for the process and prints the diagnostics).

#include <windows.h>
#include <MinHook.h>

#include "../core/WirePipe.h"

#include "SigScan.h"
#include "Signatures.h"
#include "ObjectLayout.h"
#include "BuildLayout.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace
{
    constexpr int kMaxTicksLogged = 12;

    // .text is the only section the scanner reads, and its RVA is fixed for this build (M0 dumped it: virtual 0x1000,
    // file 0x600 -- the difference is what put every resolved target 0x600 out of place when the tool first ran).
    constexpr std::uint64_t kTextRva = 0x1000;

    const std::uint8_t *g_textBase = nullptr;
    std::uint32_t g_textSize = 0;

    // RX-15 M10d: the layout the structure check accepted. Starts as the shipped build so every path that runs before
    // the check behaves exactly as it did, and is replaced by SelectBuildLayout's answer when one validates.
    const llt::shim::BuildLayout *g_layout = &llt::shim::kBuild427;

    // Needed by M2: the vtable check has to know the image's extent, and the by-value sweep needs .data's.
    std::uint64_t g_imageBase = 0;
    std::uint64_t g_imageSize = 0;
    const std::uint8_t *g_dataBase = nullptr;
    std::uint32_t g_dataSize = 0;

    // Set by M2 when exactly one candidate validated; M3 walks this.
    std::uint64_t g_objectArray = 0;

    // Set by M3: the UClass object whose ClassPrivate points at itself, i.e. the object named "Class".
    std::uint64_t g_classObject = 0;

    SRWLOCK g_logLock = SRWLOCK_INIT;
    HANDLE g_log = INVALID_HANDLE_VALUE;

    void Log(const char *format, ...)
    {
        char line[1024] = {};
        va_list args;
        va_start(args, format);
        vsnprintf_s(line, sizeof(line), _TRUNCATE, format, args);
        va_end(args);

        // One WriteFile per line: a reader tailing the file never sees half a line.
        char block[1032] = {};
        const int length = _snprintf_s(block, sizeof(block), _TRUNCATE, "%s\n", line);

        AcquireSRWLockExclusive(&g_logLock);
        if (g_log != INVALID_HANDLE_VALUE && length > 0)
        {
            DWORD written = 0;
            WriteFile(g_log, block, static_cast<DWORD>(length), &written, nullptr);
        }
        ReleaseSRWLockExclusive(&g_logLock);

        OutputDebugStringA(line);
        OutputDebugStringA("\n");
    }

    // RX-15 M10d: **where a document goes.** `%USERPROFILE%\Documents` is not the Documents folder on a machine whose
    // profile is redirected to OneDrive, and on M-A it exists but is read-only and empty, so every write failed and the
    // shim loaded with no log at all -- the quietest possible failure. The shell's own answer is in the registry, and
    // `%LOCALAPPDATA%` is the fallback that needs no shell at all.
    bool DocumentPath(const wchar_t *leaf, std::wstring &path)
    {
        wchar_t personal[MAX_PATH * 2] = {};
        DWORD size = sizeof(personal);
        DWORD type = 0;
        if (RegGetValueW(HKEY_CURRENT_USER,
                         L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders",
                         L"Personal",
                         RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                         &type,
                         personal,
                         &size) == ERROR_SUCCESS &&
            personal[0] != L'\0')
        {
            path.assign(personal);
        }
        else
        {
            wchar_t local[MAX_PATH] = {};
            if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) == 0) return false;
            path.assign(local);
            path += L"\\LltUnrealShim";
            CreateDirectoryW(path.c_str(), nullptr);
        }
        path += L"\\";
        path += leaf;
        return true;
    }

    // The registry can name a folder that cannot be written -- on M-A it names `%USERPROFILE%\Documents`, which exists,
    // is read-only, and refuses every create. So the path is a *candidate*, and the write is what decides: the fallback
    // under `%LOCALAPPDATA%\LltUnrealShim` is tried when the first CreateFile fails. Returning INVALID_HANDLE_VALUE from
    // both is the only honest failure, and it is logged to the debugger so a run with no log still says why.
    HANDLE OpenDocumentFile(const wchar_t *leaf, DWORD access, DWORD share, DWORD disposition)
    {
        std::wstring path;
        if (DocumentPath(leaf, path))
        {
            const HANDLE file = CreateFileW(path.c_str(), access, share, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
                return file;
            }
            OutputDebugStringA("LltUnrealShim: the Documents path refused the write, falling back to LOCALAPPDATA\n");
        }

        wchar_t local[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) == 0)
        {
            return INVALID_HANDLE_VALUE;
        }
        std::wstring fallback(local);
        fallback += L"\\LltUnrealShim";
        CreateDirectoryW(fallback.c_str(), nullptr);
        fallback += L"\\";
        fallback += leaf;
        const HANDLE file = CreateFileW(fallback.c_str(), access, share, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            OutputDebugStringA("LltUnrealShim: LOCALAPPDATA refused the write too; no output file\n");
        }
        return file;
    }

    bool OpenLog()
    {
        AcquireSRWLockExclusive(&g_logLock);
        if (g_log == INVALID_HANDLE_VALUE)
        {
            // FILE_APPEND_DATA plus OPEN_ALWAYS is append mode. The sharing flags are the point: _wfopen("a") takes the
            // file exclusively, so a log written by a running game cannot be read or rotated until that game exits.
            g_log = OpenDocumentFile(L"llt-unreal-shim.log",
                                     FILE_APPEND_DATA,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     OPEN_ALWAYS);
        }
        const bool ok = g_log != INVALID_HANDLE_VALUE;
        ReleaseSRWLockExclusive(&g_logLock);
        return ok;
    }

    // --- image layout ------------------------------------------------------------------------------------------------

    // Returns the size the independent tool reported for this exact build, so a mismatch is loud rather than silent.
    void DumpImageLayout()
    {
        auto *base = reinterpret_cast<unsigned char *>(GetModuleHandleW(nullptr));
        if (base == nullptr)
        {
            Log("diag image: GetModuleHandleW(nullptr) failed: %lu", GetLastError());
            return;
        }

        auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        {
            Log("diag image: no MZ header at %p", base);
            return;
        }

        auto *nt = reinterpret_cast<IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
        {
            Log("diag image: no PE signature at %p", nt);
            return;
        }

        const DWORD imageSize = nt->OptionalHeader.SizeOfImage;
        Log("diag image: base %p size 0x%lX (expect 0x66B5000) sections %u",
            base,
            imageSize,
            nt->FileHeader.NumberOfSections);
        Log("diag image: %s", imageSize == 0x66B5000 ? "SIZE MATCHES the independent tool" : "SIZE MISMATCH");

        g_imageBase = reinterpret_cast<std::uint64_t>(base);
        g_imageSize = imageSize;

        auto *section = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        {
            char name[9] = {};
            std::memcpy(name, section->Name, 8);
            Log("diag section: %-8s va 0x%08lX vsize 0x%08lX chars 0x%08lX",
                name,
                section->VirtualAddress,
                section->Misc.VirtualSize,
                section->Characteristics);

            // The scanner in M1 will work inside this one.
            if (std::strcmp(name, ".text") == 0)
            {
                g_textBase = base + section->VirtualAddress;
                g_textSize = section->Misc.VirtualSize;
                Log("diag image: .text at %p, RVA 0x%08lX, 0x%lX bytes",
                    base + section->VirtualAddress,
                    section->VirtualAddress,
                    section->Misc.VirtualSize);
            }
            else if (std::strcmp(name, ".data") == 0)
            {
                g_dataBase = base + section->VirtualAddress;
                g_dataSize = section->Misc.VirtualSize;
            }
        }
    }

    // --- milestone 1: locate the object array ----------------------------------------------------------------------

    bool SafeReadPointer(const void *address, std::uint64_t &value)
    {
        __try
        {
            value = *reinterpret_cast<const std::uint64_t *>(address);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // Reports every candidate site the pattern finds, and the pointer currently held in each slot. M1 stops at the slot:
    // deciding which of the five is the object array needs the structure check, and that is M2.
    void LocateObjectArray()
    {
        if (g_textBase == nullptr || g_textSize == 0)
        {
            Log("diag gobjects: no .text from the image dump, cannot scan");
            return;
        }

        llt::shim::sig::Pattern pattern;
        std::string why;
        if (!llt::shim::sig::Parse(llt::shim::kObjectArrayInitialiser, pattern, why))
        {
            Log("diag gobjects: bad pattern: %s", why.c_str());
            return;
        }

        const auto hits = llt::shim::sig::FindAll(g_textBase, g_textSize, pattern);
        Log("diag gobjects: %zu site(s) matched (expected %d on this build)", hits.size(), llt::shim::kObjectArrayCandidateCount);

        const auto base = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
        bool sawKnownFamily = false;

        for (const auto *hit : hits)
        {
            const auto siteRva = static_cast<std::uint64_t>(hit - g_textBase) + kTextRva;
            const auto slotRva = llt::shim::sig::TargetFromDisp(hit + 3, siteRva + 3);
            if (slotRva == llt::shim::kInitialiserFamilyRva) sawKnownFamily = true;

            auto *slot = reinterpret_cast<const void *>(base + slotRva);
            std::uint64_t value = 0;
            const bool readable = SafeReadPointer(slot, value);

            Log("diag gobjects:   site RVA 0x%llX -> slot RVA 0x%llX (%s), value %s0x%llX%s",
                siteRva,
                slotRva,
                slotRva == llt::shim::kInitialiserFamilyRva ? "the known family" : "a sibling",
                readable ? "" : "unreadable/",
                readable ? value : 0,
                readable && value == 0 ? " (still null: engine has not initialised it yet)" : "");
        }

        Log("diag gobjects: %s", sawKnownFamily
                                     ? "the family is where this build says it is (these are NOT the object array)"
                                     : "FAMILY MISSING: the pattern found nothing at the known RVA -- layout changed");
        Log("diag gobjects: M1 complete; the array itself is located by M2's structure check");
    }

    // --- milestone 2: find the object array by structure ------------------------------------------------------------

    bool SafeRead32(std::uint64_t address, std::uint32_t &value)
    {
        __try
        {
            value = *reinterpret_cast<const std::uint32_t *>(address);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool SafeRead64(std::uint64_t address, std::uint64_t &value)
    {
        return SafeReadPointer(reinterpret_cast<const void *>(address), value);
    }

    // True when a window of this size is inside .data, where plain reads are safe.
    bool InDataRange(std::uint64_t address, std::size_t size)
    {
        const auto start = reinterpret_cast<std::uint64_t>(g_dataBase);
        return g_dataBase != nullptr && address >= start && address + size <= start + g_dataSize;
    }

    bool ReadU32(std::uint64_t address, bool trusted, std::uint32_t &value)
    {
        if (!trusted) return SafeRead32(address, value);
        value = *reinterpret_cast<const std::uint32_t *>(address);
        return true;
    }

    // Reads only the fields that live inside the candidate itself, so its four reads are safe when the caller knows the
    // window is in .data. That distinction is the whole performance story: the first version guarded every read, and
    // pass 2 spent **31 seconds of game-thread time** building 3 million SEH frames over 767 463 candidates.
    bool ReadGeometry(std::uint64_t array, bool trusted, llt::shim::ObjectArrayFacts &facts)
    {
        facts = llt::shim::ObjectArrayFacts{};
        if (trusted && !InDataRange(array, llt::shim::kObjObjectsOffset + llt::shim::kNumChunksOffset + sizeof(std::uint32_t)))
        {
            return false;
        }

        const auto tuObjectArray = array + llt::shim::kObjObjectsOffset;
        if (!ReadU32(tuObjectArray + llt::shim::kMaxElementsOffset, trusted, facts.maxElements)) return false;
        if (!ReadU32(tuObjectArray + llt::shim::kNumElementsOffset, trusted, facts.numElements)) return false;
        if (!ReadU32(tuObjectArray + llt::shim::kMaxChunksOffset, trusted, facts.maxChunks)) return false;
        if (!ReadU32(tuObjectArray + llt::shim::kNumChunksOffset, trusted, facts.numChunks)) return false;

        const auto ceilChunks = [](std::uint32_t count) {
            return (count + llt::shim::kElementsPerChunk - 1) / llt::shim::kElementsPerChunk;
        };

        if (facts.maxElements > 0 && facts.maxElements <= llt::shim::kMaxPlausibleElements) ++facts.score;
        if (facts.numElements > 0 && facts.numElements <= facts.maxElements) ++facts.score;
        if (facts.maxElements > 0 && facts.maxChunks == ceilChunks(facts.maxElements)) ++facts.score;
        if (facts.numElements > 0 && facts.numChunks == ceilChunks(facts.numElements)) ++facts.score;

        facts.geometryHolds = facts.score == 4;
        return true;
    }

    // Follows the pointers. Only reached once the geometry already agrees, so these guarded reads happen for a handful of
    // candidates instead of hundreds of thousands.
    void FollowPointers(std::uint64_t array, llt::shim::ObjectArrayFacts &facts)
    {
        const auto tuObjectArray = array + llt::shim::kObjObjectsOffset;
        std::uint64_t objects = 0;
        if (!SafeRead64(tuObjectArray + llt::shim::kObjectsOffset, objects) || objects == 0) return;

        if (!SafeRead64(objects, facts.chunkZero) || facts.chunkZero == 0) return;
        facts.chunkZeroReadable = true;
        ++facts.score;

        // Logged, not scored: this build leaves item 0 full, and an invariant the engine contradicts is not a check.
        SafeRead64(facts.chunkZero, facts.itemZeroObject);
        facts.itemZeroEmpty = facts.itemZeroObject == 0;

        if (SafeRead64(facts.chunkZero + llt::shim::kItemStride, facts.itemOneObject) && facts.itemOneObject != 0 &&
            SafeRead64(facts.itemOneObject, facts.itemOneVtable) && facts.itemOneVtable != 0)
        {
            facts.itemOneVtableInImage =
                facts.itemOneVtable >= g_imageBase && facts.itemOneVtable < g_imageBase + g_imageSize;
            if (facts.itemOneVtableInImage) ++facts.score;
        }
    }

    bool DescribeObjectArray(std::uint64_t array, bool trusted, llt::shim::ObjectArrayFacts &facts)
    {
        if (!ReadGeometry(array, trusted, facts)) return false;
        if (facts.geometryHolds) FollowPointers(array, facts);
        return facts.score > 0;
    }

    struct ArrayCandidate
    {
        std::uint64_t slot = 0; // where the pointer was read from; 0 when the candidate was swept by value
        std::uint64_t address = 0;
        llt::shim::ObjectArrayFacts facts;
    };

    void LogFacts(const char *label, const ArrayCandidate &candidate)
    {
        const auto rva = candidate.address - g_imageBase;
        Log("diag gobjects:   %s array 0x%llX (RVA 0x%llX, slot 0x%llX) max=%u num=%u maxChunks=%u numChunks=%u "
            "item0=%s vtableInImage=%s score=%d/%d",
            label,
            candidate.address,
            rva,
            candidate.slot,
            candidate.facts.maxElements,
            candidate.facts.numElements,
            candidate.facts.maxChunks,
            candidate.facts.numChunks,
            candidate.facts.itemZeroEmpty ? "empty" : "FULL",
            candidate.facts.itemOneVtableInImage ? "yes" : "no",
            candidate.facts.score,
            llt::shim::ObjectArrayFacts::kMaxScore);
    }

    void FindObjectArrayByStructure()
    {
        std::vector<ArrayCandidate> accepted;
        std::vector<ArrayCandidate> closest;

        // RX-15 M10d: **which build is this?** No version string is trusted, because UE5's Shipping exe carries none
        // (Still Wakes the Deep's `ProductVersion` is empty). Each layout in the table offers its own object-array RVA and
        // the structure check decides: the first layout whose array validates is the build. A layout that does not hold
        // is logged and dropped, so an unknown build reaches M2's refusal with every candidate named.
        g_layout = &llt::shim::kBuild427;
        for (const llt::shim::BuildLayout *layout : llt::shim::kBuilds)
        {
            llt::shim::ObjectArrayFacts probe;
            if (!DescribeObjectArray(g_imageBase + layout->objectArrayRva, true, probe))
            {
                Log("build: %s -> REFUSED at RVA 0x%llX (nothing readable there)", layout->name, layout->objectArrayRva);
                continue;
            }
            if (!probe.Accepted())
            {
                Log("build: %s -> REFUSED at RVA 0x%llX (score %d of %d)",
                    layout->name,
                    layout->objectArrayRva,
                    probe.score,
                    llt::shim::ObjectArrayFacts::kMaxScore);
                continue;
            }
            g_layout = layout;
            Log("build: %s ACCEPTED at RVA 0x%llX, num=%u", layout->name, layout->objectArrayRva, probe.numElements);
            break;
        }
        // The property walk still carries 4.27's five moved numbers, so a widget of another build must be refused
        // rather than misread. This line is what makes that state visible instead of silent.
        if (g_layout != &llt::shim::kBuild427)
        {
            Log("build: the property walk is using this build's own numbers from the table");
        }

        const auto consider = [&](std::uint64_t slot, std::uint64_t address, bool trusted) {
            if (address == 0) return;
            llt::shim::ObjectArrayFacts facts;
            if (!DescribeObjectArray(address, trusted, facts)) return;

            const ArrayCandidate candidate{slot, address, facts};
            if (facts.Accepted())
            {
                accepted.push_back(candidate);
                return;
            }
            // Keep a few near misses for the refusal log, so a failed run says how close it came.
            if (facts.score < llt::shim::ObjectArrayFacts::kMaxScore - 2) return;
            closest.push_back(candidate);
            if (closest.size() > 8)
            {
                closest.erase(std::min_element(closest.begin(), closest.end(), [](const ArrayCandidate &a, const ArrayCandidate &b) {
                    return a.facts.score < b.facts.score;
                }));
            }
        };

        // Pass 0: the RVA the independent tool named, validated against the structure. Four reads when it works, which
        // means a healthy run never pays for the sweep at all.
        consider(0, g_imageBase + g_layout->objectArrayRva, true);
        Log("diag gobjects: pass 0 validated the documented RVA 0x%llX (%s): %s",
            g_layout->objectArrayRva,
            g_layout->name,
            accepted.empty() ? "did NOT hold" : "held");

        // Pass 1: the slot of every lazy-init accessor, for the case where the array is reached through a pointer.
        if (accepted.empty())
        {
            llt::shim::sig::Pattern accessor;
            std::string why;
            std::size_t slots = 0;
            std::size_t unreadable = 0;
            std::size_t zero = 0;
            std::size_t nonNull = 0;

            if (llt::shim::sig::Parse(llt::shim::kGlobalAccessor, accessor, why))
            {
                std::unordered_set<std::uint64_t> seen;
                for (const auto *hit : llt::shim::sig::FindAll(g_textBase, g_textSize, accessor))
                {
                    const auto siteRva = static_cast<std::uint64_t>(hit - g_textBase) + kTextRva;
                    const auto slotRva = llt::shim::sig::TargetFromDisp(hit + 3, siteRva + 3);
                    const auto slotAddress = g_imageBase + slotRva;
                    if (!seen.insert(slotAddress).second) continue;
                    ++slots;

                    std::uint64_t value = 0;
                    if (!SafeRead64(slotAddress, value))
                    {
                        ++unreadable;
                        continue;
                    }
                    if (value == 0)
                    {
                        ++zero;
                        continue;
                    }
                    ++nonNull;
                    consider(slotAddress, value, false);
                }
            }
            else
            {
                Log("diag gobjects: bad accessor pattern: %s", why.c_str());
            }
            Log("diag gobjects: pass 1 checked %zu distinct accessor slot(s): %zu unreadable, %zu still null, %zu non-null",
                slots,
                unreadable,
                zero,
                nonNull);
        }

        // Pass 2: the array may be a global by value, with no pointer to follow. Sweep .data for the structure itself.
        // Geometry is read plainly (the window is in .data by construction), so the sweep costs four loads per candidate.
        if (accepted.empty() && g_dataBase != nullptr)
        {
            std::size_t swept = 0;
            const auto dataStart = reinterpret_cast<std::uint64_t>(g_dataBase);
            for (std::uint32_t offset = 0; offset + 0x30 <= g_dataSize; offset += 8, ++swept)
            {
                consider(0, dataStart + offset, true);
            }
            Log("diag gobjects: pass 2 swept %zu aligned address(es) in .data", swept);
        }

        Log("diag gobjects: %zu candidate(s) satisfied every invariant", accepted.size());
        for (const auto &candidate : accepted) LogFacts("ACCEPTED", candidate);

        if (accepted.size() == 1)
        {
            const auto &winner = accepted.front();
            g_objectArray = winner.address;
            Log("diag gobjects: M2 complete: object array at 0x%llX (RVA 0x%llX) with %u object(s), reached %s",
                winner.address,
                winner.address - g_imageBase,
                winner.facts.numElements,
                winner.slot != 0 ? "through an accessor slot" : "by value in .data");
            return;
        }

        for (const auto &candidate : closest) LogFacts("closest", candidate);
        Log("diag gobjects: M2 REFUSED: %s. Nothing is read from the game.",
            accepted.empty() ? "no candidate satisfied every invariant" : "more than one candidate did");
    }

    // --- milestone 3: walk every object -----------------------------------------------------------------------------

    // Walks the array M2 validated and reports what it found. No engine function is called, so nothing here can re-enter
    // the engine or run game code: it is reads of the structures M2 already proved a shape for.
    //
    // The interesting count is UClass instances, obtained without resolving a single name. In Unreal the UClass *object*
    // called "Class" has its ClassPrivate pointing at itself, so one self-referential object identifies the UClass class,
    // and counting objects whose ClassPrivate equals it counts class objects. The independent tool counted 3882 on this
    // build; agreement there means the walk is right, not merely non-crashing.
    void WalkObjects(const char *when)
    {
        if (g_objectArray == 0)
        {
            Log("diag walk: no object array was located, nothing to walk");
            return;
        }

        const auto tuObjectArray = g_objectArray + llt::shim::kObjObjectsOffset;
        std::uint64_t chunkTable = 0;
        std::uint32_t numElements = 0;
        if (!SafeRead64(tuObjectArray + llt::shim::kObjectsOffset, chunkTable) || chunkTable == 0 ||
            !SafeRead32(tuObjectArray + llt::shim::kNumElementsOffset, numElements) || numElements == 0 ||
            numElements > llt::shim::kMaxPlausibleElements)
        {
            Log("diag walk: array header unreadable or implausible (num=%u), refusing", numElements);
            return;
        }

        const auto started = GetTickCount64();
        constexpr std::uint32_t kChunkShift = 16; // 0x10000 elements per chunk
        constexpr std::uint32_t kChunkMask = llt::shim::kElementsPerChunk - 1;

        std::vector<std::uint64_t> classes;
        classes.reserve(numElements);
        std::unordered_set<std::uint64_t> distinctClasses;

        std::uint64_t chunk = 0;
        std::uint32_t chunkIndex = 0xFFFFFFFFu;
        std::uint32_t nullItems = 0;
        std::uint32_t unreadable = 0;
        std::uint32_t vtableInside = 0;
        std::uint32_t vtableOutside = 0;
        std::uint32_t selfReferential = 0;
        std::uint64_t classObject = 0;

        for (std::uint32_t index = 0; index < numElements; ++index)
        {
            const auto chunkSlot = index >> kChunkShift;
            if (chunkSlot != chunkIndex)
            {
                chunkIndex = chunkSlot;
                if (!SafeRead64(chunkTable + static_cast<std::uint64_t>(chunkSlot) * sizeof(std::uint64_t), chunk) || chunk == 0)
                {
                    ++unreadable;
                    continue;
                }
            }

            const auto item = chunk + static_cast<std::uint64_t>(index & kChunkMask) * llt::shim::kItemStride;
            std::uint64_t object = 0;
            if (!SafeRead64(item, object))
            {
                ++unreadable;
                continue;
            }
            if (object == 0)
            {
                ++nullItems;
                continue;
            }

            std::uint64_t vtable = 0;
            std::uint64_t classPrivate = 0;
            if (!SafeRead64(object, vtable) || !SafeRead64(object + g_layout->classPrivateOffset, classPrivate))
            {
                ++unreadable;
                continue;
            }

            if (vtable >= g_imageBase && vtable < g_imageBase + g_imageSize) ++vtableInside;
            else ++vtableOutside;

            classes.push_back(classPrivate);
            if (classPrivate != 0) distinctClasses.insert(classPrivate);
            if (classPrivate == object)
            {
                ++selfReferential;
                classObject = object;
            }
        }

        std::uint32_t classInstances = 0;
        for (const auto candidate : classes)
        {
            if (candidate == classObject) ++classInstances;
        }

        const auto elapsed = GetTickCount64() - started;
        Log("diag walk [%s]: %u item(s) in %llu ms: %u object(s) with a vtable inside the image, %u outside, %u null, "
            "%u unreadable",
            when,
            numElements,
            elapsed,
            vtableInside,
            vtableOutside,
            nullItems,
            unreadable);
        // The UClass object is a heap object, so an "RVA" only exists when it happens to be inside the image. Subtracting
        // the image base unconditionally printed 0xFFFF81CFC73BFB80 the first time, which is a wrapped negative number
        // dressed up as an address.
        const bool classInImage = classObject >= g_imageBase && classObject < g_imageBase + g_imageSize;
        Log("diag walk [%s]: %u self-referential class object(s), UClass at 0x%llX (%s)",
            when,
            selfReferential,
            classObject,
            classObject == 0 ? "none" : (classInImage ? "inside the image" : "a heap object, no RVA"));

        Log("diag walk [%s]: UClass instances %u, independent tool reported %u on this build: %s",
            when,
            classInstances,
            llt::shim::kExpectedUClassInstances,
            classInstances == llt::shim::kExpectedUClassInstances ? "MATCH" : "differs");

        // No verdict here. This is a count of distinct class pointers among live objects, so it can never exceed
        // `numElements`; the tool's 4254 is larger than this session's entire object count. The two are not the same
        // quantity, and the first version of M3 compared them and printed a meaningless "differs".
        Log("diag walk [%s]: %zu distinct class pointer(s) among live objects (the tool's %u is a different quantity)",
            when,
            distinctClasses.size(),
            llt::shim::kToolReportedClassesWithInstances);

        if (selfReferential != 1)
        {
            Log("diag walk [%s]: M3 REFUSED: expected exactly one self-referential class object, so the class chain is "
                "not what this build documents. Nothing is read further.",
                when);
            return;
        }
        g_classObject = classObject;
        Log("diag walk [%s]: M3 complete", when);
    }

    // --- milestone 4: resolve names ---------------------------------------------------------------------------------

    // FName is 8 bytes: a comparison index and a number. Turning that into text needs the name pool, and the one thing the
    // pool's address cannot be derived from is what we already hold -- so this calls FName::ToString, the first engine call
    // in the shim. It is a read-only accessor called on the game thread with SEH around it, and the FString it allocates is
    // deliberately not freed: freeing engine memory with our own allocator would be worse than leaking a few hundred bytes
    // once per resolved name. Names are resolved rarely and cached by index at the call site.
    bool ResolveFName(std::uint32_t index, std::uint32_t number, std::wstring &out)
    {
        out.clear();
        if (g_imageBase == 0) return false;

        struct FName
        {
            std::uint32_t comparisonIndex;
            std::uint32_t number;
        };
        struct FString
        {
            wchar_t *data;
            std::int32_t num;
            std::int32_t max;
        };

        FName name{index, number};
        FString text{};

        using ToStringFn = void (*)(const void *self, void *outString);
        const auto callToString = reinterpret_cast<ToStringFn>(g_imageBase + g_layout->fnameToStringRva);

        bool called = false;
        __try
        {
            callToString(&name, &text);
            called = true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            called = false;
        }

        if (!called) return false;
        if (text.data == nullptr || text.num <= 0) return false;

        out.assign(text.data, static_cast<std::size_t>(text.num - 1));
        return true;
    }

    bool ResolveObjectName(std::uint64_t object, std::wstring &out)
    {
        std::uint64_t packed = 0;
        if (!SafeRead64(object + g_layout->namePrivateOffset, packed)) return false;
        return ResolveFName(static_cast<std::uint32_t>(packed), static_cast<std::uint32_t>(packed >> 32), out);
    }

    std::string ToUtf8(const std::wstring &text)
    {
        if (text.empty()) return std::string();
        const int bytes =
            WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
        std::string utf8(static_cast<std::size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), bytes, nullptr, nullptr);
        return utf8;
    }

    // The gate is a string that structure predicted: the self-referential class object is the UClass *object* called
    // "Class", so a correct pool address, index and FString layout produce exactly that word. Anything else means the name
    // path is wrong, and the actual text is printed so the failure says what it produced.
    void ReportNames()
    {
        if (g_classObject == 0)
        {
            Log("diag names: no class object from the walk, nothing to resolve");
            return;
        }

        std::wstring classObjectName;
        if (!ResolveObjectName(g_classObject, classObjectName))
        {
            Log("diag names: M4 REFUSED: FName::ToString could not resolve the class object's name");
            return;
        }

        const bool matches = classObjectName == L"Class";
        Log("diag names: self-referential class object is named \"%s\" -- predicted \"Class\": %s",
            ToUtf8(classObjectName).c_str(),
            matches ? "MATCH" : "DIFFERS");
        if (!matches) return;

        // Names of the first few objects, so the output can be eyeballed against what the Lua tap reported for this game.
        const auto tuObjectArray = g_objectArray + llt::shim::kObjObjectsOffset;
        std::uint64_t chunkTable = 0;
        std::uint32_t numElements = 0;
        if (!SafeRead64(tuObjectArray + llt::shim::kObjectsOffset, chunkTable) ||
            !SafeRead32(tuObjectArray + llt::shim::kNumElementsOffset, numElements))
        {
            return;
        }

        Log("diag names: first few objects (name / class):");
        std::uint64_t chunk = 0;
        std::uint32_t chunkIndex = 0xFFFFFFFFu;
        int shown = 0;
        for (std::uint32_t index = 0; index < numElements && shown < 8; ++index)
        {
            const auto chunkSlot = index >> 16;
            if (chunkSlot != chunkIndex)
            {
                chunkIndex = chunkSlot;
                if (!SafeRead64(chunkTable + static_cast<std::uint64_t>(chunkSlot) * sizeof(std::uint64_t), chunk) ||
                    chunk == 0)
                {
                    break;
                }
            }

            std::uint64_t object = 0;
            if (!SafeRead64(chunk + static_cast<std::uint64_t>(index & 0xFFFF) * llt::shim::kItemStride, object) ||
                object == 0)
            {
                continue;
            }

            std::wstring name;
            if (!ResolveObjectName(object, name)) continue;

            std::wstring classPrivateName;
            std::uint64_t classPrivate = 0;
            if (SafeRead64(object + g_layout->classPrivateOffset, classPrivate) && classPrivate != 0)
            {
                ResolveObjectName(classPrivate, classPrivateName);
            }

            Log("diag names:   [%u] %s  (class %s)", index, ToUtf8(name).c_str(), ToUtf8(classPrivateName).c_str());
            ++shown;
        }
        Log("diag names: M4 complete");
    }

    // --- milestone 5: find the text widgets ---------------------------------------------------------------------------

    // The two UMG classes are located by name once, and every check after that is a pointer comparison up the SuperStruct
    // chain. Resolving a name per object per tick would mean thousands of FName::ToString calls a second, and the engine
    // allocations those return are deliberately never freed (see M4) -- so names are for setup and for the handful of
    // widgets actually reported, never for the hot path.
    constexpr int kKindNotText = 0;
    constexpr int kKindTextBlock = 1;
    constexpr int kKindRichTextBlock = 2;
    constexpr int kKindUnknown = -1;
    constexpr std::size_t kMaxSuperChain = 64;
    constexpr int kMaxNewWidgetsPerScan = 12;

    // Naming every widget that appears is useful exactly once. After the credits screen it is thousands of lines of
    // `Label_GNOMON_17 = no Text property on the class`, which buries the few lines that matter -- the widget *text* feed.
    // The cap is a readability fix, not a cost one: one scan already costs 0 ms.
    constexpr int kMaxNewWidgetLines = 200;
    int g_newWidgetLines = 0;

    std::uint64_t g_textBlockClass = 0;
    std::uint64_t g_richTextBlockClass = 0;
    std::unordered_map<std::uint64_t, int> g_classKind; // class pointer -> kind, filled once per class per session
    std::unordered_set<std::uint64_t> g_seenWidgets;    // widget objects already reported by name
    std::uint32_t g_lastTextCount = 0xFFFFFFFFu;
    bool g_textProbeDone = false;                       // the M6 probe is a one-shot: it reports, it does not poll

    // Declared here and defined in the M6 section below, because the widget scan reports each new widget's text and the
    // property walk is what makes that possible.
    bool FindPropertyOffset(std::uint64_t classObject, const wchar_t *wanted, std::uint32_t &offset,
                            std::uint64_t &property);
    bool ReadStringAt(std::uint64_t address, std::wstring &out);
    bool IsTextWidgetNameInteresting(const std::wstring &name);

    // M10: true for a class default object, whose text is empty by construction. Named so the two call sites say what they
    // mean instead of repeating a prefix test.
    bool IsClassDefaultObjectName(const std::wstring &name);

    // M10b: the layout dump. The FText read returns the placeholder, so the next question is *where* the displayed string
    // lives -- inside the history object at a different offset, or somewhere else entirely.
    bool IsM10bName(const std::wstring &name);
    void DumpFTextLayout(std::uint64_t object, std::uint64_t classObject, const std::wstring &name);

    // Defined further down, next to the rest of the FText work; declared here because M10c calls it from the reader above it.
    bool ReadStringAt(std::uint64_t address, std::wstring &out);

    // `Text` is an inherited property, so the offset is asked of the instance's own class and cached per class: a game
    // subclass of TextBlock costs one chain walk for the whole session instead of one per widget.
    std::unordered_map<std::uint64_t, std::uint32_t> g_textOffsets;

    bool TextOffsetFor(std::uint64_t classObject, std::uint32_t &offset)
    {
        const auto cached = g_textOffsets.find(classObject);
        if (cached != g_textOffsets.end())
        {
            offset = cached->second;
            return true;
        }

        std::uint64_t property = 0;
        if (FindPropertyOffset(classObject, L"Text", offset, property))
        {
            g_textOffsets[classObject] = offset;
            return true;
        }

        // The base class's offset is valid for any subclass: single inheritance puts the base's members first, so a
        // subclass cannot move `Text`. This is the second net, not the first -- the walk above now threads PropertyLinkNext
        // and does find the inherited property. Keeping it means a class whose chain we cannot walk still reports text
        // instead of silently going quiet.
        if (classObject != g_textBlockClass && g_textBlockClass != 0 && TextOffsetFor(g_textBlockClass, offset))
        {
            g_textOffsets[classObject] = offset;
            return true;
        }

        return false;
    }

    // M10c: ask the engine for the displayed string instead of reading one of the strings it keeps.
    //
    // `textData` is the FText's `TSharedRef<ITextData>` target, and `ITextData::GetDisplayString` is the virtual FText uses
    // when a widget draws -- so it answers in the game's current language, which is the whole point. Three checks before the
    // call, because a wrong slot would take the player's game down rather than refuse: the vtable must be inside the image,
    // the slot entry must be inside the image, and the call itself is guarded.
    // RX-15 M10e: UE 5.4's ITextData has more virtuals than 4.27's, so the walk looks past slot 3. Zero and one are the
    // deleting destructors and are never called.
    constexpr std::size_t kFTextSlots = 8;
    std::uint32_t g_displayStringAnswers = 0;
    // RX-15 M10e: the slot that actually answered, -1 until one has. UE 5.4 grew virtuals on `ITextData`, so the slot the
    // 4.27 table carries is a *candidate* on another build; the first slot that returns a valid FString wins and is kept.
    volatile LONG g_displayStringSlot = -1;
    std::uint32_t g_displayStringRefusals = 0;

    // A refusal and a widget whose text never changed look identical from the wire, so the reasons are counted and the
    // first few are logged. Unbounded logging is not an option: the check runs once per watched widget per scan.
    bool RefuseDisplayString(const char *why)
    {
        const std::uint32_t refusals = ++g_displayStringRefusals;
        if (refusals <= 3 || refusals % 500 == 0) Log("diag ftext [m10c]: refused the engine call (%u): %s", refusals, why);
        return false;
    }

    // **This is the check the 2026-11-20 crash needed.** A vtable slot holding the CRT's pure-virtual stub does not fault
    // when it is called: it asks UE's handler, which prints a message box and stops the process ("Pure virtual function
    // being called while application was running (GIsRunning == 1)"). The stub lives inside `.text`, so the image-extent
    // test passes it. Its shape does not vary -- `mov rax,[handler]; test rax,rax; jz +3; jmp rax` -- so it is matched.
    bool LooksLikePureVirtualStub(std::uint64_t entry)
    {
        std::uint64_t head = 0;
        std::uint64_t forward = 0;
        if (!SafeRead64(entry, head) || !SafeRead64(entry + 7, forward)) return false;
        return (head & 0xFFFFFF) == 0x058B48 && forward == 0xE0FF480374C08548;
    }

    // SEH cannot share a scope with anything that needs unwinding (C2712), and the caller builds a `std::string` for the
    // log. So the call itself lives here, with nothing but pointers in scope.
    bool CallTextGetter(const void *entry, const void *self, const void *&returned)
    {
        using GetterFn = const void *(*)(const void *);
        __try
        {
            returned = reinterpret_cast<GetterFn>(const_cast<void *>(entry))(self);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // RX-15 M10g: **the 5.4 call, in the right order.**
    //
    // M10f called the slot as `fn(self, out)` and got nothing back. That was the wrong order, and the reason is the
    // signature rather than the slot: 4.27's `ITextData::GetDisplayString` returns `const FString&`, so the answer
    // arrives in `rax` -- which is why the shipped build reads it that way. UE5 returns the `FString` **by value**, and
    // MSVC x64 returns a class with a real layout through a hidden pointer supplied by the caller: `rcx` is the buffer,
    // `rdx` is `this`. Calling that with `(self, out)` points `rcx` at the game's own FTextData, which is a write into
    // the game by definition -- it did not fault, which is worse than if it had.
    //
    // With the right order the callee's only writable pointer is ours, so the call is safe to attempt on a candidate slot
    // and the answer is validated before it is believed. The buffer is `FString`-shaped at +0 and padded well past it,
    // because a wrong slot may write a larger object than we expect.
    struct OutString
    {
        wchar_t *data;
        std::int32_t num;
        std::int32_t max;
    };

    bool CallTextGetterSret(const void *entry, void *outBuffer, const void *self)
    {
        using GetterFn = void (*)(void *, const void *);
        __try
        {
            reinterpret_cast<GetterFn>(const_cast<void *>(entry))(outBuffer, self);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // SEH cannot share a scope with anything that unwinds, so the copy lands in a caller-provided buffer and the
    // `std::wstring` is built outside.
    bool SnapshotWide(const wchar_t *data, std::size_t count, wchar_t *buffer, std::size_t capacity)
    {
        if (count > capacity) return false;
        __try
        {
            for (std::size_t at = 0; at < count; ++at)
            {
                buffer[at] = data[at];
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool ReadDisplayString(std::uint64_t textData, std::wstring &out)
    {
        // An FText's first word is a pointer to its ITextData, and UE's allocator hands back 8-aligned objects. A value
        // that is not aligned is a pointer-shaped accident, not an FText -- the first test, because it costs one AND.
        if ((textData & 7) != 0) return RefuseDisplayString("the text pointer is not 8-aligned");

        std::uint64_t vtable = 0;
        if (!SafeRead64(textData, vtable) || (vtable & 7) != 0 || vtable < g_imageBase || vtable >= g_imageBase + g_imageSize)
        {
            return RefuseDisplayString("no vtable inside the image");
        }

        // Four slots, every one of them code inside the image and every one of them a different function. A real
        // implementation overrides all four; a bogus vtable, or a class that leaves a virtual pure, repeats an address.
        std::uint64_t slots[kFTextSlots] = {};
        for (std::size_t slot = 0; slot < 4; ++slot)
        {
            if (!SafeRead64(vtable + slot * sizeof(std::uint64_t), slots[slot]) || slots[slot] < g_imageBase ||
                slots[slot] >= g_imageBase + g_imageSize)
            {
                return RefuseDisplayString("a vtable slot is outside the image");
            }
            if (slots[slot] < reinterpret_cast<std::uint64_t>(g_textBase) ||
                slots[slot] >= reinterpret_cast<std::uint64_t>(g_textBase) + g_textSize)
            {
                return RefuseDisplayString("a vtable slot is not in .text");
            }
            for (std::size_t earlier = 0; earlier < slot; ++earlier)
            {
                if (slots[earlier] == slots[slot]) return RefuseDisplayString("two vtable slots share one function");
            }
        }

        // RX-15 M10e: **on UE 5.4 this call cannot be made the way 4.27's can.** The interface grew virtuals and
        // `GetDisplayString` takes an out-parameter there, so calling it with one argument makes the callee write through
        // whatever happens to be in `rdx` -- an access violation at best, a corrupted game at worst. A fault is caught by the
        // SEH guard, but a *valid* wrong pointer would not be, which is why the scan that tried the neighbouring slots is
        // gone: a research tool does not get to mutate the game to find out. The table carries **0** for a build whose
        // convention is not derived, and this path declines instead of guessing.
        if (g_layout->itextDataGetterStyle == 2)
        {
            // M10g: the UE5 shape. The callee returns an FString by value, so it writes into a buffer **this** process owns
            // and the only pointer it can damage is ours. Both plausible slots take the same call, so both are safe to try,
            // and the answer is validated before it is believed.
            for (std::size_t slot = 2; slot <= 3 && slot < kFTextSlots; ++slot)
            {
                const std::uint64_t entry = slots[slot];
                if (LooksLikePureVirtualStub(entry)) continue;

                alignas(16) unsigned char buffer[0x100] = {};
                if (!CallTextGetterSret(reinterpret_cast<const void *>(entry), buffer, reinterpret_cast<const void *>(textData)))
                {
                    continue;
                }

                const auto *written = reinterpret_cast<const OutString *>(buffer);
                if (written->data == nullptr || written->num <= 0 || written->num > 4096 || written->max < written->num)
                {
                    continue;
                }

                wchar_t snapshot[4096] = {};
                if (!SnapshotWide(written->data, static_cast<std::size_t>(written->num - 1), snapshot, 4096))
                {
                    continue;
                }
                out.assign(snapshot);
                if (++g_displayStringAnswers <= 3)
                {
                    Log("diag ftext [m10g]: hidden-return slot %zu answered (%u of 3 logged): \"%s\"", slot,
                        g_displayStringAnswers, ToUtf8(out).c_str());
                }
                return true;
            }
            return RefuseDisplayString("no slot answered through a hidden return pointer (RX-15 M10g)");
        }

        if (g_layout->itextDataGetDisplayStringSlot == 0)
        {
            return RefuseDisplayString("this build's GetDisplayString convention is not derived (RX-15 M10f)");
        }

        const std::uint64_t entry = slots[g_layout->itextDataGetDisplayStringSlot];
        if (LooksLikePureVirtualStub(entry)) return RefuseDisplayString("the slot holds the pure-virtual stub");

        const void *returned = nullptr;
        if (!CallTextGetter(reinterpret_cast<const void *>(entry), reinterpret_cast<const void *>(textData), returned))
        {
            return RefuseDisplayString("the call faulted");
        }

        if (returned == nullptr) return RefuseDisplayString("the call returned no string");
        if (!ReadStringAt(reinterpret_cast<std::uint64_t>(returned), out)) return RefuseDisplayString("the answer is not a string");

        // The first three answers, so a capture proves which path produced each text instead of leaving it to trust.
        if (++g_displayStringAnswers <= 3)
        {
            Log("diag ftext [m10c]: engine GetDisplayString answered (%u of 3 logged): \"%s\"", g_displayStringAnswers,
                ToUtf8(out).c_str());
        }
        return true;
    }

    // Reads the widget's FText and then the string inside it at the offset the M6 probe measured. Every step is guarded, so
    // a widget built by a different path reports as unreadable rather than taking the game down.
    //
    // The outcome is a value, not a bool, because the first run conflated two very different results under one
    // "(empty or unreadable)": a widget whose text is legitimately empty and a widget whose offset is wrong. Those have
    // opposite fixes, so the reason has to be visible.
    enum class WidgetText
    {
        Ok,
        NoProperty,
        NoFText,
        Empty,      // count == 1, i.e. a terminator and nothing else
        BadShape,
    };

    WidgetText ReadWidgetText(std::uint64_t object, std::uint64_t classObject, std::wstring &out)
    {
        out.clear();
        std::uint32_t offset = 0;
        if (!TextOffsetFor(classObject, offset)) return WidgetText::NoProperty;

        std::uint64_t textData = 0;
        if (!SafeRead64(object + offset, textData) || textData == 0) return WidgetText::NoFText;

        // M10c: ask the engine first. `textData` is the FText's TSharedRef<ITextData> target, and GetDisplayString is the
        // call the widget itself makes, so it answers in the game's current language.
        if (ReadDisplayString(textData, out)) return WidgetText::Ok;

        // The measured FString at +0x28, on both builds now: 5.4's was measured in M10g by the probe reading three debug HUD
        // widgets, which returned the panel's own on-screen strings. This is the path that produces text, so it runs even
        // though the engine call is tried first and refuses on 5.4. Its known limit is M10b's: it returns the source string,
        // so a localized build shows the source culture here while the screen shows the display culture.
        if (g_layout->ftextStringOffset == 0) return WidgetText::BadShape;
        const std::uint64_t stringAt = textData + g_layout->ftextStringOffset;
        std::uint32_t count = 0;
        if (!SafeRead32(stringAt + 8, count)) return WidgetText::BadShape;
        if (count == 1) return WidgetText::Empty;
        return ReadStringAt(stringAt, out) ? WidgetText::Ok : WidgetText::BadShape;
    }

    const char *ReasonOf(WidgetText outcome)    {
        switch (outcome)
        {
        case WidgetText::NoProperty: return "no Text property on the class";
        case WidgetText::NoFText: return "null FText";
        case WidgetText::Empty: return "empty (count == 1)";
        case WidgetText::BadShape: return "not an FString shape";
        case WidgetText::Ok: break;
        }
        return "read";
    }

    // --- milestone 7: panel identity and visibility ---------------------------------------------------------------------

    // Two more facts, both from the property chain. `UWidget::Visibility` is an ESlateVisibility, so one byte. `UWidget::Slot`
    // is the *reverse* link to the panel that owns the widget, and `UPanelSlot::Parent` names that panel -- which is where
    // the Lua tap got `LabelBox/SubtitleLabel` while the shim was still printing the widget tree's own name.
    struct WidgetFacts
    {
        std::uint32_t visibilityOffset = 0;
        bool visibilityKnown = false;
        std::uint32_t slotOffset = 0;
        bool slotKnown = false;
    };

    std::unordered_map<std::uint64_t, WidgetFacts> g_widgetFacts;          // widget class -> offsets
    std::unordered_map<std::uint64_t, std::uint32_t> g_slotParentOffsets;  // UPanelSlot class -> Parent offset

    const WidgetFacts &WidgetFactsFor(std::uint64_t classObject)
    {
        const auto cached = g_widgetFacts.find(classObject);
        if (cached != g_widgetFacts.end()) return cached->second;

        WidgetFacts facts;
        std::uint64_t property = 0;
        facts.visibilityKnown = FindPropertyOffset(classObject, L"Visibility", facts.visibilityOffset, property);
        facts.slotKnown = FindPropertyOffset(classObject, L"Slot", facts.slotOffset, property);
        return g_widgetFacts.emplace(classObject, facts).first->second;
    }

    // ESlateVisibility: Visible 0, Collapsed 1, Hidden 2, HitTestInvisible 3, SelfHitTestInvisible 4. The last two are drawn
    // but not clickable, so they are rendered for our purposes; only Collapsed and Hidden are not. Named rather than
    // written as "!= 1 && != 2" so the log can say which state a skipped widget was in.
    const char *VisibilityName(std::uint32_t value)
    {
        switch (value)
        {
        case 0: return "Visible";
        case 1: return "Collapsed";
        case 2: return "Hidden";
        case 3: return "HitTestInvisible";
        case 4: return "SelfHitTestInvisible";
        default: return "unknown";
        }
    }

    bool IsRendered(std::uint32_t visibility)
    {
        return visibility != 1 && visibility != 2;
    }

    bool ReadVisibility(std::uint64_t object, std::uint64_t classObject, std::uint32_t &value)
    {
        const auto &facts = WidgetFactsFor(classObject);
        if (!facts.visibilityKnown) return false;
        std::uint32_t raw = 0;
        if (!SafeRead32(object + facts.visibilityOffset, raw)) return false;
        // One byte, so mask: reading the whole word keeps the read aligned and the enum is not the only thing there.
        value = raw & 0xFF;
        return true;
    }

    // Widget -> owning panel. Bounded at the caller; each hop is two reads plus one cached property lookup.
    bool OwningPanel(std::uint64_t object, std::uint64_t classObject, std::uint64_t &panel, std::uint64_t &panelClass)
    {
        panel = 0;
        panelClass = 0;

        const auto &facts = WidgetFactsFor(classObject);
        if (!facts.slotKnown) return false;

        std::uint64_t slot = 0;
        if (!SafeRead64(object + facts.slotOffset, slot) || slot == 0) return false;

        std::uint64_t slotClass = 0;
        if (!SafeRead64(slot + g_layout->classPrivateOffset, slotClass) || slotClass == 0) return false;

        std::uint32_t parentOffset = 0;
        const auto cached = g_slotParentOffsets.find(slotClass);
        if (cached != g_slotParentOffsets.end())
        {
            parentOffset = cached->second;
        }
        else
        {
            std::uint64_t property = 0;
            if (!FindPropertyOffset(slotClass, L"Parent", parentOffset, property)) return false;
            g_slotParentOffsets[slotClass] = parentOffset;
        }

        std::uint64_t parent = 0;
        if (!SafeRead64(slot + parentOffset, parent) || parent == 0) return false;

        panel = parent;
        SafeRead64(parent + g_layout->classPrivateOffset, panelClass);
        return true;
    }

    // The immediate owning widget, skipping the widget tree itself (which is not a UWidget and is not a panel anyone wants
    // in an id). This is the `ParentName/WidgetName` shape the tap printed, and the shape WIRE.md carries.
    bool OwningWidgetName(std::uint64_t object, std::uint64_t classObject, std::wstring &panelName)
    {
        panelName.clear();
        std::uint64_t panel = 0;
        std::uint64_t panelClass = 0;
        for (int hop = 0; hop < 4; ++hop)
        {
            if (!OwningPanel(object, classObject, panel, panelClass)) return false;

            std::wstring name;
            if (!ResolveObjectName(panel, name)) return false;
            if (name != L"WidgetTree")
            {
                panelName = name;
                return true;
            }

            object = panel;
            classObject = panelClass;
        }
        return false;
    }

    std::wstring PanelId(std::uint64_t object, std::uint64_t classObject, const std::wstring &ownName)
    {
        std::wstring panelName;
        if (!OwningWidgetName(object, classObject, panelName)) return ownName;
        return panelName + L"/" + ownName;
    }

    // A child of a collapsed panel is still `Visible` itself, so checking only the widget's own enum is not the filter
    // WIRE.md section 1 asks for. Measured: 8 of 862 hidden by own enum where the tap skipped roughly 836 per tick -- the two
    // numbers were never the same quantity. This walks up until the chain ends, so "on screen" means every ancestor agrees.
    bool IsEffectivelyVisible(std::uint64_t object, std::uint64_t classObject)
    {
        for (int hop = 0; hop < 8; ++hop)
        {
            std::uint32_t visibility = 0;
            // A class whose Visibility cannot be found is not known to be visible, so it is not emitted. Refusing is the safe
            // direction: a missing line is silence, an invented one is a sentence from an options menu.
            if (!ReadVisibility(object, classObject, visibility)) return false;
            if (!IsRendered(visibility)) return false;

            std::uint64_t panel = 0;
            std::uint64_t panelClass = 0;
            if (!OwningPanel(object, classObject, panel, panelClass)) return true;
            object = panel;
            classObject = panelClass;
        }
        return true;
    }

    // Logged once per watched widget, because the chain is the evidence: it shows the panel the tap named and every level
    // above it, so a wrong hop is visible rather than hidden inside an id.
    void LogPanelChain(const char *when, std::uint64_t object, std::uint64_t classObject, const std::wstring &ownName)
    {
        std::string chain = ToUtf8(ownName);
        std::uint64_t current = object;
        std::uint64_t currentClass = classObject;
        for (int hop = 0; hop < 8; ++hop)
        {
            std::uint64_t panel = 0;
            std::uint64_t panelClass = 0;
            if (!OwningPanel(current, currentClass, panel, panelClass)) break;

            std::wstring panelName;
            if (!ResolveObjectName(panel, panelName)) break;
            chain = ToUtf8(panelName) + " <- " + chain;
            current = panel;
            currentClass = panelClass;
        }

        std::uint32_t visibility = 0;
        const bool visibleKnown = ReadVisibility(object, classObject, visibility);
        Log("diag panel [%s]: %s   (visibility %s)",
            when,
            chain.c_str(),
            visibleKnown ? VisibilityName(visibility) : "unknown");
    }

    // --- milestone 8: the wire ------------------------------------------------------------------------------------------

    // WIRE.md section 1: one JSON object per line, UTF-8, no BOM, newline-terminated. The shim contributes facts only --
    // panel, widget, text -- and no judgement. Everything about what those facts *mean* lives in core, so a
    // second engine costs a second shim and not a second classifier.
    HANDLE g_wire = INVALID_HANDLE_VALUE;
    // RX-13: WIRE.md section 7. The pipe is the live sink; the file below is what a session with no receiver writes.
    llt::tap::PipeSink g_wireSink;
    std::uint32_t g_wireSeq = 0;
    std::uint32_t g_wireTick = 0;     // one wire tick per scan: every read in a scan came from a single pass
    std::uint32_t g_wireUnnamed = 0;  // refused: an object that answers no name has no identity to attribute text to
    ULONGLONG g_wireStarted = 0;

    bool OpenWire()
    {
        // Truncated, not appended: the file is one session's capture, and two sessions sharing a file would hand the
        // Classifier a tick sequence that never happened.
        g_wire = OpenDocumentFile(L"llt-unreal-shim.jsonl", GENERIC_WRITE, FILE_SHARE_READ, CREATE_ALWAYS);
        g_wireStarted = GetTickCount64();
        return g_wire != INVALID_HANDLE_VALUE;
    }

    // Only what JSON requires. UTF-8 high bytes are legal raw in a JSON string and WIRE.md says UTF-8, so re-encoding them as
    // \uXXXX would be a second way to lose the `ř` the M6 run proved we can carry.
    std::string JsonEscape(const std::string &utf8)
    {
        std::string escaped;
        escaped.reserve(utf8.size() + 8);
        for (const char character : utf8)
        {
            switch (character)
            {
            case '"': escaped += "\\\""; break;
            case '\\': escaped += "\\\\"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default:
                if (static_cast<unsigned char>(character) < 0x20)
                {
                    char buffer[8] = {};
                    _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "\\u%04X", static_cast<unsigned char>(character));
                    escaped += buffer;
                }
                else
                {
                    escaped += character;
                }
                break;
            }
        }
        return escaped;
    }

    void EmitRaw(const std::wstring &panel, const std::wstring &widget, const std::wstring &text)
    {
        // WIRE.md: an empty text is the absence of an event, not an event saying nothing.
        if (text.empty()) return;

        // WIRE.md section 1 asks for the widget's own name as its identity. `None` is what UE prints for an empty FName, and
        // every dead or zeroed object answers it -- so two unrelated widgets would share one identity and the ladder could
        // pair them. Measured on the first live driver run, 2026-11-20: 70 of 612 verdicts carried `None/None`, with text
        // read out of memory that was no longer a widget. Refusing is the safe direction, the same rule as a visibility the
        // shim cannot read.
        if (widget.empty() || widget == L"None")
        {
            ++g_wireUnnamed;
            return;
        }

        char line[4096] = {};
        const int length = _snprintf_s(line,
                                       sizeof(line),
                                       _TRUNCATE,
                                       "{\"v\":1,\"kind\":\"raw\",\"seq\":%u,\"tick\":%u,\"t\":%llu,\"engine\":\"unreal\","
                                       "\"panel\":\"%s\",\"widget\":\"%s\",\"text\":\"%s\"}\n",
                                       ++g_wireSeq,
                                       g_wireTick,
                                       GetTickCount64() - g_wireStarted,
                                       JsonEscape(ToUtf8(panel)).c_str(),
                                       JsonEscape(ToUtf8(widget)).c_str(),
                                       JsonEscape(ToUtf8(text)).c_str());
        if (length <= 0) return;

        AcquireSRWLockExclusive(&g_logLock);
        // `Write` answers false only when no receiver is listening, which is the one case that falls back to the file.
        // A drop caused by a slow receiver is still a pipe write; duplicating it into the file would make one session
        // look like two.
        if (!g_wireSink.Write(line, static_cast<std::size_t>(length)) && g_wire != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            WriteFile(g_wire, line, static_cast<DWORD>(length), &written, nullptr);
        }
        ReleaseSRWLockExclusive(&g_logLock);
    }

    // One chunked pass over every live object. The arithmetic is M3's, repeated here so M5 does not have to build its own
    // idea of where the array is; it only ever runs after M2 succeeded and M3 found the class object.
    template <typename Visit>
    void ForEachObject(Visit &&visit)
    {
        if (g_objectArray == 0) return;

        const auto tuObjectArray = g_objectArray + llt::shim::kObjObjectsOffset;
        std::uint64_t chunkTable = 0;
        std::uint32_t numElements = 0;
        if (!SafeRead64(tuObjectArray + llt::shim::kObjectsOffset, chunkTable) || chunkTable == 0) return;
        if (!SafeRead32(tuObjectArray + llt::shim::kNumElementsOffset, numElements)) return;

        std::uint64_t chunk = 0;
        std::uint32_t chunkIndex = 0xFFFFFFFFu;
        for (std::uint32_t index = 0; index < numElements; ++index)
        {
            const auto chunkSlot = index >> 16;
            if (chunkSlot != chunkIndex)
            {
                chunkIndex = chunkSlot;
                if (!SafeRead64(chunkTable + static_cast<std::uint64_t>(chunkSlot) * sizeof(std::uint64_t), chunk) ||
                    chunk == 0)
                {
                    return;
                }
            }

            std::uint64_t object = 0;
            if (!SafeRead64(chunk + static_cast<std::uint64_t>(index & 0xFFFF) * llt::shim::kItemStride, object) ||
                object == 0)
            {
                continue;
            }

            visit(index, object);
        }
    }

    // Walks the class chain once per class and caches the verdict for every class on it, so a subclass that has 200
    // instances costs one walk, not 200. A chain that never reaches a class with a null SuperStruct is not a class chain,
    // so it refuses rather than walking a garbage pointer to depth 64 and calling the result "not a text widget".
    int ClassifyClass(std::uint64_t classObject)
    {
        if (classObject == 0) return kKindUnknown;

        const auto cached = g_classKind.find(classObject);
        if (cached != g_classKind.end()) return cached->second;

        std::vector<std::uint64_t> chain;
        std::uint64_t current = classObject;
        int kind = kKindNotText;
        for (std::size_t depth = 0; depth < kMaxSuperChain; ++depth)
        {
            chain.push_back(current);

            if (current == g_textBlockClass)
            {
                kind = kKindTextBlock;
                break;
            }
            if (current == g_richTextBlockClass)
            {
                kind = kKindRichTextBlock;
                break;
            }

            const auto known = g_classKind.find(current);
            if (known != g_classKind.end())
            {
                kind = known->second;
                break;
            }

            std::uint64_t super = 0;
            if (!SafeRead64(current + g_layout->superStructOffset, super) || super == 0) break;
            current = super;
        }

        for (const auto visited : chain) g_classKind[visited] = kind;
        return kind;
    }

    // UClass objects are the objects whose ClassPrivate *is* the M3 class object, so both names are found by walking the
    // array we already hold. The package is checked too: the Lua tap hooked /Script/UMG.TextBlock, and a game class that
    // happens to share the name in another package is not the same class.
    bool FindTextWidgetClasses(const char *when)
    {
        if (g_classObject == 0)
        {
            Log("diag widgets [%s]: no class object from M3, cannot tell a UClass from an instance", when);
            return false;
        }

        const auto started = GetTickCount64();
        std::uint32_t classesVisited = 0;
        std::uint32_t textBlocks = 0;
        std::uint32_t richTextBlocks = 0;

        ForEachObject([&](std::uint32_t, std::uint64_t object) {
            std::uint64_t classPrivate = 0;
            if (!SafeRead64(object + g_layout->classPrivateOffset, classPrivate) || classPrivate != g_classObject) return;
            ++classesVisited;

            std::wstring name;
            if (!ResolveObjectName(object, name)) return;
            if (name != L"TextBlock" && name != L"RichTextBlock") return;

            std::wstring outerName;
            std::uint64_t outer = 0;
            if (SafeRead64(object + g_layout->outerPrivateOffset, outer) && outer != 0) ResolveObjectName(outer, outerName);

            const bool inUmg = outerName == L"/Script/UMG";
            Log("diag widgets [%s]: a class named \"%s\" at 0x%llX in package \"%s\"%s",
                when,
                ToUtf8(name).c_str(),
                object,
                ToUtf8(outerName).c_str(),
                inUmg ? "" : " (not UMG, ignored)");
            if (!inUmg) return;

            if (name == L"TextBlock")
            {
                ++textBlocks;
                g_textBlockClass = object;
            }
            else
            {
                ++richTextBlocks;
                g_richTextBlockClass = object;
            }
        });

        Log("diag widgets [%s]: %u UClass object(s) scanned, TextBlock found %u, RichTextBlock found %u, %llu ms",
            when,
            classesVisited,
            textBlocks,
            richTextBlocks,
            GetTickCount64() - started);

        if (textBlocks != 1 || richTextBlocks != 1)
        {
            Log("diag widgets [%s]: M5 REFUSED: expected exactly one TextBlock and one RichTextBlock in /Script/UMG",
                when);
            g_textBlockClass = 0;
            g_richTextBlockClass = 0;
            return false;
        }

        Log("diag widgets [%s]: M5 class gate PASSED: TextBlock class 0x%llX, RichTextBlock class 0x%llX",
            when,
            g_textBlockClass,
            g_richTextBlockClass);
        return true;
    }

    // A widget is created empty and its text is set afterwards, so reading text once at the moment a widget appears measures
    // nothing -- the first run reported every `SubtitleLabel` as empty for exactly that reason. The widgets that matter are
    // therefore remembered and re-read on every scan, and a change is logged. That is the same shape M7 will put on the wire.
    struct WatchedWidget
    {
        std::uint64_t object;
        std::uint64_t classObject;
        std::wstring text;
    };

    std::vector<WatchedWidget> g_watched;
    std::unordered_set<std::uint64_t> g_nameChecked;   // widget pointers whose name has been examined once
    // M10: every text widget is watched, not only the ones whose name looks like a caption.
    //
    // The first version admitted only names containing `subtitle` or `speaker`, which is a **classification**, and WIRE.md
    // §1 forbids exactly that in the shim ("classify nothing" is the rule the whole split depends on). It also cost a
    // measurement: on 2026-11-19 the game ran in Japanese, the shim scanned 862 text widgets, and not one CJK character
    // reached the wire -- because the five watched widgets were a menu's decorative labels and every Japanese string on
    // screen belonged to widgets the filter had thrown away. The core has rung 2 and rung 3 for this; the shim supplies
    // facts.
    //
    // A scene measured 1,262 text widgets, so 4096 leaves room for a busy one. Each entry costs one guarded FText read per
    // scan, which measured 0 ms for five; the scan cost is logged either way.
    constexpr std::size_t kMaxWatched = 4096;

    // Counts the live text widgets and names any that are new since the last scan. The id shape matches what the Lua tap
    // printed -- OuterName/WidgetName -- so the two logs can be read side by side without translation. Returns the count,
    // which is what tells the caller whether the UI exists yet.
    std::uint32_t ScanTextWidgets(const char *when, bool reportNewWidgets)
    {
        if (g_textBlockClass == 0 || g_richTextBlockClass == 0)
        {
            Log("diag widgets [%s]: the two text classes are not located, nothing to filter", when);
            return 0;
        }

        const auto started = GetTickCount64();
        std::uint32_t visited = 0;
        std::uint32_t textBlocks = 0;
        std::uint32_t richTextBlocks = 0;
        std::uint32_t unknownClass = 0;
        std::uint32_t rendered = 0;
        std::uint32_t notRendered = 0;
        struct NewWidget
        {
            std::uint64_t object;
            std::uint64_t classObject;
            int kind;
        };
        std::vector<NewWidget> newWidgets;
        // Every text widget this walk saw alive. The watch list holds raw pointers, and the game destroys widgets mid-scene
        // (a cutscene tears its HUD down), so membership here is the liveness test the watch loop needs.
        std::unordered_set<std::uint64_t> liveWidgets;

        ForEachObject([&](std::uint32_t, std::uint64_t object) {
            ++visited;

            std::uint64_t classPrivate = 0;
            if (!SafeRead64(object + g_layout->classPrivateOffset, classPrivate) || classPrivate == 0)
            {
                ++unknownClass;
                return;
            }

            const int kind = ClassifyClass(classPrivate);
            if (kind == kKindTextBlock) ++textBlocks;
            else if (kind == kKindRichTextBlock) ++richTextBlocks;
            else if (kind == kKindUnknown) ++unknownClass;
            if (kind <= 0) return;

            liveWidgets.insert(object);

            // Counted by effective visibility, not own enum: that is the quantity the tap's skipped_invisible reports.
            if (IsEffectivelyVisible(object, classPrivate)) ++rendered;
            else ++notRendered;

            if (reportNewWidgets && static_cast<int>(newWidgets.size()) < kMaxNewWidgetsPerScan &&
                g_newWidgetLines < kMaxNewWidgetLines && g_seenWidgets.insert(object).second)
            {
                newWidgets.push_back({object, classPrivate, kind});
                ++g_newWidgetLines;
            }

            // Name each widget exactly once per session and watch every one of them. A class default object is the only
            // exclusion, and it is not a judgement about content: its text is empty by construction, so it can never
            // produce an event.
            if (g_watched.size() < kMaxWatched && g_nameChecked.insert(object).second)
            {
                std::wstring name;
                if (ResolveObjectName(object, name) && !IsClassDefaultObjectName(name))
                {
                    g_watched.push_back({object, classPrivate, std::wstring()});
                    // The panel chain is only printed for the handful of widgets whose names look like a caption; it is a
                    // log-space aid for reading M7's identity work, not a filter on what is watched.
                    if (IsTextWidgetNameInteresting(name))
                    {
                        LogPanelChain(when, object, classPrivate, name);
                    }
                }
            }
        });

        const std::uint32_t total = textBlocks + richTextBlocks;
        const auto elapsed = GetTickCount64() - started;

        // **The crash fix, 2026-11-20.** A destroyed widget's pointer stayed in the watch list, and every later scan read
        // the memory that used to hold it. On a cutscene the read reached something that was not an FText, the call through
        // its vtable landed on the pure-virtual stub, and UE stopped the game with a message box. The walk above visits
        // exactly the live objects, so pruning against it makes the list's whole claim -- "this pointer is a widget" --
        // true again. The name cache is pruned with it, or an address the engine recycles would never be watched again.
        const std::size_t watchedBefore = g_watched.size();
        g_watched.erase(std::remove_if(g_watched.begin(),
                                       g_watched.end(),
                                       [&](const WatchedWidget &watched) {
                                           if (liveWidgets.find(watched.object) != liveWidgets.end()) return false;
                                           g_nameChecked.erase(watched.object);
                                           return true;
                                       }),
                        g_watched.end());
        if (g_watched.size() != watchedBefore)
        {
            Log("diag watch [%s]: dropped %zu dead widget(s), %zu still watched",
                when,
                watchedBefore - g_watched.size(),
                g_watched.size());
        }

        // One line per scan, and a scan that finds the same count is the same fact -- except at a scheduled scan, where the
        // count is the measurement even when it did not move.
        if (total != g_lastTextCount || reportNewWidgets)
        {
            g_lastTextCount = total;
            Log("diag widgets [%s]: %u text widget(s) (%u TextBlock, %u RichTextBlock) among %u object(s), %u unknown "
                "class pointer(s), %llu ms",
                when,
                total,
                textBlocks,
                richTextBlocks,
                visited,
                unknownClass,
                elapsed);

            // The number M7 exists to produce, and M8 filters on. `skipped_invisible` in the tap's own STAT line is the same
            // quantity, so the two tools can be compared directly instead of "looks about right".
            Log("diag widgets [%s]: %u of %u rendered after ancestry, %u hidden", when, rendered, total, notRendered);
        }

        for (const auto &widget : newWidgets)
        {
            std::wstring name;
            std::wstring outerName;
            std::wstring text;
            std::uint64_t outer = 0;
            if (!ResolveObjectName(widget.object, name)) continue;
            if (SafeRead64(widget.object + g_layout->outerPrivateOffset, outer) && outer != 0)
            {
                ResolveObjectName(outer, outerName);
            }

            const WidgetText outcome = ReadWidgetText(widget.object, widget.classObject, text);
            const bool hasText = outcome == WidgetText::Ok;
            std::uint32_t visibility = 0;
            const bool visibleKnown = ReadVisibility(widget.object, widget.classObject, visibility);
            Log("diag widgets [%s]: new %s %s/%s %s = %s",
                when,
                widget.kind == kKindRichTextBlock ? "RichTextBlock" : "TextBlock",
                ToUtf8(outerName).c_str(),
                ToUtf8(name).c_str(),
                visibleKnown ? VisibilityName(visibility) : "visibility unknown",
                hasText ? ToUtf8(L"\"" + text + L"\"").c_str() : ReasonOf(outcome));
        }

        // The watches are the measurement: a widget whose text changed is the thing this whole milestone exists to produce.
        ++g_wireTick;
        for (auto &watched : g_watched)
        {
            std::wstring text;
            if (ReadWidgetText(watched.object, watched.classObject, text) != WidgetText::Ok) continue;
            if (text == watched.text) continue;
            watched.text = text;

            std::wstring name;
            if (!ResolveObjectName(watched.object, name)) continue;
            // M10b: for the widgets whose on-screen text is known to be Japanese, dump where the strings in the FText
            // actually are. Bounded, so a whole scene costs a handful of lines.
            if (IsM10bName(name)) DumpFTextLayout(watched.object, watched.classObject, name);
            // M10: no name filter here. Every visible text is a fact for the core to judge; a shim that picks the captions
            // is a shim that has to be re-tested per game, and the 2026-11-19 Japanese session is what that costs.
            if (IsClassDefaultObjectName(name)) continue;

            // The id is the panel plus the widget, and whether it is on screen, all three from reflection. A line that
            // cannot name its panel says so instead of printing a bare widget name that looks like an id.
            const std::wstring id = PanelId(watched.object, watched.classObject, name);
            std::uint32_t visibility = 0;
            const bool visibleKnown = ReadVisibility(watched.object, watched.classObject, visibility);
            Log("diag text [%s]: %s (%s) = \"%s\"",
                when,
                ToUtf8(id).c_str(),
                visibleKnown ? VisibilityName(visibility) : "visibility unknown",
                ToUtf8(text).c_str());

            // WIRE.md section 1. Only what is on screen: a collapsed dialogue box keeps its last line, and emitting that
            // would put a stale caption in front of the translator. Suppression is the cache above, which WIRE.md allows;
            // classification is not done here at all.
            if (!IsEffectivelyVisible(watched.object, watched.classObject)) continue;

            std::wstring panelName;
            OwningWidgetName(watched.object, watched.classObject, panelName);
            EmitRaw(panelName, name, text);
        }

        return total;
    }

    // --- milestone 6: read FText ---------------------------------------------------------------------------------------

    // Where `UTextBlock::Text` sits is *read*, not assumed. UStruct keeps a chain of FProperty objects (PropertyLink 0x70),
    // and each one carries its own name (FField::NamePrivate 0x28) and its own offset (FProperty::Offset_Internal 0x4C).
    // All four are in the reflection dump for this build, so the answer is a fact about the running game rather than a
    // number copied from a wiki -- and it keeps working for subclasses, which is the point.
    constexpr int kMaxPropertiesWalked = 4000;

    bool FindPropertyOffset(std::uint64_t classObject, const wchar_t *wanted, std::uint32_t &offset, std::uint64_t &property)
    {
        offset = 0;
        property = 0;
        if (classObject == 0) return false;

        std::uint64_t current = 0;
        if (!SafeRead64(classObject + g_layout->propertyLinkOffset, current) || current == 0) return false;

        for (int step = 0; current != 0 && step < kMaxPropertiesWalked; ++step)
        {
            std::uint64_t packed = 0;
            std::uint32_t propertyOffset = 0;
            if (!SafeRead64(current + g_layout->fieldNamePrivateOffset, packed)) return false;
            if (!SafeRead32(current + g_layout->propertyOffsetInternalOffset, propertyOffset)) return false;

            std::wstring name;
            if (ResolveFName(static_cast<std::uint32_t>(packed), static_cast<std::uint32_t>(packed >> 32), name) &&
                name == wanted)
            {
                offset = propertyOffset;
                property = current;
                return true;
            }

            if (!SafeRead64(current + g_layout->propertyLinkNextOffset, current)) return false;
        }
        return false;
    }

    // An FString is three words: a wchar_t pointer, a count and a capacity. The count includes the terminator and can never
    // exceed the capacity, which is what makes a candidate checkable rather than merely plausible -- and then the content
    // has to match what is on screen, which is the check that actually matters.
    bool ReadStringAt(std::uint64_t address, std::wstring &out)
    {
        out.clear();

        std::uint64_t data = 0;
        std::uint32_t count = 0;
        std::uint32_t capacity = 0;
        if (!SafeRead64(address, data) || data == 0) return false;
        if (!SafeRead32(address + 8, count) || !SafeRead32(address + 12, capacity)) return false;
        if (count <= 1 || count > capacity || capacity > 0x40000) return false;

        const std::size_t length = count - 1 < 256 ? count - 1 : 256;
        std::wstring text;
        text.reserve(length);
        for (std::size_t index = 0; index < length; ++index)
        {
            std::uint32_t word = 0;
            if (!SafeRead32(data + index * sizeof(wchar_t), word)) return false;
            const auto character = static_cast<wchar_t>(word & 0xFFFF);
            if (character == L'\0') break;
            text.push_back(character);
        }

        if (text.empty()) return false;
        out = text;
        return true;
    }

    // --- M10b: where the displayed string actually lives ----------------------------------------------------------
    //
    // Measured 2026-11-19: the FText read succeeds and returns the designer's placeholder (`Primary title`) while the same
    // widget draws `第1章 遥かなる故郷`, and the wire carries no CJK at all. So the question is not whether the read works,
    // it is which of the FText's internals holds the culture-resolved string. The honest way to answer that is to look:
    // dump the three FText words, follow the two that are pointers, and print every offset inside them that has a valid
    // FString shape. One run then says whether the Japanese is at a different offset (read it there) or nowhere in the
    // object (it is in the localization manager, and the engine call is the only way).
    constexpr std::size_t kFTextLayoutWindow = 0x80;
    constexpr std::uint32_t kMaxFTextDumps = 8;
    std::uint32_t g_ftextDumps = 0;

    bool IsM10bName(const std::wstring &name)
    {
        std::wstring lower;
        lower.reserve(name.size());
        for (const wchar_t character : name) lower.push_back(static_cast<wchar_t>(towlower(character)));

        // The four names the Japanese main-menu screenshot pins down: the chapter card reads `Primary title` / `Side title`
        // in the placeholder and `第1章` / `遥かなる故郷` on screen, and the two title labels are the same shape.
        return lower.find(L"primarytitle") != std::wstring::npos || lower.find(L"sidetitle") != std::wstring::npos ||
               lower.find(L"ashtexttitle") != std::wstring::npos || lower.find(L"titlelabel") != std::wstring::npos;
    }

    void DumpFTextLayout(std::uint64_t object, std::uint64_t classObject, const std::wstring &name)
    {
        if (g_ftextDumps >= kMaxFTextDumps) return;

        std::uint32_t offset = 0;
        std::uint64_t property = 0;
        if (!FindPropertyOffset(classObject, L"Text", offset, property)) return;
        ++g_ftextDumps;

        const std::uint64_t ftext = object + offset;
        std::uint64_t words[3] = {};
        for (int index = 0; index < 3; ++index)
        {
            SafeRead64(ftext + index * 8, words[index]);
        }

        Log("diag ftext [m10b]: %s FText at 0x%llX words %016llX %016llX %016llX (what the read returned: see diag text)",
            ToUtf8(name).c_str(), ftext, words[0], words[1], words[2]);

        for (int which = 0; which < 2; ++which)
        {
            const std::uint64_t base = words[which];
            if (base == 0) continue;

            Log("diag ftext [m10b]:   walking word %d -> 0x%llX", which, base);
            for (std::size_t at = 0; at + 16 <= kFTextLayoutWindow; at += 8)
            {
                std::wstring candidate;
                if (!ReadStringAt(base + at, candidate)) continue;
                Log("diag ftext [m10b]:     +0x%02zX = \"%s\"", at, ToUtf8(candidate).c_str());
            }
        }
    }

    bool IsTextWidgetNameInteresting(const std::wstring &name)
    {
        // Case-insensitive on purpose: the dialogue widget in this game is `SubtitleLabel` but the credits/other screens use
        // `AshTextSubTitle`, and the capital T would have missed it.
        //
        // M10: this is no longer a filter on what the shim watches or emits -- it only decides which widgets get their panel
        // chain printed, because that log is for reading M7's identity work by eye. The name-based selection it used to do
        // was a classification, and it hid every Japanese string on a Japanese screen (2026-11-19).
        std::wstring lower;
        lower.reserve(name.size());
        for (const wchar_t character : name) lower.push_back(static_cast<wchar_t>(towlower(character)));

        return lower.find(L"subtitle") != std::wstring::npos || lower.find(L"speaker") != std::wstring::npos;
    }

    bool IsClassDefaultObjectName(const std::wstring &name)    {
        // `Default__<Class>` is the class default object's name. Its text is empty by definition, so watching it measures
        // nothing -- the only exclusion the shim still makes, and it is about the widget's kind, not about its content.
        constexpr std::wstring_view prefix = L"default__";
        if (name.size() < prefix.size()) return false;
        for (std::size_t i = 0; i < prefix.size(); ++i)
        {
            if (towlower(name[i]) != prefix[i]) return false;
        }
        return true;
    }

    void ProbeFText(const char *when)
    {
        if (g_textBlockClass == 0)
        {
            Log("diag text [%s]: no TextBlock class, nothing to read", when);
            return;
        }

        std::uint32_t textOffset = 0;
        std::uint64_t textProperty = 0;
        if (!FindPropertyOffset(g_textBlockClass, L"Text", textOffset, textProperty))
        {
            Log("diag text [%s]: M6 REFUSED: the TextBlock class has no property named \"Text\" in its PropertyLink chain",
                when);
            return;
        }

        Log("diag text [%s]: TextBlock property \"Text\" at offset 0x%X (FProperty 0x%llX), FText is 0x%zX bytes",
            when,
            textOffset,
            textProperty,
            g_layout->ftextSize);

        // Prefer the dialogue widgets; fall back to whatever the first three live widgets are, so a menu screen still
        // produces evidence. Class default objects are skipped: their text is empty by definition, so a probe that lands on
        // one measures nothing -- which is exactly what the first run did, picking `Default__TextBlock` and
        // `Default__AshTextBlock` and reporting "no FString shape" for both.
        std::vector<std::pair<std::uint64_t, std::wstring>> candidates;
        std::vector<std::pair<std::uint64_t, std::wstring>> others;
        ForEachObject([&](std::uint32_t, std::uint64_t object) {
            std::uint64_t classPrivate = 0;
            if (!SafeRead64(object + g_layout->classPrivateOffset, classPrivate)) return;
            if (ClassifyClass(classPrivate) != kKindTextBlock) return;

            std::wstring name;
            if (!ResolveObjectName(object, name)) return;
            if (name.rfind(L"Default__", 0) == 0) return;
            (IsTextWidgetNameInteresting(name) ? candidates : others).emplace_back(object, name);
            if (others.size() >= 3 && !candidates.empty()) return;
        });

        const auto &chosen = !candidates.empty() ? candidates : others;
        if (chosen.empty())
        {
            Log("diag text [%s]: no TextBlock instance reached the probe", when);
            return;
        }

        for (std::size_t pick = 0; pick < chosen.size() && pick < 3; ++pick)
        {
            const auto object = chosen[pick].first;
            const std::uint64_t ftext = object + textOffset;

            std::uint64_t words[3] = {};
            const bool wordsRead = SafeRead64(ftext, words[0]) && SafeRead64(ftext + 8, words[1]) &&
                                   SafeRead64(ftext + 16, words[2]);
            Log("diag text [%s]: \"%s\" at 0x%llX, FText at 0x%llX: %s %016llX %016llX %016llX",
                when,
                ToUtf8(chosen[pick].second).c_str(),
                object,
                ftext,
                wordsRead ? "words" : "UNREADABLE",
                words[0],
                words[1],
                words[2]);
            if (!wordsRead) continue;

            // The probe window is deliberately dumb: try every 8-byte alignment inside the pointee and report every shape
            // that validates. Guessing which one is the string and only printing that would hide the evidence.
            const std::uint64_t data = words[0];
            int found = 0;
            for (std::size_t probe = 0; probe + 0x10 <= llt::shim::kFTextProbeWindow; probe += 8)
            {
                std::wstring text;
                if (!ReadStringAt(data + probe, text)) continue;
                Log("diag text [%s]:   pointee 0x%llX + 0x%02zX: \"%s\"", when, data, probe, ToUtf8(text).c_str());
                if (++found == 6) break;
            }
            if (found == 0) Log("diag text [%s]:   pointee 0x%llX: no FString shape in the first 0x%zX bytes",
                                when, data, llt::shim::kFTextProbeWindow);

            // The measured answer, printed the same way every other read will take it: this line is what M6b depends on.
            // Skipped when the table says the offset was never measured for this build.
            std::wstring measured;
            if (g_layout->ftextStringOffset != 0 && ReadStringAt(data + g_layout->ftextStringOffset, measured))
            {
                Log("diag text [%s]:   at +0x%zX: \"%s\"",
                    when,
                    g_layout->ftextStringOffset,
                    ToUtf8(measured).c_str());
            }
        }

        Log("diag text [%s]: M6 probe complete", when);
    }

    // --- game-thread tick --------------------------------------------------------------------------------------------

    using PeekMessageW_t = BOOL(WINAPI *)(LPMSG, HWND, UINT, UINT, UINT);

    PeekMessageW_t g_originalPeekMessage = nullptr;
    volatile LONG g_ticks = 0;
    DWORD g_firstThread = 0;

    // The object array is mutated by the engine. Reading it from our own thread would be a race, so the search runs here,
    // inside the game-thread tick, once, after the engine has settled. It was tick 60 at first, which was wrong twice
    // over: ticks arrive slower than assumed at the main menu, so the search had not run when the diagnostics were read,
    // and nothing about the tick count makes 60 more settled than 5 -- the game is already past engine init when we
    // attach. Five gives the hook time to settle and the run is long enough to be readable.
    constexpr LONG kSearchAtTick = 5;

    // Walking a second time, later in the same session, is the only way to answer the open question from M3: the UClass
    // count came out 3881 against the tool's 3882. If the numbers move between two walks that is a live count and a
    // one-off is unremarkable; if they are identical, the missing class is a real discrepancy and needs a different
    // explanation. Either answer is a measurement.
    constexpr LONG kSecondWalkAtTick = 6000;
    volatile LONG g_searchStarted = 0;
    volatile LONG g_secondWalkStarted = 0;

    // Every 300 ticks is roughly once every few seconds at frame rate, which is fine for a UI that changes on a dialogue
    // beat rather than per frame.
    //
    // There is deliberately NO cap on how many scans happen. A cap was right while this was a probe (it kept the log from
    // becoming a wall), but a capture that stops after 60 scans stops watching mid-scene: the first real wire replay showed
    // 5 events in one tick and no LINE, because the scan loop had already retired before the dialogue began.
    constexpr LONG kWidgetScanEveryTicks = 300;
    // M10: the heartbeat is also the measurement for "does the pump stall when the window is unfocused?" -- at 3000 ticks
    // a 4-minute silence and a stopped hook look identical, at 600 (ten seconds at frame rate) they do not. This is a
    // research tool; the extra line every ten seconds is cheap and the question is not answerable without it.
    constexpr LONG kTickHeartbeatTicks = 600;
    // Naming every widget that appears is useful once, then it is noise; the text feed is the part that keeps running.
    constexpr LONG kReportNewWidgetsEveryScans = 20;
    volatile LONG g_widgetScans = 0;

    BOOL WINAPI PeekMessageWHook(LPMSG message, HWND window, UINT filterMin, UINT filterMax, UINT remove)
    {
        const LONG tick = InterlockedIncrement(&g_ticks);

        if (tick == 1)
        {
            g_firstThread = GetCurrentThreadId();
            Log("diag tick: first tick on thread %lu", g_firstThread);
        }
        else if (tick <= kMaxTicksLogged && GetCurrentThreadId() != g_firstThread)
        {
            // Multiple threads poke the message queue. Only the one that keeps coming back is the game thread.
            Log("diag tick: thread %lu also calls PeekMessageW", GetCurrentThreadId());
        }
        else if (tick % kTickHeartbeatTicks == 0 || tick <= 5)
        {
            // WIRE.md section 7: a line dropped because the receiver was not draining is counted, and the count is a
            // diagnostic. A silent drop would look exactly like a line the game never said.
            Log("diag tick: %ld ticks, thread %lu, wire %llu line(s) through the pipe, %llu dropped, %lu refused for no name",
                tick, g_firstThread, static_cast<unsigned long long>(g_wireSink.Written()),
                static_cast<unsigned long long>(g_wireSink.Dropped()), g_wireUnnamed);
        }

        if (tick == kSearchAtTick && InterlockedExchange(&g_searchStarted, 1) == 0)
        {
            // This blocks the game thread for the duration of the scan; the elapsed time is logged so the cost is a number
            // rather than a worry.
            const auto started = GetTickCount64();
            Log("diag search: starting on the game thread, thread %lu", GetCurrentThreadId());
            LocateObjectArray();
            FindObjectArrayByStructure();
            WalkObjects("first");
            ReportNames();
            FindTextWidgetClasses("first");
            ScanTextWidgets("first", true);
            Log("diag search: finished in %llu ms of game-thread time", GetTickCount64() - started);
        }

        // The widget list is the thing M6 reads, and it is not static: the UI is built as the game loads, so the count at
        // tick 5 says nothing about the count at the main menu. Scheduled scans make that movement a number in the log.
        if (tick > kSearchAtTick && tick % kWidgetScanEveryTicks == 0 && GetCurrentThreadId() == g_firstThread)
        {
            const LONG scan = InterlockedIncrement(&g_widgetScans);
            const std::uint32_t total = ScanTextWidgets("live", scan % kReportNewWidgetsEveryScans == 0);

            // The probe waits for the first scan that actually has a widget, because at tick 5 there is nothing to read and
            // probing an empty list would only prove that 0 == 0.
            if (!g_textProbeDone && total > 0)
            {
                g_textProbeDone = true;
                ProbeFText("live");
            }
        }

        if (tick == kSecondWalkAtTick && InterlockedExchange(&g_secondWalkStarted, 1) == 0)
        {
            const auto started = GetTickCount64();
            WalkObjects("second, same session");
            ReportNames();
            ScanTextWidgets("second, same session", true);
            Log("diag walk [second]: took %llu ms", GetTickCount64() - started);
        }

        return g_originalPeekMessage(message, window, filterMin, filterMax, remove);
    }

    bool InstallTick()
    {
        // user32 is already loaded in any windowed game; asking for it here keeps the dependency explicit.
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr)
        {
            Log("diag tick: user32.dll is not loaded, cannot take a tick");
            return false;
        }

        void *target = reinterpret_cast<void *>(GetProcAddress(user32, "PeekMessageW"));
        if (target == nullptr)
        {
            Log("diag tick: PeekMessageW not found");
            return false;
        }

        if (MH_Initialize() != MH_OK)
        {
            Log("diag tick: MH_Initialize failed");
            return false;
        }

        if (MH_CreateHook(target, reinterpret_cast<void *>(&PeekMessageWHook),
                          reinterpret_cast<void **>(&g_originalPeekMessage)) != MH_OK)
        {
            Log("diag tick: MH_CreateHook failed");
            return false;
        }

        if (MH_EnableHook(target) != MH_OK)
        {
            Log("diag tick: MH_EnableHook failed");
            return false;
        }

        Log("diag tick: PeekMessageW hooked at %p", target);
        return true;
    }

    DWORD WINAPI Worker(void *)
    {
        if (!OpenLog())
        {
            return 1;
        }

        Log("--- LltUnrealShim attached, pid %lu ---", GetCurrentProcessId());
        DumpImageLayout();
        // WIRE.md's channel gets its own file, opened here so a missing file is an attach-time fact rather than a mystery at
        // the end of a session. Diagnostics stay in llt-unreal-shim.log and never travel on the wire.
        const bool fileOpen = OpenWire();
        Log("diag wire: WIRE.md section 7 -- the pipe is \\\\.\\pipe\\llt-game-tap when a receiver is listening, "
            "otherwise %%USERPROFILE%%\\Documents\\llt-unreal-shim.jsonl (%s)",
            fileOpen ? "capture file open" : "capture file REFUSED; diagnostics only when no receiver is up");
        InstallTick();
        Log("diag: M1/M2 deferred to the game thread at tick %ld (this thread must not read engine memory)", kSearchAtTick);
        return 0;
    }
}

BOOL APIENTRY DllMain(const HMODULE module, const DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        // DllMain must not do real work: loader lock is held while it runs.
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (thread != nullptr)
        {
            CloseHandle(thread);
        }
    }
    return TRUE;
}
