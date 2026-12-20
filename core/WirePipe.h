// RX-13: the tap's side of the transport in WIRE.md section 7.
//
// Header-only on purpose. Three binaries include it (the Unreal shim, the replay half of `tapdriver.exe`, and any later
// tap in C++), and none of them carries a build entry for a file under `core/`: an inline sink is smaller than a second
// build list to keep in step.
//
// The rule the code enforces is the one the contract states: **the game thread never waits on the receiver**. Writes are
// overlapped. A write that would wait is cancelled, counted and lost. A tap that blocks the game to deliver a subtitle
// has traded the product for the measurement, and a stall here is a frame in a cutscene.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace llt
{
namespace tap
{
    class PipeSink
    {
    public:
        static constexpr wchar_t kDefaultPipe[] = L"\\\\.\\pipe\\llt-game-tap";
        static constexpr ULONGLONG kRetryMilliseconds = 2000;

        PipeSink() noexcept = default;
        explicit PipeSink(const wchar_t *name) noexcept : m_name(name) {}
        ~PipeSink() { Close(); }

        PipeSink(const PipeSink &) = delete;
        PipeSink &operator=(const PipeSink &) = delete;

        [[nodiscard]] bool Connected() const noexcept { return m_pipe != INVALID_HANDLE_VALUE; }
        [[nodiscard]] std::uint64_t Written() const noexcept { return m_written; }
        [[nodiscard]] std::uint64_t Dropped() const noexcept { return m_dropped; }

        // True when the line reached the pipe. False means "no receiver": the caller writes its capture file instead.
        // A line dropped because the receiver is not draining also answers true -- the pipe is there, the receiver is
        // slow, and writing the same line to the file would make the two sinks disagree about one session.
        bool Write(const char *line, const std::size_t length) noexcept
        {
            if (line == nullptr || length == 0 || length > 0x40000000u)
            {
                return false;
            }

            if (m_pipe == INVALID_HANDLE_VALUE)
            {
                const ULONGLONG now = GetTickCount64();
                if (now < m_nextAttempt)
                {
                    return false;
                }
                m_nextAttempt = now + kRetryMilliseconds;
                if (!TryConnect())
                {
                    return false;
                }
            }

            OVERLAPPED overlapped{};
            DWORD written = 0;
            if (WriteFile(m_pipe, line, static_cast<DWORD>(length), &written, &overlapped) != FALSE)
            {
                if (written == static_cast<DWORD>(length))
                {
                    ++m_written;
                    return true;
                }
                Close();
                return false;
            }

            if (GetLastError() == ERROR_IO_PENDING)
            {
                // Waiting for the cancellation is what keeps `overlapped` alive until the I/O is really finished;
                // returning with a pending request on a stack object is the use-after-free this guard exists for.
                CancelIoEx(m_pipe, &overlapped);
                DWORD cancelled = 0;
                GetOverlappedResult(m_pipe, &overlapped, &cancelled, TRUE);
                ++m_dropped;
                return true;
            }

            // The receiver went away between connect and write. Drop the handle so the next line tries again.
            Close();
            return false;
        }

        void Close() noexcept
        {
            if (m_pipe != INVALID_HANDLE_VALUE)
            {
                CloseHandle(m_pipe);
                m_pipe = INVALID_HANDLE_VALUE;
            }
        }

    private:
        [[nodiscard]] bool TryConnect() noexcept
        {
            // A zero timeout is the question "is a receiver listening right now", with no wait on the game thread.
            if (WaitNamedPipeW(m_name, 0) == FALSE)
            {
                return false;
            }
            const HANDLE pipe =
                CreateFileW(m_name, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (pipe == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            m_pipe = pipe;
            return true;
        }

        const wchar_t *m_name = kDefaultPipe;
        HANDLE m_pipe = INVALID_HANDLE_VALUE;
        ULONGLONG m_nextAttempt = 0;
        std::uint64_t m_written = 0;
        std::uint64_t m_dropped = 0;
    };
} // namespace tap
} // namespace llt
