// RX-13: the attach decisions, with no handle in sight. See TapDriver.h for why each transition exists.
#include "TapDriver.h"

namespace llt::tap::driver
{
    std::vector<Step> AttachPlan::OnPoll(const Poll &poll)
    {
        std::vector<Step> steps;

        // A process that is not the one we failed on is a new chance. This also clears a pid that was given up on, so a
        // recycled pid is not silently skipped for the rest of the session.
        if (m_failedPid != 0 && poll.candidate.pid != m_failedPid)
        {
            m_failedPid = 0;
            m_failures = 0;
            m_cooldown = 0;
            m_gaveUp = false;
        }

        if (m_attached != 0 && poll.candidate.pid != 0 && poll.candidate.pid != m_attached)
        {
            // Restart. The old pid may still be visible for a moment while it shuts down; the name now answers with a
            // different process, which is the fact that matters.
            steps.push_back({Action::Lost, m_attached, "the process this tap was attached to is gone"});
            m_attached = 0;
        }
        else if (m_attached != 0 && !poll.attachedAlive)
        {
            steps.push_back({Action::Lost, m_attached, "the process exited; waiting for it to start again"});
            m_attached = 0;
        }

        if (poll.candidate.pid == 0)
        {
            if (poll.refusal.pid != 0 && poll.refusal.pid != m_refused)
            {
                m_refused = poll.refusal.pid;
                steps.push_back({Action::Refused, poll.refusal.pid, poll.refusal.line});
            }
            return steps;
        }

        if (poll.candidate.pid == m_attached || (m_gaveUp && poll.candidate.pid == m_failedPid))
        {
            return steps;
        }

        if (poll.candidate.tapLoaded)
        {
            m_attached = poll.candidate.pid;
            if (m_announced != poll.candidate.pid)
            {
                m_announced = poll.candidate.pid;
                steps.push_back({Action::AlreadyLoaded, poll.candidate.pid,
                    "the tap is already loaded in this process; a second inject would do nothing"});
            }
            return steps;
        }

        if (m_cooldown > 0)
        {
            --m_cooldown;
            return steps;
        }

        m_attached = poll.candidate.pid;
        steps.push_back({Action::Attach, poll.candidate.pid, "injecting the adapter's binary"});
        return steps;
    }

    std::vector<Step> AttachPlan::OnAttachFailed(const std::uint32_t pid)
    {
        std::vector<Step> steps;
        if (m_attached == pid)
        {
            m_attached = 0;
        }
        if (m_failedPid != pid)
        {
            m_failedPid = pid;
            m_failures = 0;
        }
        ++m_failures;
        m_cooldown = kCooldownPolls;
        if (m_failures >= kMaxAttachFailures && !m_gaveUp)
        {
            m_gaveUp = true;
            steps.push_back({Action::GaveUp, pid,
                "the injector failed " + std::to_string(m_failures) +
                    " time(s); not trying again until a different process answers"});
        }
        return steps;
    }

    void AttachPlan::Reset() noexcept
    {
        m_attached = 0;
        m_announced = 0;
        m_refused = 0;
        m_failedPid = 0;
        m_failures = 0;
        m_cooldown = 0;
        m_gaveUp = false;
    }

    std::string ModuleNameOf(const std::string &tapBinary)
    {
        const std::size_t slash = tapBinary.find_last_of("\\/");
        return slash == std::string::npos ? tapBinary : tapBinary.substr(slash + 1);
    }
} // namespace llt::tap::driver
