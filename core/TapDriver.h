// RX-13: the `attach` half of `detect -> attach -> emit`, as a decision that can be tested without a game.
//
// The driver's job in one sentence: keep exactly one tap attached to the game that is running, and say the truth when
// there is nothing to attach to, when a second inject would do nothing, and when the process it was attached to has
// gone away. Every one of those is a state transition, so none of it needs a process handle -- the host that does own
// handles (`tapdriver.cpp`) asks this object what to do and acts.
//
// The "already loaded" case is why this is a state machine and not four `if`s: LoadLibrary on a module that is already
// loaded returns the existing handle and runs no DllMain, so a second inject prints success and captures nothing. The
// owner's own `inject.ps1` learned that on 2026-11-10 and now refuses to pretend; this is the same rule with a number
// to test.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace llt::tap::driver
{
    // The process the driver is watching, as the host last saw it.
    struct Candidate
    {
        std::uint32_t pid = 0; // 0 = no claimed process right now
        bool tapLoaded = false;
    };

    // A process that was asked and refused, with WIRE.md section 3's one line of evidence.
    struct Refusal
    {
        std::uint32_t pid = 0; // 0 = nothing refused this poll
        std::string line;
    };

    struct Poll
    {
        bool attachedAlive = true; // the host's answer for the pid this plan believes it is attached to
        Candidate candidate;
        Refusal refusal;
    };

    enum class Action
    {
        Attach,      // inject the adapter's binary into `pid`
        AlreadyLoaded, // say so once, and treat the process as attached
        Refused,     // print the evidence once, and keep waiting
        Lost,        // the process we were attached to is gone; wait for it to come back
        GaveUp       // the injector failed repeatedly for this pid; stop trying until the pid changes
    };

    struct Step
    {
        Action action = Action::Attach;
        std::uint32_t pid = 0;
        std::string detail;
    };

    // How many injector failures in a row (same pid) before the driver stops retrying. Three, because two are what
    // "stop and write it down" already cost this project, and a driver that retries forever hides the second failure.
    constexpr int kMaxAttachFailures = 3;

    // Polls skipped after a failed inject. A poll is 500 ms in the driver, so three attempts span about six seconds
    // instead of one and a half: the first live run burned all three in 1.5 s against a game that was still starting.
    constexpr int kCooldownPolls = 4;

    class AttachPlan
    {
    public:
        [[nodiscard]] std::vector<Step> OnPoll(const Poll &poll);

        // Called when the injector answered non-zero. Forgets the attachment so the next poll may try again, and counts
        // the failure; after `kMaxAttachFailures` for the same pid the plan stops trying and says so once.
        [[nodiscard]] std::vector<Step> OnAttachFailed(std::uint32_t pid);

        [[nodiscard]] std::uint32_t AttachedPid() const noexcept { return m_attached; }
        [[nodiscard]] bool IsAttached() const noexcept { return m_attached != 0; }

        void Reset() noexcept;

    private:
        std::uint32_t m_attached = 0;
        std::uint32_t m_announced = 0; // last pid whose "already loaded" was said
        std::uint32_t m_refused = 0;   // last pid whose refusal was said
        std::uint32_t m_failedPid = 0;
        int m_failures = 0;
        int m_cooldown = 0;
        bool m_gaveUp = false;
    };

    // The module name the adapter's binary loads under: `shim-unreal/out/LltUnrealShim.dll` -> `LltUnrealShim.dll`.
    // That is the name the module snapshot reports, and the name the "already loaded" check compares.
    [[nodiscard]] std::string ModuleNameOf(const std::string &tapBinary);
} // namespace llt::tap::driver
