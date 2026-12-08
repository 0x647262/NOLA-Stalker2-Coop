#pragma once
// A4: decide whether a #IDS frame is current enough to rebuild drop state.
// Missing version or an older sequence inside the same epoch must never
// reconstruct; only a current version (or a new epoch) applies.

#include <string>

namespace s2m_items
{
    namespace a4
    {
        enum class Verdict
        {
            apply,
            stale,
            missing
        };

        inline Verdict version_ok(bool hasVer, const std::string& epoch, long long seq, const std::string& curEpoch, long long seen)
        {
            if (!hasVer) return Verdict::missing;
            if (!epoch.empty() && epoch == curEpoch && seq <= seen) return Verdict::stale;
            return Verdict::apply;
        }
    }
}
