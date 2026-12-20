// RX-13: the Win32 half of `detect`, moved out of `AdapterProbe.cpp` so the probe and the driver collect the same
// evidence instead of growing two copies of it. Read-only, like the probe: query rights, a module snapshot, a folder
// listing and the exe's version resource. Nothing is injected, allocated or written in another process.
#pragma once

#include "TapAdapter.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace llt::tap::win32
{
    struct Collected
    {
        ProcessImage image;
        std::uint32_t pid = 0;     // 0 when the image was read from an install with no game running
        std::string exeDir;        // the folder the executable itself sits in, before the root walk
        std::size_t truncated = 0; // paths dropped at the cap: a verdict on a truncated list is not a verdict
    };

    // "Train-Win64-Shipping", "Train-Win64-Shipping.exe" or a pid. Returns 0 when nothing matches.
    std::uint32_t FindPid(const std::string &name, std::string &foundName);

    // Fills an image from a running process. `error` is one actionable line when it cannot.
    bool DescribeRunningProcess(std::uint32_t pid, Collected &out, std::string &error);

    // Fills an image from a game executable on disk, with no game running.
    bool DescribeInstall(const std::string &exePathUtf8, Collected &out, std::string &error);

    // True when that module file name is loaded in the process. Used for WIRE.md section 7's "already loaded": a second
    // LoadLibrary returns the existing handle and runs no DllMain, so attaching twice is a false success.
    bool IsModuleLoaded(std::uint32_t pid, const std::string &moduleName);
} // namespace llt::tap::win32
