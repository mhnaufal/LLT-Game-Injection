#include "SigScan.h"

#include <cstdio>
#include <cstring>

namespace llt::shim::sig
{
    namespace
    {
        int HexDigit(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }
    }

    bool Parse(const std::string &text, Pattern &out, std::string &why)
    {
        out.bytes.clear();
        out.required.clear();

        std::size_t i = 0;
        while (i < text.size())
        {
            if (text[i] == ' ' || text[i] == '\t')
            {
                ++i;
                continue;
            }
            if (i + 1 >= text.size())
            {
                why = "odd digit count near the end";
                return false;
            }
            if (text[i] == '?' && text[i + 1] == '?')
            {
                out.bytes.push_back(0);
                out.required.push_back(false);
                i += 2;
                continue;
            }
            const int high = HexDigit(text[i]);
            const int low = HexDigit(text[i + 1]);
            if (high < 0 || low < 0)
            {
                why = std::string("not hex: ") + text.substr(i, 2);
                return false;
            }
            out.bytes.push_back(static_cast<std::uint8_t>((high << 4) | low));
            out.required.push_back(true);
            i += 2;
        }

        if (out.bytes.empty())
        {
            why = "empty pattern";
            return false;
        }
        return true;
    }

    std::vector<const std::uint8_t *> FindAll(const std::uint8_t *begin, std::size_t size, const Pattern &pattern)
    {
        std::vector<const std::uint8_t *> hits;
        const std::size_t length = pattern.Length();
        if (length == 0 || size < length)
        {
            return hits;
        }

        // A required byte that appears nowhere means no match, so the scan starts from a fixed anchor rather than
        // comparing at every byte.
        std::size_t anchor = 0;
        while (anchor < length && !pattern.required[anchor]) ++anchor;
        if (anchor == length)
        {
            return hits;
        }

        const std::uint8_t anchorByte = pattern.bytes[anchor];
        for (std::size_t i = 0; i + length <= size; ++i)
        {
            if (begin[i + anchor] != anchorByte) continue;

            bool match = true;
            for (std::size_t k = 0; k < length; ++k)
            {
                if (pattern.required[k] && begin[i + k] != pattern.bytes[k])
                {
                    match = false;
                    break;
                }
            }
            if (match) hits.push_back(begin + i);
        }
        return hits;
    }

    std::vector<Site> FindAgreeingSite(const std::uint8_t *begin,
                                      std::size_t size,
                                      const Pattern &pattern,
                                      std::uint64_t rvaOfBegin,
                                      std::size_t firstDisp,
                                      std::size_t secondDisp)
    {
        std::vector<Site> sites;
        for (const auto *hit : FindAll(begin, size, pattern))
        {
            const std::uint64_t rvaOfHit = rvaOfBegin + static_cast<std::uint64_t>(hit - begin);
            const auto first = TargetFromDisp(hit + firstDisp, rvaOfHit + firstDisp);
            const auto second = TargetFromDisp(hit + secondDisp, rvaOfHit + secondDisp);
            if (first != second) continue;

            sites.push_back(Site{hit, first});
        }
        return sites;
    }

    std::uint64_t TargetFromDisp(const std::uint8_t *disp, std::uint64_t rva_of_disp)
    {
        std::int32_t value = 0;
        std::memcpy(&value, disp, sizeof(value));
        const std::int64_t target = static_cast<std::int64_t>(rva_of_disp) + 4 + value;
        return static_cast<std::uint64_t>(target);
    }

    bool IsRipRelativeModRm(std::uint8_t modrm)
    {
        return (modrm & 0xC7) == 0x05;
    }
}

// --- console tool ----------------------------------------------------------------------------------------------------
//
// Kept in this file so the scanner the shim links is literally the scanner that derived the signature. Compiled twice by
// build.ps1: once into the DLL, once into out\llt-sigscan.exe with this define.
#ifdef LLT_SIGSCAN_MAIN

