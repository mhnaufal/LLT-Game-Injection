// RX-14's other half: fill a `ProcessImage` from a live process and print the adapter decision.
//
// This is one of the two files on this branch that call Win32, and it is built as its own program (`adapterprobe.exe`)
// so the contract and its tests stay dependency-free: `TapAdapter.cpp` never sees a handle. The collection itself lives
// in `ProcessImageWin32.cpp`, because RX-13's driver asks the same question of the same process and a second copy of
// these rules is a second way to refuse a game that works.
//
// It is read-only and needs no privilege the owner does not already have: `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)`
// plus a module snapshot of a same-user process. It does not inject, allocate, patch or write anything -- the same
// evidence `loader/llt-inject.exe` will act on, collected without acting.
//
//   adapterprobe.exe <process name or pid> [-v]
//
// The reason it exists rather than "the tests cover it": a described image is a claim about a game, and the first thing
// a real image can do is contradict it. `-v` prints what was collected, so a wrong refusal is a list to read instead of
// a verdict to argue with.
#include "ProcessImageWin32.h"

#include <cstdio>
#include <cstring>
#include <string>

int main(const int argc, char **argv)
{
    if (argc < 2)
    {
        std::printf("usage: adapterprobe.exe <process name or pid> [-v]\n"
                    "       adapterprobe.exe -path <game executable> [-v]   (no game running: reads the install only)\n");
        return 2;
    }
    const bool verbose = argc > 2 && std::strcmp(argv[argc - 1], "-v") == 0;

    llt::tap::win32::Collected collected;
    std::string error;

    if (std::strcmp(argv[1], "-path") == 0)
    {
        if (argc < 3)
        {
            std::printf("adapterprobe: -path needs an executable path\n");
            return 2;
        }
        if (!llt::tap::win32::DescribeInstall(argv[2], collected, error))
        {
            std::printf("adapterprobe: %s\n", error.c_str());
            return 1;
        }
    }
    else
    {
        std::string foundName;
        const std::uint32_t pid = llt::tap::win32::FindPid(argv[1], foundName);
        if (pid == 0)
        {
            std::printf("adapterprobe: no process matches '%s'\n", argv[1]);
            return 1;
        }
        if (!llt::tap::win32::DescribeRunningProcess(pid, collected, error))
        {
            std::printf("adapterprobe: %s\n", error.c_str());
            return 1;
        }
    }

    const llt::tap::ProcessImage &image = collected.image;
    const llt::tap::Match match = llt::tap::Detect(image);
    std::printf("%s\n", llt::tap::DiagnosticLine(match, image).c_str());
    if (!collected.exeDir.empty() && !image.installDir.empty() && collected.exeDir != image.installDir)
    {
        std::printf("adapterprobe: the exe is not at the root it was judged by (%s)\n", image.installDir.c_str());
    }
    if (collected.truncated > 0)
    {
        // A refusal caused by a truncated list is not a refusal: it is a probe that stopped looking.
        std::printf("adapterprobe: %zu path(s) dropped at the cap; the verdict above did not see them\n", collected.truncated);
    }

    if (verbose)
    {
        std::printf("adapterprobe: pid %lu, %zu module(s), %zu path(s)\n", collected.pid, image.modules.size(),
            image.files.size());
        for (const std::string &module : image.modules)
        {
            std::printf("  module %s\n", module.c_str());
        }
        for (const std::string &file : image.files)
        {
            std::printf("  path   %s\n", file.c_str());
        }
    }
    return match.outcome == llt::tap::Outcome::Claimed ? 0 : 3;
}