// RX-11 M1: signature scanning, our own, no UE4SS AOB helper.
//
// Two callers share this:
//   * the shim, which must find a global in the running process by pattern;
//   * llt-sigscan.exe, which derives those patterns from the exe on disk, without launching the game.
//
// Deliberately free of Windows headers: a scanner over a plain buffer is testable offline, and the PE walking lives in
// the console tool where reading a file is allowed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace llt::shim::sig
{
    // Pattern syntax: "48 8B 05 ?? ?? ?? ?? 48 85 C0" - two hex digits per byte, "??" for any byte.
    struct Pattern
    {
        std::vector<std::uint8_t> bytes;
        std::vector<bool> required; // false where the text was "??"

        std::size_t Length() const { return bytes.size(); }
    };

    // A candidate and the global it refers to.
    struct Site
    {
        const std::uint8_t *at = nullptr;
        std::uint64_t target = 0;
    };

    // "48 8D 05 ?? ?? ?? ?? 48" - two hex digits per byte, "??" for a wildcard.
    bool Parse(const std::string &text, Pattern &out, std::string &why);

    // Every match in [begin, begin + size). Overlapping matches are all reported: a signature that needs overlapping
    // exceptions is not a signature.
    std::vector<const std::uint8_t *> FindAll(const std::uint8_t *begin, std::size_t size, const Pattern &pattern);

    // The discriminator that makes a byte pattern into a signature here. MSVC compiles every lazily initialised global
    // into the same accessor shape -- sub rsp, load, test, jnz, lea, lea, call, load, add rsp, ret -- and Last Train
    // Home's .text contains 19729 of them. What singles one out is that its first and last load resolve to the *same*
    // slot, which is a property of the addresses, not of the bytes. So: find candidates by bytes, then keep only the ones
    // whose operand at `firstDisp` and operand at `secondDisp` resolve to one target.
    std::vector<Site> FindAgreeingSite(const std::uint8_t *begin,
                                       std::size_t size,
                                       const Pattern &pattern,
                                       std::uint64_t rvaOfBegin,
                                       std::size_t firstDisp,
                                       std::size_t secondDisp);

    // A RIP-relative operand ends with a disp32, and RIP is the end of the instruction, so the target follows from the
    // four bytes alone. `rva_of_disp` is the RVA of the first of those four bytes.
    std::uint64_t TargetFromDisp(const std::uint8_t *disp, std::uint64_t rva_of_disp);

    // True when byte `*modrm` is a mod=00 rm=101 operand, which is how x64 spells "RIP-relative".
    bool IsRipRelativeModRm(std::uint8_t modrm);
}
