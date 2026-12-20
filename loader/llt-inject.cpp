// RX-5: injects a DLL into a running process, so the tap needs no doorstop and no game restart.
//
//   llt-inject.exe <pid | process-name> <full path to a dll>
//   llt-inject.exe WH40KRT LltTap.Native.dll
//
// Deliberately the smallest thing that works: OpenProcess, write the path, CreateRemoteThread on LoadLibraryW, wait,
// then free the allocation. No proxy DLL, no file in the game folder, no IAT patching, no manual mapping.
//
// Research only. Single-player games the owner owns; never an online title or anything with anti-cheat (D-07).

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string>

static DWORD FindProcessId(const wchar_t* name)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) { return 0; }

    PROCESSENTRY32W entry = { sizeof(entry) };
    DWORD found = 0;
    if (Process32FirstW(snapshot, &entry))
    {
        do
        {
            if (_wcsicmp(entry.szExeFile, name) == 0) { found = entry.th32ProcessID; break; }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 3)
    {
        fwprintf(stderr, L"usage: llt-inject.exe <pid | process-name> <dll>\n");
        return 2;
    }

    DWORD pid = 0;
    if (iswdigit(argv[1][0])) { pid = wcstoul(argv[1], nullptr, 10); }
    if (pid == 0)
    {
        // Accept both "WH40KRT" and "WH40KRT.exe": the toolhelp entry always carries the extension.
        pid = FindProcessId(argv[1]);
        if (pid == 0 && wcsstr(argv[1], L".exe") == nullptr)
        {
            std::wstring withExtension = std::wstring(argv[1]) + L".exe";
            pid = FindProcessId(withExtension.c_str());
        }
    }
    if (pid == 0)
    {
        fwprintf(stderr, L"no process matched '%s'\n", argv[1]);
        return 3;
    }

    wchar_t fullDll[MAX_PATH] = {};
    if (GetFullPathNameW(argv[2], MAX_PATH, fullDll, nullptr) == 0 || GetFileAttributesW(fullDll) == INVALID_FILE_ATTRIBUTES)
    {
        fwprintf(stderr, L"dll not found: %s\n", argv[2]);
        return 4;
    }

    HANDLE process = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE,
        FALSE, pid);
    if (process == nullptr)
    {
        fwprintf(stderr, L"OpenProcess(%lu) failed: %lu (same bitness? elevated game?)\n", pid, GetLastError());
        return 5;
    }

    const size_t bytes = (wcslen(fullDll) + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote == nullptr)
    {
        fwprintf(stderr, L"VirtualAllocEx failed: %lu\n", GetLastError());
        CloseHandle(process);
        return 6;
    }

    if (!WriteProcessMemory(process, remote, fullDll, bytes, nullptr))
    {
        fwprintf(stderr, L"WriteProcessMemory failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(process);
        return 7;
    }

    // LoadLibraryW lives at the same address in both processes: kernel32 is mapped per boot, not per process.
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE loadLibrary =
        reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(kernel32, "LoadLibraryW"));
    if (loadLibrary == nullptr)
    {
        fwprintf(stderr, L"LoadLibraryW not found\n");
        return 8;
    }

    HANDLE thread = CreateRemoteThread(process, nullptr, 0, loadLibrary, remote, 0, nullptr);
    if (thread == nullptr)
    {
        fwprintf(stderr, L"CreateRemoteThread failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(process);
        return 9;
    }

    WaitForSingleObject(thread, 15000);
    DWORD module = 0;
    GetExitCodeThread(thread, &module);

    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    CloseHandle(process);

    if (module == 0)
    {
        fwprintf(stderr, L"LoadLibrary returned 0: the target could not load %s (missing dependency? x86 game?)\n", fullDll);
        return 10;
    }

    wprintf(L"injected %s into pid %lu\n", fullDll, pid);
    return 0;
}
