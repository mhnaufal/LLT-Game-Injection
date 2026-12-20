// RX-13: fills a `ProcessImage` from a live process or from an install, extracted from `AdapterProbe.cpp` unchanged in
// behaviour so the probe and `tapdriver.exe` cannot drift apart. The one addition is `IsModuleLoaded`, which is the
// "already loaded" question a driver has to ask before it injects anything.
#include "ProcessImageWin32.h"

#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

namespace llt::tap::win32
{
    namespace
    {
        std::string Utf8(const wchar_t *text)
        {
            if (text == nullptr || text[0] == L'\0')
            {
                return {};
            }
            const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
            if (needed <= 1)
            {
                return {};
            }
            std::string out(static_cast<std::size_t>(needed - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr);
            return out;
        }

        std::wstring Wide(const std::string &utf8)
        {
            if (utf8.empty())
            {
                return {};
            }
            const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
            if (needed <= 1)
            {
                return {};
            }
            std::wstring out(static_cast<std::size_t>(needed - 1), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), needed);
            return out;
        }

        bool SameNoCase(const std::string &left, const std::string &right)
        {
            if (left.size() != right.size())
            {
                return false;
            }
            for (std::size_t i = 0; i < left.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(left[i])) != std::tolower(static_cast<unsigned char>(right[i])))
                {
                    return false;
                }
            }
            return true;
        }

        void CollectModules(const std::uint32_t pid, std::vector<std::string> &modules)
        {
            const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
            if (snapshot == INVALID_HANDLE_VALUE)
            {
                return;
            }
            MODULEENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            if (Module32FirstW(snapshot, &entry) == TRUE)
            {
                do
                {
                    modules.push_back(Utf8(entry.szModule));
                } while (Module32NextW(snapshot, &entry) == TRUE);
            }
            CloseHandle(snapshot);
        }

        // The folder a tap should treat as the game's root.
        //
        // Measured, 2026-11-19: Last Train Home's real game executable is `Train\Binaries\Win64\Train-Win64-Shipping.exe`
        // and its `Engine\` folder is at `LastTrainHome\Engine\` -- three levels **above** the exe. So "the Engine folder
        // is beside the exe" is false for every Unreal game that follows the standard layout, and a probe that reported
        // the exe's own folder would refuse every one of them. The root is the highest ancestor that still looks like one.
        bool LooksLikeRoot(const std::wstring &dir)
        {
            WIN32_FIND_DATAW found{};
            const std::wstring engine = dir + L"\\Engine";
            if (GetFileAttributesW(engine.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                return true;
            }
            // Unity: the `<Something>_Data\` folder sits beside the player executable.
            const HANDLE handle = FindFirstFileW((dir + L"\\*_Data").c_str(), &found);
            if (handle != INVALID_HANDLE_VALUE)
            {
                FindClose(handle);
                return true;
            }
            return false;
        }

        std::wstring ParentOf(const std::wstring &dir)
        {
            const std::size_t slash = dir.find_last_of(L"\\/");
            if (slash == std::wstring::npos || slash == 0)
            {
                return {};
            }
            return dir.substr(0, slash);
        }

        std::wstring FindRoot(const std::wstring &exeDir)
        {
            std::wstring best = exeDir;
            std::wstring current = exeDir;
            for (int level = 0; level < 4; ++level)
            {
                const std::wstring parent = ParentOf(current);
                if (parent.empty() || parent == current)
                {
                    break;
                }
                current = parent;
                if (LooksLikeRoot(current))
                {
                    best = current;
                }
            }
            return best;
        }

        // Two levels below the root, and **directories only** apart from the marker files this contract names.
        //
        // Measured, 2026-11-19, and it was a real refusal on an approved game: listing every file made Rogue Trader's
        // `Bundles\` folder contribute 5,000+ `.unit` entries, an arbitrary cap cut the list off before `WH40KRT_Data\`
        // was reached, and `Managed\` came back missing -- so a Mono game the tool has run for weeks was refused. A
        // marker list has to be built out of markers, not filtered down from everything: the list exists to answer four
        // questions and every other entry is noise that can starve the answers.
        bool IsMarkerFile(const std::wstring &name)
        {
            return _wcsicmp(name.c_str(), L"GameAssembly.dll") == 0;
        }

        constexpr std::size_t kMaxPaths = 512;

        void CollectFiles(const std::wstring &dir, const std::wstring &relative, const int depth,
            std::vector<std::string> &files, std::size_t &truncated)
        {
            if (depth > 2)
            {
                return;
            }
            WIN32_FIND_DATAW found{};
            const std::wstring pattern = dir + L"\\*";
            const HANDLE handle = FindFirstFileW(pattern.c_str(), &found);
            if (handle == INVALID_HANDLE_VALUE)
            {
                return;
            }
            do
            {
                const std::wstring name = found.cFileName;
                if (name == L"." || name == L"..")
                {
                    continue;
                }
                const bool isDir = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (!isDir && !IsMarkerFile(name))
                {
                    continue;
                }
                if (files.size() >= kMaxPaths)
                {
                    ++truncated;
                    continue;
                }
                const std::wstring child = relative.empty() ? name : relative + L"\\" + name;
                if (isDir)
                {
                    files.push_back(Utf8(child.c_str()) + "\\");
                    CollectFiles(dir + L"\\" + name, child, depth + 1, files, truncated);
                }
                else
                {
                    files.push_back(Utf8(child.c_str()));
                }
            } while (FindNextFileW(handle, &found) == TRUE);
            FindClose(handle);
        }

        // The version the image states about itself. Unity stamps the engine version into the player executable, which
        // is what makes this the whole version story for a Unity game. Unreal's Shipping exe does not always carry the
        // engine version, and an empty answer is a refusal rather than a guess -- that is RX-15's rule.
        std::string ProductVersion(const std::wstring &path)
        {
            DWORD ignored = 0;
            const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
            if (size == 0)
            {
                return {};
            }
            std::vector<unsigned char> buffer(size);
            if (GetFileVersionInfoW(path.c_str(), 0, size, buffer.data()) == FALSE)
            {
                return {};
            }
            VS_FIXEDFILEINFO *info = nullptr;
            UINT length = 0;
            if (VerQueryValueW(buffer.data(), L"\\", reinterpret_cast<void **>(&info), &length) == FALSE || info == nullptr)
            {
                return {};
            }
            const unsigned major = HIWORD(info->dwProductVersionMS);
            const unsigned minor = LOWORD(info->dwProductVersionMS);
            const unsigned build = HIWORD(info->dwProductVersionLS);
            const unsigned revision = LOWORD(info->dwProductVersionLS);
            char text[64] = {};
            std::snprintf(text, sizeof(text), "%u.%u.%u.%u", major, minor, build, revision);
            return (major == 0 && minor == 0) ? std::string{} : std::string(text);
        }

        // Everything both entry points share once the executable's full path is known.
        void Fill(const std::wstring &fullPath, const std::uint32_t pid, Collected &out)
        {
            const std::size_t slash = fullPath.find_last_of(L"\\/");
            const std::wstring fileName = slash == std::wstring::npos ? fullPath : fullPath.substr(slash + 1);
            const std::wstring exeDir = slash == std::wstring::npos ? std::wstring{} : fullPath.substr(0, slash);
            const std::wstring root = FindRoot(exeDir);

            out.pid = pid;
            out.image.exeName = Utf8(fileName.c_str());
            out.image.installDir = Utf8(root.c_str());
            out.exeDir = Utf8(exeDir.c_str());
            out.image.engineVersion = ProductVersion(fullPath);
            if (pid != 0)
            {
                CollectModules(pid, out.image.modules);
            }
            std::size_t truncated = 0;
            CollectFiles(root, std::wstring{}, 1, out.image.files, truncated);
            out.truncated = truncated;
        }
    } // namespace

    std::uint32_t FindPid(const std::string &name, std::string &foundName)
    {
        const DWORD asNumber = static_cast<DWORD>(std::strtoul(name.c_str(), nullptr, 10));
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
        {
            return 0;
        }
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        DWORD pid = 0;
        if (Process32FirstW(snapshot, &entry) == TRUE)
        {
            do
            {
                const std::string candidate = Utf8(entry.szExeFile);
                if ((asNumber != 0 && entry.th32ProcessID == asNumber) || SameNoCase(candidate, name) ||
                    SameNoCase(candidate, name + ".exe"))
                {
                    pid = entry.th32ProcessID;
                    foundName = candidate;
                    break;
                }
            } while (Process32NextW(snapshot, &entry) == TRUE);
        }
        CloseHandle(snapshot);
        return pid;
    }

    bool DescribeRunningProcess(const std::uint32_t pid, Collected &out, std::string &error)
    {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (process == nullptr)
        {
            char text[160] = {};
            std::snprintf(text, sizeof(text), "pid %lu cannot be opened (%lu); run it in the game's own session", pid,
                GetLastError());
            error = text;
            return false;
        }

        wchar_t path[32768] = {};
        DWORD length = 32768;
        const BOOL queried = QueryFullProcessImageNameW(process, 0, path, &length);
        CloseHandle(process);
        if (queried == FALSE)
        {
            char text[160] = {};
            std::snprintf(text, sizeof(text), "pid %lu has no readable image path (%lu)", pid, GetLastError());
            error = text;
            return false;
        }

        Fill(std::wstring(path, length), pid, out);
        return true;
    }

    bool DescribeInstall(const std::string &exePathUtf8, Collected &out, std::string &error)
    {
        const std::wstring fullPath = Wide(exePathUtf8);
        if (fullPath.empty())
        {
            error = "cannot read the path";
            return false;
        }
        if (GetFileAttributesW(fullPath.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            error = exePathUtf8 + " does not exist";
            return false;
        }
        Fill(fullPath, 0, out);
        return true;
    }

    bool IsModuleLoaded(const std::uint32_t pid, const std::string &moduleName)
    {
        const std::wstring wanted = Wide(moduleName);
        if (wanted.empty())
        {
            return false;
        }
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snapshot == INVALID_HANDLE_VALUE)
        {
            return false;
        }
        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        bool found = false;
        if (Module32FirstW(snapshot, &entry) == TRUE)
        {
            do
            {
                if (_wcsicmp(entry.szModule, wanted.c_str()) == 0)
                {
                    found = true;
                    break;
                }
            } while (Module32NextW(snapshot, &entry) == TRUE);
        }
        CloseHandle(snapshot);
        return found;
    }
} // namespace llt::tap::win32
