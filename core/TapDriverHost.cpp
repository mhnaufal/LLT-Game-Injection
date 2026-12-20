// RX-13: the receiver and the driver. One program, two halves of the same contract.
//
//   tapdriver.exe <process name or pid> [options]     live: own the pipe, watch the game, attach
//   tapdriver.exe --replay <capture.jsonl> [options]  no game: push a capture through the same pipe
//
// WIRE.md section 7 says the receiver is the pipe's server and a tap is a client. That is this program's first job: it
// creates `\\.\pipe\llt-game-tap` before the game starts, so the shim that attaches later always has somewhere to write.
// Its second job is the process half the tool never had -- find the game, wait for it, attach, re-attach after a restart,
// and say "already loaded" instead of a false success. The decisions in that half are in `TapDriver.cpp`; this file owns
// the handles and the threads.
//
// `--replay` exists because RX-13's acceptance needs one measurement with no game in it: the same capture must yield the
// same verdicts through the pipe as through the file. It feeds the capture through `WirePipe.h` -- the same sink the
// shims use -- into the same receiver, so the equality is about the transport and not about the writer.
//
// Verdicts go to stdout in the readable shape `wirereplay.exe` prints, or as WIRE.md section 2 JSON with `--json`.
// `--publish` sends the same JSON to the app on `\\.\pipe\llt-game-lines`, which is the app's pipe (D-45: one pipe cannot
// have two servers, so this half is a client of it). Diagnostics go to stderr and never into the verdict stream, which is
// WIRE.md section 3's oldest rule.
#include "Classify.h"
#include "ProcessImageWin32.h"
#include "TapAdapter.h"
#include "TapDriver.h"
#include "WireJson.h"
#include "WirePipe.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using llt::tap::Classifier;
    using llt::tap::RawText;
    using llt::tap::Verdict;
    using llt::tap::VerdictKind;

    constexpr ULONGLONG kIdleFlushMilliseconds = 250;
    // A capture replays faster than a game emits, and a burst that fills the pipe makes the sink drop lines by design
    // (WIRE.md section 7: the game thread never waits). One megabyte is what keeps a replay honest without changing that
    // rule: the buffer absorbs the burst, and the sink still refuses to block when it cannot.
    constexpr DWORD kPipeBufferBytes = 1024 * 1024;

    struct Options
    {
        std::string processName; // live mode
        std::string replayPath;  // replay mode
        std::wstring pipeName = llt::tap::PipeSink::kDefaultPipe;
        std::wstring injector;
        std::wstring tapBinary; // empty: the adapter's own binary
        std::string savePath;   // optional: mirror the raw stream the receiver heard
        // D-45: publishing is on by default, because the companion's reason to exist now includes feeding the app. A
        // user's command line stays `tapdriver.exe <game>`, and `--no-publish` is the way to keep it to stdout.
        std::wstring publishName = L"\\\\.\\pipe\\llt-game-lines";
        DWORD pollMilliseconds = 500;
        bool json = false;
        bool check = false;
    };

    std::string Utf8(const wchar_t *text)
    {
        if (text == nullptr || text[0] == L'\0') return {};
        const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
        if (needed <= 1) return {};
        std::string out(static_cast<std::size_t>(needed - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr);
        return out;
    }

    std::wstring Wide(const std::string &utf8)
    {
        if (utf8.empty()) return {};
        const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
        if (needed <= 1) return {};
        std::wstring out(static_cast<std::size_t>(needed - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), needed);
        return out;
    }

    std::wstring ExeDir()
    {
        wchar_t path[32768] = {};
        const DWORD length = GetModuleFileNameW(nullptr, path, 32768);
        const std::wstring full(path, length);
        const std::size_t slash = full.find_last_of(L"\\/");
        return slash == std::wstring::npos ? full : full.substr(0, slash);
    }

    // `<exe dir>\..\..\loader\out\llt-inject.exe`: `tapdriver.exe` is built into `core\build` and `.` is two
    // levels up. Resolved rather than assumed, so `--injector` is only needed when the layout changes.
    std::wstring Resolve(const std::wstring &relative)
    {
        const std::wstring combined = ExeDir() + L"\\" + relative;
        wchar_t resolved[32768] = {};
        const DWORD length = GetFullPathNameW(combined.c_str(), 32768, resolved, nullptr);
        return length == 0 ? combined : std::wstring(resolved, length);
    }

    // The release archive is one flat folder (tapdriver.exe beside the taps and the injector), the build tree keeps
    // the binaries under `loader\out` and `shim-unreal\out` two levels up. Try the tree path first, then the file
    // beside the exe, and answer the tree path when neither exists so the `--check` line still shows where it looked.
    bool FileExists(const std::wstring &path);
    std::wstring ResolveBinary(const std::wstring &relative)
    {
        const std::wstring inTree = Resolve(relative);
        if (FileExists(inTree))
        {
            return inTree;
        }
        const std::size_t slash = relative.find_last_of(L"\\/");
        const std::wstring name = slash == std::wstring::npos ? relative : relative.substr(slash + 1);
        const std::wstring beside = ExeDir() + L"\\" + name;
        return FileExists(beside) ? beside : inTree;
    }

    bool FileExists(const std::wstring &path)
    {
        return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    // An adapter's `tapBinary` is written relative to `.` (WIRE.md section 6), and this exe lives two levels
    // below it. The first live run is why this is explicit: resolving from `core\build` produced
    // `core\build\shim-unreal\out\LltUnrealShim.dll`, the injector answered 4 ("dll not found"), and nothing attached.
    std::wstring TapPath(const llt::tap::AdapterSpec &spec)
    {
        return ResolveBinary(std::wstring(L"..\\..\\") + Wide(spec.tapBinary));
    }

    // The script that builds that binary: its folder minus `out`, plus `build.ps1`.
    std::wstring BuildScriptFor(const std::wstring &tapPath)
    {
        std::wstring folder = tapPath;
        for (int level = 0; level < 2; ++level)
        {
            const std::size_t slash = folder.find_last_of(L"\\/");
            if (slash == std::wstring::npos) return {};
            folder = folder.substr(0, slash);
        }
        return folder + L"\\build.ps1";
    }

    const char *KindName(const VerdictKind kind)
    {
        switch (kind)
        {
        case VerdictKind::Speaker: return "SPEAKER";
        case VerdictKind::Line: return "LINE";
        case VerdictKind::DialogueConfirmed: return "DIALOGUE";
        case VerdictKind::Text: break;
        }
        return "TEXT";
    }

    void JsonEscape(std::string &target, const std::string &value)
    {
        target += '"';
        for (const char character : value)
        {
            switch (character)
            {
            case '"': target += "\\\""; break;
            case '\\': target += "\\\\"; break;
            case '\n': target += "\\n"; break;
            case '\r': target += "\\r"; break;
            case '\t': target += "\\t"; break;
            default:
                if (static_cast<unsigned char>(character) < 0x20)
                {
                    char buffer[8] = {};
                    std::snprintf(buffer, sizeof(buffer), "\\u%04X", static_cast<unsigned char>(character));
                    target += buffer;
                }
                else
                {
                    target += character;
                }
                break;
            }
        }
        target += '"';
    }

    // WIRE.md section 2, one verdict as JSON, with no trailing newline. Shared by stdout and the app's channel (RX-17c), so
    // the two can never drift: the line the app parses is the line the tool prints.
    //
    // Empty fields are omitted rather than sent as "", so a consumer never has to tell "no speaker" from "a speaker whose
    // name is the empty string".
    std::string FormatVerdictJson(const Verdict &verdict)
    {
        const char *kind = "text";
        switch (verdict.kind)
        {
        case VerdictKind::Speaker: kind = "speaker"; break;
        case VerdictKind::Line: kind = "line"; break;
        case VerdictKind::DialogueConfirmed: kind = "dialogue"; break;
        case VerdictKind::Text: break;
        }

        std::string line = "{\"v\":1,\"kind\":\"";
        line += kind;
        line += '"';
        if (!verdict.panel.empty()) { line += ",\"panel\":"; JsonEscape(line, verdict.panel); }
        if (!verdict.widget.empty()) { line += ",\"widget\":"; JsonEscape(line, verdict.widget); }
        if (!verdict.speaker.empty()) { line += ",\"speaker\":"; JsonEscape(line, verdict.speaker); }
        if (!verdict.text.empty()) { line += ",\"text\":"; JsonEscape(line, verdict.text); }
        if (verdict.seq != 0) { line += ",\"seq\":"; line += std::to_string(verdict.seq); }
        line += '}';
        return line;
    }

    // RX-17e: **the version pin**, in the companion's own words. The app's copy of the contract number is
    // `llt::core::kGameTapContract`; the two are checked against each other by a test on each side rather than by a shared
    // header, because this tree must build without the app's includes (D-30's rule for `research/`).
    constexpr const char *kCompanionVersion = "0.1.0";
    constexpr int kContractVersion = 1;

    std::string FormatHelloJson()
    {
        std::string line = "{\"v\":1,\"kind\":\"hello\",\"tool\":\"tapdriver\",\"version\":\"";
        line += kCompanionVersion;
        line += "\",\"contract\":";
        line += std::to_string(kContractVersion);
        line += '}';
        return line;
    }

    void PrintVerdict(const Verdict &verdict, const bool json)
    {
        if (!json)
        {
            std::printf("%s #%llu %s/%s %s\n", KindName(verdict.kind), static_cast<unsigned long long>(verdict.seq),
                verdict.panel.empty() ? "-" : verdict.panel.c_str(),
                verdict.widget.empty() ? "-" : verdict.widget.c_str(), verdict.text.c_str());
            return;
        }

        std::string line = FormatVerdictJson(verdict);
        line += '\n';
        std::fwrite(line.data(), 1, line.size(), stdout);
    }

    // The pipe's server half: accepts one client at a time (one game), groups its events by tick and classifies them.
    class Receiver
    {
    public:
        Receiver(const std::wstring &pipeName, const bool json, const std::string &savePath,
            const std::wstring &publishName)
            : m_pipeName(pipeName), m_json(json), m_saveBase(savePath)
        {
            // RX-17c / D-45: the app serves `\\.\pipe\llt-game-lines` and one pipe cannot have two servers, so this half is
            // a *client* of the app's pipe. `PipeSink` is the sink the shims already use: a write that would wait is
            // cancelled and counted, never blocked on, so an app that is not running costs nothing here.
            if (!publishName.empty())
            {
                m_publishName = publishName;
                m_publish = std::make_unique<llt::tap::PipeSink>(m_publishName.c_str());
            }
        }

        void Run(const bool stopAfterFirstClient)
        {
            const HANDLE pipe = CreateNamedPipeW(m_pipeName.c_str(), PIPE_ACCESS_INBOUND,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, kPipeBufferBytes, kPipeBufferBytes, 0, nullptr);
            if (pipe == INVALID_HANDLE_VALUE)
            {
                std::fprintf(stderr, "diag driver: cannot create %ls (%lu)\n", m_pipeName.c_str(), GetLastError());
                return;
            }

            for (;;)
            {
                std::fprintf(stderr, "diag driver: listening on %ls\n", m_pipeName.c_str());
                if (ConnectNamedPipe(pipe, nullptr) == FALSE && GetLastError() != ERROR_PIPE_CONNECTED)
                {
                    break;
                }
                m_sawClient = true;
                ++m_sessions;
                OpenSaveForSession();
                // A new connection is a new session: a restarted game renumbers its ticks from zero and its panel state is
                // gone, so the old ladder state would promote the new session's first caption with the old speaker.
                m_classifier.Reset();
                m_pending.clear();
                m_tick = 0;
                std::fprintf(stderr, "diag driver: a tap connected\n");

                ReadClient(pipe);
                FlushTick();
                if (m_save) m_save.flush();

                DisconnectNamedPipe(pipe);
                std::fprintf(stderr, "diag driver: a tap disconnected\n");
                if (stopAfterFirstClient) break;
            }
            CloseHandle(pipe);
        }

        [[nodiscard]] std::size_t RawEvents() const noexcept { return m_raw; }
        [[nodiscard]] std::size_t Ticks() const noexcept { return m_ticks; }
        [[nodiscard]] std::size_t Lines() const noexcept { return m_lines; }
        [[nodiscard]] std::size_t Ignored() const noexcept { return m_ignored; }
        [[nodiscard]] std::size_t Published() const noexcept { return m_published; }
        [[nodiscard]] std::size_t PublishDropped() const noexcept { return m_publishDropped; }
        [[nodiscard]] bool SawClient() const noexcept { return m_sawClient; }

    private:
        // One file per session. The live run of 2026-11-20 restarted the game mid-recording, and the second session's
        // `seq` and `tick` started again at 1: a single file then groups two sessions by tick number and every verdict
        // appears twice, so the capture cannot be replayed or scored. The first session writes `--save`'s own path, the
        // next one a numbered sibling.
        void OpenSaveForSession()
        {
            if (m_saveBase.empty()) return;
            if (m_save.is_open())
            {
                m_save.flush();
                m_save.close();
            }

            const std::string path = m_sessions <= 1 ? m_saveBase : Numbered(m_saveBase, m_sessions);
            m_save.open(path, std::ios::binary | std::ios::trunc);
            if (!m_save)
            {
                std::fprintf(stderr, "diag driver: cannot write %s; no capture for this session\n", path.c_str());
                return;
            }
            std::fprintf(stderr, "diag driver: capturing this session to %s\n", path.c_str());
        }

        static std::string Numbered(const std::string &base, const unsigned session)
        {
            const std::size_t slash = base.find_last_of("\\/");
            const std::size_t dot = base.find_last_of('.');
            const std::size_t stemEnd = (dot == std::string::npos || (slash != std::string::npos && dot < slash))
                ? base.size()
                : dot;
            return base.substr(0, stemEnd) + "." + std::to_string(session) + base.substr(stemEnd);
        }

        void ReadClient(const HANDLE pipe)
        {
            char buffer[64 * 1024];
            std::string pendingLine;
            ULONGLONG lastEvent = GetTickCount64();

            for (;;)
            {
                DWORD available = 0;
                if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) == FALSE)
                {
                    break; // the client closed, or the pipe broke: both end this session
                }
                if (available == 0)
                {
                    // WIRE.md section 7: a tick is released when the next one arrives, or after silence. Without this a
                    // line that is the last thing said before a pause would sit unclassified until the next one.
                    if (!m_pending.empty() && GetTickCount64() - lastEvent >= kIdleFlushMilliseconds)
                    {
                        FlushTick();
                    }
                    Sleep(2);
                    continue;
                }

                DWORD read = 0;
                if (ReadFile(pipe, buffer, sizeof(buffer), &read, nullptr) == FALSE || read == 0)
                {
                    break;
                }
                lastEvent = GetTickCount64();

                pendingLine.append(buffer, read);
                std::size_t newline = 0;
                while ((newline = pendingLine.find('\n')) != std::string::npos)
                {
                    std::string line = pendingLine.substr(0, newline);
                    pendingLine.erase(0, newline + 1);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    Feed(line);
                }
            }

            if (!pendingLine.empty()) Feed(pendingLine);
        }

        void Feed(const std::string &line)
        {
            if (line.empty()) return;

            std::string kind;
            if (!llt::tap::wire::Field(line, "kind", kind) || kind != "raw")
            {
                // WIRE.md section 1: anything that is not "raw" is ignored, not guessed at.
                ++m_ignored;
                return;
            }

            std::string tickText, panel, widget, text, seqText;
            if (!llt::tap::wire::Field(line, "tick", tickText, true) || !llt::tap::wire::Field(line, "panel", panel) ||
                !llt::tap::wire::Field(line, "widget", widget) || !llt::tap::wire::Field(line, "text", text) ||
                text.empty())
            {
                ++m_ignored;
                return;
            }

            std::uint64_t seq = 0;
            if (llt::tap::wire::Field(line, "seq", seqText, true)) seq = std::strtoull(seqText.c_str(), nullptr, 10);

            const unsigned long tick = std::strtoul(tickText.c_str(), nullptr, 10);
            if (tick != m_tick && !m_pending.empty()) FlushTick();
            m_tick = tick;
            m_pending.push_back({panel, widget, text, seq});
            ++m_raw;

            if (m_save)
            {
                m_save.write(line.data(), static_cast<std::streamsize>(line.size()));
                m_save.put('\n');
            }
        }

        // Every verdict goes to the app, not only `line`. A `text` or `speaker` verdict the app never sees is
        // indistinguishable from a tap that stopped working, and the app counts what it discards (D-45).
        void PublishVerdict(const Verdict &verdict)
        {
            if (!m_publish) return;
            // RX-17e: **the version pin.** The app cannot ask this tool anything -- the pipe is one-way -- so the first
            // thing that reaches it is the companion naming itself. Sent on the first publish that a receiver actually
            // takes, not in the constructor: `PipeSink` connects lazily, and a hello written before the app is up would be
            // dropped and never repeated. A hello that fails costs one Write and is tried again on the next verdict.
            if (!m_greeted)
            {
                std::string hello = FormatHelloJson();
                hello += '\n';
                m_greeted = m_publish->Write(hello.data(), hello.size());
            }
            std::string line = FormatVerdictJson(verdict);
            line += '\n';
            const std::uint64_t before = m_publish->Dropped();
            m_publish->Write(line.data(), line.size());
            if (m_publish->Dropped() != before)
            {
                ++m_publishDropped;
                return;
            }
            ++m_published;
        }

        void FlushTick()
        {
            if (m_pending.empty()) return;
            ++m_ticks;
            for (const Verdict &verdict : m_classifier.OnTick(m_pending))
            {
                if (verdict.kind == VerdictKind::Line) ++m_lines;
                PrintVerdict(verdict, m_json);
                PublishVerdict(verdict);
            }
            std::fflush(stdout);
            m_pending.clear();
        }

        std::wstring m_pipeName;
        // Declared before the sink: `PipeSink` keeps the pointer it is handed, so the name has to outlive it.
        std::wstring m_publishName;
        std::unique_ptr<llt::tap::PipeSink> m_publish;
        bool m_json = false;
        std::string m_saveBase;
        std::ofstream m_save;
        unsigned m_sessions = 0;
        Classifier m_classifier;
        std::vector<RawText> m_pending;
        unsigned long m_tick = 0;
        std::size_t m_raw = 0;
        std::size_t m_ticks = 0;
        std::size_t m_lines = 0;
        std::size_t m_ignored = 0;
        std::size_t m_published = 0;
        std::size_t m_publishDropped = 0;
        // RX-17e: whether the app has been told who is talking. One hello per session, sent with the first verdict that a
        // receiver actually took.
        bool m_greeted = false;
        bool m_sawClient = false;
    };

    bool RunInjector(const std::wstring &injector, const std::wstring &binary, const std::uint32_t pid,
        std::string &error)
    {
        const std::wstring command = L"\"" + injector + L"\" " + std::to_wstring(pid) + L" \"" + binary + L"\"";
        std::vector<wchar_t> editable(command.begin(), command.end());
        editable.push_back(L'\0');

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (CreateProcessW(injector.c_str(), editable.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                &startup, &process) == FALSE)
        {
            error = "cannot run " + Utf8(injector.c_str()) + " (" + std::to_string(GetLastError()) + ")";
            return false;
        }

        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD exitCode = 1;
        GetExitCodeProcess(process.hProcess, &exitCode);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        if (exitCode != 0)
        {
            error = "injector exit code " + std::to_string(exitCode);
            return false;
        }
        return true;
    }

    int Replay(const Options &options)
    {
        std::ifstream capture(options.replayPath, std::ios::binary);
        if (!capture)
        {
            // Before the server starts: a join on a thread parked in ConnectNamedPipe would never return.
            std::fprintf(stderr, "tapdriver: cannot open %s\n", options.replayPath.c_str());
            return 2;
        }

        Receiver receiver(options.pipeName, options.json, options.savePath, options.publishName);
        std::thread server([&receiver] { receiver.Run(true); });

        std::size_t lines = 0;
        std::size_t resent = 0;
        {
            // The same sink the shims use, so a difference between this and the file path is a difference in transport.
            llt::tap::PipeSink sink(options.pipeName.c_str());
            std::string line;
            while (std::getline(capture, line))
            {
                ++lines;
                if (line.empty()) continue;
                line += '\n';

                // A file replays far faster than a game emits, and a sink that refuses to block will cancel the writes
                // that find the pipe full -- that rule is the contract and it is not relaxed here. The harness therefore
                // paces itself: a cancelled line was not delivered, so it is sent again. A game never needs this loop
                // because a scan emits a tick's worth, not two megabytes at once.
                for (int attempt = 0; attempt < 4000; ++attempt)
                {
                    const std::uint64_t before = sink.Dropped();
                    if (!sink.Write(line.data(), line.size()))
                    {
                        Sleep(25); // no receiver yet, or it went away
                        continue;
                    }
                    if (sink.Dropped() == before) break; // delivered
                    ++resent;
                    Sleep(2); // the reader is behind; let it catch up and send it again
                }
            }
            // Closing is the end-of-session signal; the receiver flushes the last tick when it sees the pipe break.
            sink.Close();
            std::fprintf(stderr, "diag driver: %zu line(s) written to %ls, %zu resent after a full pipe\n", lines,
                options.pipeName.c_str(), resent);
        }

        server.join();
        std::fprintf(stderr, "replayed %zu line(s): %zu raw event(s) in %zu tick(s), %zu ignored, %zu LINE verdict(s)\n",
            lines, receiver.RawEvents(), receiver.Ticks(), receiver.Ignored(), receiver.Lines());
        if (!options.publishName.empty())
        {
            std::fprintf(stderr, "published %zu verdict(s) on %ls, %zu dropped\n", receiver.Published(),
                options.publishName.c_str(), receiver.PublishDropped());
        }
        return receiver.SawClient() ? 0 : 1;
    }

    int Live(const Options &options)
    {
        Receiver receiver(options.pipeName, options.json, options.savePath, options.publishName);
        std::thread server([&receiver] { receiver.Run(false); });
        server.detach(); // the receiver owns the pipe for the whole session; the process exits with this thread

        llt::tap::driver::AttachPlan plan;
        llt::tap::win32::Collected collected;
        std::uint32_t describedPid = 0;
        std::uint32_t failedPid = 0;

        for (;;)
        {
            std::string foundName;
            const std::uint32_t pid = llt::tap::win32::FindPid(options.processName, foundName);

            llt::tap::driver::Poll poll;
            poll.attachedAlive = plan.IsAttached() && plan.AttachedPid() == pid;

            const llt::tap::AdapterSpec *adapter = nullptr;
            std::wstring tapPath;
            if (pid != 0)
            {
                if (pid != describedPid)
                {
                    std::string error;
                    if (llt::tap::win32::DescribeRunningProcess(pid, collected, error))
                    {
                        describedPid = pid;
                    }
                    else
                    {
                        if (failedPid != pid)
                        {
                            failedPid = pid;
                            std::fprintf(stderr, "diag driver: %s\n", error.c_str());
                        }
                        describedPid = 0;
                    }
                }

                if (describedPid == pid)
                {
                    const llt::tap::Match match = llt::tap::Detect(collected.image);
                    if (match.outcome == llt::tap::Outcome::Claimed)
                    {
                        adapter = match.adapter;
                        tapPath = options.tapBinary.empty() ? TapPath(*adapter) : options.tapBinary;
                        if (!FileExists(tapPath))
                        {
                            // "attach failed: injector exit code 4" three times tells the owner nothing. Name the file and
                            // the script that builds it, once per process, through the same refusal path.
                            poll.refusal.pid = pid;
                            poll.refusal.line = "diag driver: " + std::string(adapter->id) + " claims " +
                                collected.image.exeName + ", but its tap is missing: " + Utf8(tapPath.c_str()) +
                                "; build it with: powershell -NoProfile -ExecutionPolicy Bypass -File " +
                                Utf8(BuildScriptFor(tapPath).c_str());
                            adapter = nullptr;
                        }
                        else
                        {
                            poll.candidate.pid = pid;
                            poll.candidate.tapLoaded =
                                llt::tap::win32::IsModuleLoaded(pid, llt::tap::driver::ModuleNameOf(adapter->tapBinary));
                        }
                    }
                    else
                    {
                        poll.refusal.pid = pid;
                        poll.refusal.line = llt::tap::DiagnosticLine(match, collected.image);
                    }
                }
            }

            for (const llt::tap::driver::Step &step : plan.OnPoll(poll))
            {
                switch (step.action)
                {
                case llt::tap::driver::Action::Lost:
                    std::fprintf(stderr, "diag driver: %s (pid %lu); the receiver keeps listening\n", step.detail.c_str(),
                        step.pid);
                    describedPid = 0;
                    break;
                case llt::tap::driver::Action::AlreadyLoaded:
                    std::fprintf(stderr, "diag driver: %s (pid %lu)\n", step.detail.c_str(), step.pid);
                    break;
                case llt::tap::driver::Action::Refused:
                    std::fprintf(stderr, "%s\n", step.detail.c_str());
                    break;
                case llt::tap::driver::Action::GaveUp:
                    std::fprintf(stderr, "diag driver: %s (pid %lu)\n", step.detail.c_str(), step.pid);
                    break;
                case llt::tap::driver::Action::Attach:
                {
                    if (adapter == nullptr)
                    {
                        break;
                    }
                    std::fprintf(stderr, "diag driver: attaching %ls to pid %lu (%s)\n", tapPath.c_str(), step.pid,
                        adapter->id);
                    std::string error;
                    if (RunInjector(options.injector, tapPath, step.pid, error))
                    {
                        std::fprintf(stderr, "diag driver: attached, pid %lu\n", step.pid);
                    }
                    else
                    {
                        std::fprintf(stderr, "diag driver: attach failed: %s\n", error.c_str());
                        for (const llt::tap::driver::Step &failed : plan.OnAttachFailed(step.pid))
                        {
                            std::fprintf(stderr, "diag driver: %s\n", failed.detail.c_str());
                        }
                    }
                    break;
                }
                }
            }

            Sleep(options.pollMilliseconds);
        }
    }

    // `--check`: is every binary the driver could attach present? The first live run failed on exactly this, and the
    // answer belongs in one line rather than in three injector exit codes.
    int Check(const Options &options)
    {
        // RX-17e: the version first, so a support answer and a bug report start with the same two numbers the app logs when
        // the companion announces itself.
        std::printf("%-13s %s  contract %d\n", "version", kCompanionVersion, kContractVersion);
        bool all = true;
        if (!options.tapBinary.empty())
        {
            const bool exists = FileExists(options.tapBinary);
            all = exists;
            std::printf("%-13s %s  %s\n", "tap", Utf8(options.tapBinary.c_str()).c_str(), exists ? "exists" : "MISSING");
        }
        else
        {
            for (const llt::tap::AdapterSpec &spec : llt::tap::Adapters())
            {
                const std::wstring path = TapPath(spec);
                const bool exists = FileExists(path);
                all = all && exists;
                std::printf("%-13s %s  %s\n", spec.id, Utf8(path.c_str()).c_str(), exists ? "exists" : "MISSING");
            }
        }

        const bool injector = FileExists(options.injector);
        all = all && injector;
        std::printf("%-13s %s  %s\n", "injector", Utf8(options.injector.c_str()).c_str(),
            injector ? "exists" : "MISSING");
        return all ? 0 : 1;
    }

    void Usage()
    {
        std::fprintf(stderr,
            "usage: tapdriver.exe <process name or pid> [--pipe <name>] [--poll <ms>] [--json] [--injector <exe>]\n"
            "                    [--tap <dll>] [--save <capture.jsonl>] [--no-publish]\n"
            "       tapdriver.exe --replay <capture.jsonl> [--pipe <name>] [--json] [--save <capture.jsonl>]\n"
            "                    [--no-publish]\n"
            "       tapdriver.exe --check\n"
            "\n"
            "`--save` writes one capture file per session: the first is the path given, a restarted game gets a numbered\n"
            "sibling, because the wire's seq and tick start again at 1.\n"
            "\n"
            "Every verdict is published to the app (D-45) on \\\\.\\pipe\\llt-game-lines, which the app serves, unless\n"
            "`--no-publish` is given. A verdict the app is not reading is dropped, never waited on.\n"
            "\n"
            "The receiver owns \\\\.\\pipe\\llt-game-tap. In live mode it also finds the game, attaches the adapter's tap\n"
            "and re-attaches after a restart. In replay mode it pushes a capture through the same sink and pipe, so the\n"
            "verdicts can be compared with wirereplay.exe's.\n");
    }
} // namespace