#include <windows.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
    struct Section
    {
        std::string name;
        std::uint32_t va = 0;
        std::uint32_t rawSize = 0;
        std::uint32_t rawOffset = 0;
    };

    struct Image
    {
        std::vector<std::uint8_t> raw;
        std::vector<Section> sections;
        std::uint64_t base = 0;

        const Section *Text() const
        {
            for (const auto &section : sections)
            {
                if (section.name == ".text") return &section;
            }
            return nullptr;
        }

        // RVA of a byte inside a section, where `index` is an offset from the start of the section's raw data -- which is
        // what a pointer difference against the section base produces. Subtracting rawOffset here instead put every
        // resolved target 0x600 too low on Last Train Home (.text is file offset 0x600, virtual 0x1000).
        std::uint64_t RvaOf(const Section &section, std::size_t index) const
        {
            return static_cast<std::uint64_t>(section.va) + index;
        }

        const Section *SectionOf(std::uint64_t rva) const
        {
            for (const auto &section : sections)
            {
                if (rva >= section.va && rva < static_cast<std::uint64_t>(section.va) + section.rawSize) return &section;
            }
            return nullptr;
        }
    };

    bool LoadImage(const char *path, Image &image, std::string &why)
    {
        HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            why = "cannot open " + std::string(path);
            return false;
        }

        LARGE_INTEGER size = {};
        GetFileSizeEx(file, &size);
        image.raw.resize(static_cast<std::size_t>(size.QuadPart));

        DWORD read = 0;
        const bool ok = ReadFile(file, image.raw.data(), static_cast<DWORD>(image.raw.size()), &read, nullptr) != 0;
        CloseHandle(file);
        if (!ok || read != image.raw.size())
        {
            why = "short read";
            return false;
        }

        auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(image.raw.data());
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        {
            why = "no MZ header";
            return false;
        }
        auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(image.raw.data() + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
        {
            why = "not PE32+";
            return false;
        }

        image.base = nt->OptionalHeader.ImageBase;
        auto *section = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        {
            Section entry;
            char name[9] = {};
            std::memcpy(name, section->Name, 8);
            entry.name = name;
            entry.va = section->VirtualAddress;
            entry.rawSize = section->SizeOfRawData;
            entry.rawOffset = section->PointerToRawData;
            if (entry.rawOffset == 0 || static_cast<std::size_t>(entry.rawOffset) + entry.rawSize > image.raw.size()) continue;
            image.sections.push_back(entry);
        }
        return true;
    }

    void PrintBytes(const std::uint8_t *at, std::size_t count)
    {
        for (std::size_t i = 0; i < count; ++i) std::printf("%02X ", at[i]);
    }

    // Byte offsets of the two loads inside Last Train Home's GObjects accessor. The accessor is
    //   sub rsp,28 / mov rax,[slot] / test rax,rax / jnz / lea rdx,X / lea rcx,[slot] / call init / mov rax,[slot] /
    //   add rsp,28 / ret
    // so the first disp32 starts at byte 3 and the last at byte 34.
    constexpr std::size_t kAccessorFirstDisp = 3;
    constexpr std::size_t kAccessorLastDisp = 34;

    // Lists every RIP-relative operand in .text whose target is `wanted`. This is how a signature is derived: the offsets
    // are not guessed, they are computed from the four bytes the instruction already contains.
    int RefsMode(const char *path, std::uint64_t wanted)
    {
        Image image;
        std::string why;
        if (!LoadImage(path, image, why))
        {
            std::printf("error: %s\n", why.c_str());
            return 2;
        }
        const Section *text = image.Text();
        if (text == nullptr)
        {
            std::printf("error: no .text\n");
            return 2;
        }

        std::printf("image %s base 0x%llX .text rva 0x%X raw 0x%X size 0x%X\n",
                    path, image.base, text->va, text->rawOffset, text->rawSize);
        std::printf("looking for RIP-relative references to RVA 0x%llX\n\n", wanted);

        int hits = 0;
        const std::uint8_t *begin = image.raw.data() + text->rawOffset;
        for (std::size_t d = 3; d + 4 <= text->rawSize; ++d)
        {
            // bytes[d] starts a disp32 only when the preceding byte is a RIP-relative ModRM.
            if (!llt::shim::sig::IsRipRelativeModRm(begin[d - 1])) continue;
            if (llt::shim::sig::TargetFromDisp(begin + d, image.RvaOf(*text, d)) != wanted) continue;

            const std::uint8_t rex = begin[d - 3];
            const std::uint8_t opcode = begin[d - 2];
            const bool rexW = rex == 0x48 || rex == 0x4C;
            if (!rexW) continue; // 32-bit operands on x64 are not how a 64-bit global is addressed

            const char *kind = "other";
            switch (opcode)
            {
            case 0x8D: kind = "lea"; break;
            case 0x8B: kind = "mov"; break;
            case 0x89: kind = "mov-store"; break;
            case 0x3B: kind = "cmp"; break;
            case 0x39: kind = "cmp-store"; break;
            default: break;
            }

            const std::size_t start = d - 3;
            std::printf("[%2d] %-9s instr rva 0x%06llX  ", ++hits, kind, image.RvaOf(*text, start));
            PrintBytes(begin + start, 7);
            std::printf(" | next: ");
            PrintBytes(begin + start + 7, 16);
            std::printf("\n");
        }

        std::printf("\n%d reference(s)\n", hits);
        return hits > 0 ? 0 : 1;
    }

    // Ranks lazy-init accessors by how many call sites target them.
    //
    // Nothing here guesses an offset: a call is E8 followed by a rel32, and the slot each accessor loads is computed from
    // its own disp32. The ranking is a measurement over the binary, and it carries a prediction that can fail: GObjects
    // is the hottest global in Unreal (every UObject allocation and index-to-object goes through its accessor), so it
    // must rank at or near the top. Rank alone is not proof -- GMalloc is also hot, which is why the ranking has to be
    // paired with a structural check at runtime before it is trusted.
    int CallersMode(const char *path, std::uint64_t expected, std::size_t topCount)
    {
        Image image;
        std::string why;
        if (!LoadImage(path, image, why))
        {
            std::printf("error: %s\n", why.c_str());
            return 2;
        }
        const Section *text = image.Text();
        if (text == nullptr)
        {
            std::printf("error: no .text\n");
            return 2;
        }
        const std::uint8_t *begin = image.raw.data() + text->rawOffset;

        // mov rax,[slot] / test rax,rax / jnz / lea rdx,X / lea rcx,[slot] / call init / mov rax,[slot] / add rsp,28 /
        // ret. No prologue in the pattern: this function is entered without `sub rsp`, so anchoring on one missed it
        // entirely rather than matching the wrong thing.
        llt::shim::sig::Pattern accessor;
        if (!llt::shim::sig::Parse(
                "48 8B 05 ?? ?? ?? ?? 48 85 C0 75 1A 48 8D 15 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? "
                "48 8B 05 ?? ?? ?? ?? 48 83 C4 28 C3",
                accessor,
                why))
        {
            std::printf("error: bad accessor pattern: %s\n", why.c_str());
            return 2;
        }

        std::vector<llt::shim::sig::Site> accessors;
        for (const auto *hit : llt::shim::sig::FindAll(begin, text->rawSize, accessor))
        {
            const auto rvaHit = text->va + static_cast<std::uint64_t>(hit - begin);
            const auto first = llt::shim::sig::TargetFromDisp(hit + 3, rvaHit + 3);
            const auto last = llt::shim::sig::TargetFromDisp(hit + 34, rvaHit + 34);
            if (first != last) continue; // the two loads must be the same global
            accessors.push_back(llt::shim::sig::Site{hit, first});
        }

        std::unordered_map<std::uint64_t, std::size_t> callers;
        for (std::size_t i = 0; i + 5 <= text->rawSize; ++i)
        {
            if (begin[i] != 0xE8) continue;
            std::int32_t rel = 0;
            std::memcpy(&rel, begin + i + 1, sizeof(rel));
            const auto target = static_cast<std::int64_t>(text->va + i) + 5 + rel;
            if (target < text->va || target >= static_cast<std::int64_t>(text->va) + text->rawSize) continue;
            ++callers[static_cast<std::uint64_t>(target)];
        }

        struct Ranked
        {
            std::uint64_t accessorRva = 0;
            std::uint64_t slotRva = 0;
            std::size_t calls = 0;
        };
        std::vector<Ranked> ranked;
        for (const auto &site : accessors)
        {
            const auto rva = text->va + static_cast<std::uint64_t>(site.at - begin);

            // Call sites target the function entry, which sits a few bytes before the first load. Attribute each accessor
            // the best caller count found in the prologue window rather than at the load itself.
            std::size_t best = 0;
            for (std::uint64_t back = 0; back <= 32 && rva >= back; ++back)
            {
                const auto found = callers.find(rva - back);
                if (found != callers.end() && found->second > best) best = found->second;
            }
            ranked.push_back(Ranked{rva, site.target, best});
        }
        std::sort(ranked.begin(), ranked.end(), [](const Ranked &a, const Ranked &b) { return a.calls > b.calls; });

        std::printf("%zu accessor(s), %zu with at least one caller\n\n", ranked.size(), callers.size());
        std::printf("rank  callers  accessor rva  slot rva\n");
        for (std::size_t i = 0; i < ranked.size() && i < topCount; ++i)
        {
            const auto &row = ranked[i];
            std::printf("%4zu  %7zu  0x%08llX    0x%08llX%s\n",
                        i + 1,
                        row.calls,
                        row.accessorRva,
                        row.slotRva,
                        row.slotRva == expected ? "  <-- expected slot" : "");
        }

        if (expected != 0)
        {
            for (std::size_t i = 0; i < ranked.size(); ++i)
            {
                if (ranked[i].slotRva != expected) continue;
                std::printf("\nexpected slot 0x%llX ranks %zu of %zu by caller count\n", expected, i + 1, ranked.size());
                return 0;
            }
            std::printf("\nFAIL: expected slot 0x%llX is not in the accessor list\n", expected);
            return 1;
        }
        return 0;
    }

    // Hex and ASCII for a window of the image, so a signature can be read off real bytes instead of recalled.
    int DumpMode(const char *path, std::uint64_t rva, std::size_t count)
    {
        Image image;
        std::string why;
        if (!LoadImage(path, image, why))
        {
            std::printf("error: %s\n", why.c_str());
            return 2;
        }
        const Section *section = image.SectionOf(rva);
        if (section == nullptr || section->rawSize == 0)
        {
            std::printf("error: RVA 0x%llX is not in a section with file data\n", rva);
            return 2;
        }

        const std::size_t offset = static_cast<std::size_t>(rva - section->va);
        const std::uint8_t *at = image.raw.data() + section->rawOffset + offset;
        for (std::size_t i = 0; i < count; i += 16)
        {
            const std::size_t row = count - i < 16 ? count - i : 16;
            std::printf("0x%08llX  ", rva + i);
            PrintBytes(at + i, row);
            for (std::size_t pad = row; pad < 16; ++pad) std::printf("   ");
            std::printf(" ");
            for (std::size_t k = 0; k < row; ++k)
            {
                const auto value = at[i + k];
                std::printf("%c", value >= 0x20 && value < 0x7F ? static_cast<char>(value) : '.');
            }
            std::printf("\n");
        }
        return 0;
    }

    int ScanMode(const char *path, const std::string &patternText, std::uint64_t expected, bool requireAgreement)
    {
        Image image;
        std::string why;
        if (!LoadImage(path, image, why))
        {
            std::printf("error: %s\n", why.c_str());
            return 2;
        }
        const Section *text = image.Text();
        if (text == nullptr)
        {
            std::printf("error: no .text\n");
            return 2;
        }

        llt::shim::sig::Pattern pattern;
        if (!llt::shim::sig::Parse(patternText, pattern, why))
        {
            std::printf("error: bad pattern: %s\n", why.c_str());
            return 2;
        }

        const std::uint8_t *begin = image.raw.data() + text->rawOffset;
        std::vector<llt::shim::sig::Site> sites;
        if (requireAgreement)
        {
            sites = llt::shim::sig::FindAgreeingSite(
                begin, text->rawSize, pattern, text->va, kAccessorFirstDisp, kAccessorLastDisp);
        }
        else
        {
            for (const auto *hit : llt::shim::sig::FindAll(begin, text->rawSize, pattern))
            {
                const auto rvaOfHit = image.RvaOf(*text, static_cast<std::size_t>(hit - begin));
                llt::shim::sig::Site site;
                site.at = hit;
                site.target = llt::shim::sig::TargetFromDisp(hit + 3, rvaOfHit + 3);
                sites.push_back(site);
            }
        }

        std::printf("pattern %s%s -> %zu candidate(s)\n",
                    patternText.c_str(), requireAgreement ? " (same-target)" : "", sites.size());
        for (const auto &site : sites)
        {
            const auto offset = static_cast<std::size_t>(site.at - begin);
            std::printf("   code rva 0x%06llX -> global RVA 0x%llX\n", image.RvaOf(*text, offset), site.target);
        }

        if (sites.size() != 1)
        {
            std::printf("%s\n", sites.empty() ? "FAIL: no match" : "FAIL: not unique");
            return 1;
        }

        if (expected != 0)
        {
            const bool ok = sites.front().target == expected;
            std::printf("%s expected 0x%llX\n", ok ? "PASS: resolves to" : "FAIL: resolves elsewhere,", expected);
            return ok ? 0 : 1;
        }
        return 0;
    }
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::printf(
            "usage:\n"
            "  llt-sigscan refs <exe> <target-rva-hex>          list RIP-relative references to an RVA\n"
            "  llt-sigscan scan <exe> <pattern> [expected-rva]  count matches, resolve the first disp, compare\n"
            "  llt-sigscan accessor <exe> <pattern> [expected]   same, but keep only candidates whose operand at byte\n"
            "                                                   3 and byte 34 resolve to one global (the lazy-init\n"
            "                                                   accessor shape)\n"
            "  llt-sigscan callers <exe> [expected-slot-rva]    rank lazy-init accessors by caller count\n"
            "  llt-sigscan dump <exe> <rva> [count]             hex and ASCII for a window of the image\n");
        return 2;
    }

    const std::string mode = argv[1];
    if (mode == "refs" && argc >= 4)
    {
        return RefsMode(argv[2], std::strtoull(argv[3], nullptr, 16));
    }
    if (mode == "scan" && argc >= 4)
    {
        return ScanMode(argv[2], argv[3], argc >= 5 ? std::strtoull(argv[4], nullptr, 16) : 0, false);
    }
    if (mode == "accessor" && argc >= 4)
    {
        return ScanMode(argv[2], argv[3], argc >= 5 ? std::strtoull(argv[4], nullptr, 16) : 0, true);
    }
    if (mode == "callers" && argc >= 3)
    {
        return CallersMode(argv[2], argc >= 4 ? std::strtoull(argv[3], nullptr, 16) : 0, 30);
    }
    if (mode == "dump" && argc >= 4)
    {
        return DumpMode(argv[2], std::strtoull(argv[3], nullptr, 16), argc >= 5 ? std::strtoul(argv[4], nullptr, 10) : 64);
    }

    std::printf("error: unknown mode or missing argument\n");
    return 2;
}

#endif
