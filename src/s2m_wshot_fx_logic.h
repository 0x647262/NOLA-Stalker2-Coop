#pragma once
// C7 shot FX scheduling helpers. The network sequence identifies one shot
// entry; each pellet/part needs its own key so a retry cannot duplicate FX.

#include <cmath>
#include <cstdint>
#include <string>

namespace s2m_wshot
{
    namespace fx
    {
        inline uint64_t key_of(double seq, int part)
        {
            const long long s = (std::isfinite(seq) && seq > 0 && seq < 9e15) ? static_cast<long long>(std::llround(seq)) : 0;
            return static_cast<uint64_t>(s) * 1000u + static_cast<uint64_t>(part < 1 ? 1 : part);
        }

        inline bool retry_allowed(double now, double until)
        {
            return std::isfinite(until) && now < until;
        }

        inline double classify_far(double dist_cm, double lim_cm)
        {
            if (!std::isfinite(dist_cm)) return 0.0;
            const double lim = lim_cm > 0 ? lim_cm : 12000.0;
            return dist_cm > lim ? 1.0 : 0.0;
        }

        // Far-body anchor: the partner has no local actor, but the host snapshot
        // still carries the position. Put the shot FX at the remote pawn, at eye
        // height, facing the snapshot aim/yaw. A missing position is not an
        // anchor; callers then keep the explicit suppression path.
        struct Anchor
        {
            bool ok = false;
            double x = 0, y = 0, z = 0, pitch = 0, yaw = 0;
        };

        inline Anchor far_anchor(bool snap_ok, bool has_pos, double x, double y, double z, bool has_pt, double pt, double yaw, double eye_cm)
        {
            Anchor a;
            if (!snap_ok || !has_pos || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return a;
            a.ok = true;
            a.x = x;
            a.y = y;
            a.z = z + (std::isfinite(eye_cm) && eye_cm > 0 ? eye_cm : 140.0);
            a.pitch = has_pt && std::isfinite(pt) ? pt : 0.0;
            a.yaw = std::isfinite(yaw) ? yaw : 0.0;
            return a;
        }
    }
}
