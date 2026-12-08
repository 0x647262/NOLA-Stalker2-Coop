#pragma once
#include <cmath>

namespace nola::math
{
    inline constexpr double kPi = 3.14159265358979323846;
    inline constexpr double kDegToRad = kPi / 180.0;
    inline constexpr double kRadToDeg = 180.0 / kPi;

    inline double deg_to_rad(double deg) { return deg * kDegToRad; }
    inline double rad_to_deg(double rad) { return rad * kRadToDeg; }

    inline bool qnorm(double q[4])
    {
        double m = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        if (m <= 1e-12) return false;
        double inv = 1.0 / m;
        q[0] *= inv;
        q[1] *= inv;
        q[2] *= inv;
        q[3] *= inv;
        return true;
    }
}
