// RX-13 tests: the attach plan, run over the sequences a real session produces. No process is opened here -- that is
// the point of a pure plan, and it is what lets the restart and "already loaded" cases be tested on a machine with no
// game running.
//
// No framework, same as `ClassifyTest.cpp` and `TapAdapterTest.cpp`: this has to build with a bare cl.exe.
#include "TapDriver.h"

#include <cstdio>
#include <string>
#include <vector>

using llt::tap::driver::Action;
using llt::tap::driver::AttachPlan;
using llt::tap::driver::Candidate;
using llt::tap::driver::kCooldownPolls;
using llt::tap::driver::kMaxAttachFailures;
using llt::tap::driver::ModuleNameOf;
using llt::tap::driver::Poll;
using llt::tap::driver::Refusal;
using llt::tap::driver::Step;

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(const bool condition, const char *expression, const char *file, const int line)
    {
        ++g_checks;
        if (!condition)
        {
            ++g_failures;
            std::printf("FAIL %s:%d  %s\n", file, line, expression);
        }
    }

#define CHECK(expr) Check((expr), #expr, __FILE__, __LINE__)

    Poll Nothing(const bool attachedAlive = true)
    {
        Poll poll;
        poll.attachedAlive = attachedAlive;
        return poll;
    }

    Poll Claimed(const std::uint32_t pid, const bool tapLoaded = false)
    {
        Poll poll;
        poll.candidate.pid = pid;
        poll.candidate.tapLoaded = tapLoaded;
        return poll;
    }

    Poll RefusedPoll(const std::uint32_t pid, const std::string &line)
    {
        Poll poll;
        poll.refusal.pid = pid;
        poll.refusal.line = line;
        return poll;
    }

    int CountOf(const std::vector<Step> &steps, const Action action)
    {
        int count = 0;
        for (const Step &step : steps)
        {
            if (step.action == action)
            {
                ++count;
            }
        }
        return count;
    }

    // Nothing to attach to is silent. A driver that prints "waiting" every 500 ms is a driver the owner stops reading.
    void WaitingIsSilent()
    {
        AttachPlan plan;
        for (int poll = 0; poll < 10; ++poll)
        {
            CHECK(plan.OnPoll(Nothing()).empty());
        }
        CHECK(!plan.IsAttached());
    }

    // The game starts after the tool: found, attached once, and not attached again on every later poll.
    void GameStartedLaterIsAttachedOnce()
    {
        AttachPlan plan;
        CHECK(plan.OnPoll(Nothing()).empty());

        const std::vector<Step> first = plan.OnPoll(Claimed(1284));
        CHECK(first.size() == 1);
        CHECK(first[0].action == Action::Attach);
        CHECK(first[0].pid == 1284);
        CHECK(plan.IsAttached());

        for (int poll = 0; poll < 5; ++poll)
        {
            CHECK(plan.OnPoll(Claimed(1284)).empty());
        }
        CHECK(plan.AttachedPid() == 1284);
    }

    // A restart is a new pid: the old attachment is reported lost and the new process is attached in the same poll.
    void RestartIsLostThenAttached()
    {
        AttachPlan plan;
        (void)plan.OnPoll(Claimed(1284));
        CHECK(plan.AttachedPid() == 1284);

        Poll restart = Claimed(9372);
        restart.attachedAlive = false; // the host matched the name to a different pid
        const std::vector<Step> steps = plan.OnPoll(restart);
        CHECK(steps.size() == 2);
        CHECK(steps[0].action == Action::Lost);
        CHECK(steps[0].pid == 1284);
        CHECK(steps[1].action == Action::Attach);
        CHECK(steps[1].pid == 9372);
        CHECK(plan.AttachedPid() == 9372);
    }

    // The game exits and later comes back with the same executable: lost first, then a fresh attach.
    void ExitThenReturnIsAttachedAgain()
    {
        AttachPlan plan;
        (void)plan.OnPoll(Claimed(1284));

        auto lost = plan.OnPoll(Nothing(false));
        CHECK(lost.size() == 1);
        CHECK(lost[0].action == Action::Lost);
        CHECK(!plan.IsAttached());

        const std::vector<Step> back = plan.OnPoll(Claimed(4242));
        CHECK(back.size() == 1);
        CHECK(back[0].action == Action::Attach);
    }

    // A second inject into a process that already has the tap does nothing. Say it once, and keep consuming its wire.
    void AlreadyLoadedIsSaidOnceAndCountsAsAttached()
    {
        AttachPlan plan;
        const std::vector<Step> steps = plan.OnPoll(Claimed(777, true));
        CHECK(steps.size() == 1);
        CHECK(steps[0].action == Action::AlreadyLoaded);
        CHECK(steps[0].pid == 777);
        CHECK(plan.IsAttached());

        CHECK(plan.OnPoll(Claimed(777, true)).empty());
        CHECK(plan.AttachedPid() == 777);

        // After a restart the check runs again for the new pid: a fresh process does not have it loaded.
        Poll restart = Claimed(888, false);
        restart.attachedAlive = false;
        const std::vector<Step> afterRestart = plan.OnPoll(restart);
        CHECK(CountOf(afterRestart, Action::Lost) == 1);
        CHECK(CountOf(afterRestart, Action::Attach) == 1);
    }

    // A refusal is the feature: one line, once per process, and the driver keeps watching for a real game.
    void RefusalIsPrintedOncePerProcess()
    {
        AttachPlan plan;
        const std::vector<Step> first = plan.OnPoll(RefusedPoll(3804, "diag adapter: refused Train.exe; saw: ..."));
        CHECK(first.size() == 1);
        CHECK(first[0].action == Action::Refused);
        CHECK(first[0].detail.find("diag adapter:") == 0);

        for (int poll = 0; poll < 5; ++poll)
        {
            CHECK(plan.OnPoll(RefusedPoll(3804, "diag adapter: refused Train.exe; saw: ...")).empty());
        }

        // The real game starts while the refused process is still running: attach, no second refusal.
        const std::vector<Step> attach = plan.OnPoll(Claimed(5555));
        CHECK(attach.size() == 1);
        CHECK(attach[0].action == Action::Attach);
        CHECK(CountOf(attach, Action::Refused) == 0);
    }

    // A failed inject must not latch, and it must not be retried on the very next poll: the first live run burned three
    // attempts in 1.5 s against a game that was still starting, then gave up on a healthy process.
    void FailedAttachWaitsBeforeRetry()
    {
        AttachPlan plan;
        (void)plan.OnPoll(Claimed(1284));

        (void)plan.OnAttachFailed(1284);
        CHECK(!plan.IsAttached());

        for (int poll = 0; poll < kCooldownPolls; ++poll)
        {
            CHECK(plan.OnPoll(Claimed(1284)).empty());
        }

        const std::vector<Step> retry = plan.OnPoll(Claimed(1284));
        CHECK(retry.size() == 1);
        CHECK(retry[0].action == Action::Attach);
        CHECK(retry[0].pid == 1284);
    }

    // Three failures for one process, then silence: a driver that retries forever hides the second failure.
    void AttachFailuresGiveUpAfterTheLimit()
    {
        AttachPlan plan;
        (void)plan.OnPoll(Claimed(1284));

        int gaveUp = 0;
        for (int attempt = 0; attempt < kMaxAttachFailures; ++attempt)
        {
            gaveUp += CountOf(plan.OnAttachFailed(1284), Action::GaveUp);
            if (attempt + 1 < kMaxAttachFailures)
            {
                for (int poll = 0; poll < kCooldownPolls; ++poll)
                {
                    CHECK(plan.OnPoll(Claimed(1284)).empty());
                }
                const std::vector<Step> again = plan.OnPoll(Claimed(1284));
                CHECK(again.size() == 1);
                CHECK(again[0].action == Action::Attach);
            }
        }
        CHECK(gaveUp == 1);

        // Given up: silent on the same pid, and ready for a different one.
        for (int poll = 0; poll < 5; ++poll)
        {
            CHECK(plan.OnPoll(Claimed(1284)).empty());
        }
        const std::vector<Step> other = plan.OnPoll(Claimed(9999));
        CHECK(other.size() == 1);
        CHECK(other[0].action == Action::Attach);
    }

    // A recycled pid is not the pid that failed, once another process has answered in between.
    void GaveUpDoesNotOutliveTheProcess()
    {
        AttachPlan plan;
        (void)plan.OnPoll(Claimed(1284));
        for (int attempt = 0; attempt < kMaxAttachFailures; ++attempt)
        {
            (void)plan.OnAttachFailed(1284);
        }
        CHECK(plan.OnPoll(Claimed(1284)).empty());

        // The game exits, so nothing answers, then the same pid number comes back.
        CHECK(plan.OnPoll(Nothing(false)).empty());
        const std::vector<Step> reused = plan.OnPoll(Claimed(1284));
        CHECK(reused.size() == 1);
        CHECK(reused[0].action == Action::Attach);
    }

    void ModuleNameIsTheLastSegment()
    {
        CHECK(ModuleNameOf("shim-unreal/out/LltUnrealShim.dll") == "LltUnrealShim.dll");
        CHECK(ModuleNameOf("loader\\out\\LltTap.Native.dll") == "LltTap.Native.dll");
        CHECK(ModuleNameOf("LltTap.Il2Cpp.dll") == "LltTap.Il2Cpp.dll");
        CHECK(ModuleNameOf("") == "");
    }
} // namespace

int main()
{
    WaitingIsSilent();
    GameStartedLaterIsAttachedOnce();
    RestartIsLostThenAttached();
    ExitThenReturnIsAttachedAgain();
    AlreadyLoadedIsSaidOnceAndCountsAsAttached();
    RefusalIsPrintedOncePerProcess();
    FailedAttachWaitsBeforeRetry();
    AttachFailuresGiveUpAfterTheLimit();
    GaveUpDoesNotOutliveTheProcess();
    ModuleNameIsTheLastSegment();

    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