int main(const int argc, char **argv)
{
    Options options;
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument = argv[index];
        if (argument == "--replay" && index + 1 < argc)
        {
            options.replayPath = argv[++index];
        }
        else if (argument == "--pipe" && index + 1 < argc)
        {
            options.pipeName = L"\\\\.\\pipe\\" + Wide(argv[++index]);
        }
        else if (argument == "--poll" && index + 1 < argc)
        {
            options.pollMilliseconds = static_cast<DWORD>(std::strtoul(argv[++index], nullptr, 10));
            if (options.pollMilliseconds == 0) options.pollMilliseconds = 500;
        }
        else if (argument == "--json")
        {
            options.json = true;
        }
        else if (argument == "--check")
        {
            options.check = true;
        }
        else if (argument == "--save" && index + 1 < argc)
        {
            options.savePath = argv[++index];
        }
        else if (argument == "--publish")
        {
            // The name is not a parameter: D-45 fixes it, and a second spelling would be a second contract.
            options.publishName = L"\\\\.\\pipe\\llt-game-lines";
        }
        else if (argument == "--no-publish")
        {
            options.publishName.clear();
        }
        else if (argument == "--injector" && index + 1 < argc)
        {
            options.injector = Wide(argv[++index]);
        }
        else if (argument == "--tap" && index + 1 < argc)
        {
            options.tapBinary = Wide(argv[++index]);
        }
        else if (argument == "--help" || argument == "-h")
        {
            Usage();
            return 0;
        }
        else if (!argument.empty() && argument[0] != '-')
        {
            options.processName = argument;
        }
        else
        {
            Usage();
            return 2;
        }
    }

    if (options.injector.empty())
    {
        options.injector = ResolveBinary(L"..\\..\\loader\\out\\llt-inject.exe");
    }

    if (options.check)
    {
        return Check(options);
    }
    if (!options.replayPath.empty())
    {
        return Replay(options);
    }
    if (options.processName.empty())
    {
        Usage();
        return 2;
    }
    return Live(options);
}
