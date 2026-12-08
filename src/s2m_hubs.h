#pragma once

namespace s2m::hubs
{
    struct HubPoint
    {
        const char* sid;
        double x, y, z;
    };

    inline constexpr HubPoint kHubs[] = {
        {"terricon", 421180, 412370, 2120},      {"asylum", 478540, 526470, 340},
        {"sultansk", 665202, 617990, 252},       {"rookievillage", 445964, 657845, -2349},
        {"concreteplant", 498260, 379420, 849},  {"rostok", 321267, 412054, 360},
        {"yanov", 215900, 270210, 946},          {"malahit", 107594, 471669, 424},
        {"himzavod", 318986, 526376, 613},       {"zalesie", 398700, 545500, 990},
        {"pripyat", 232150, 159790, 1114},       {"kazkovy", 259517, 599445, 568},
        {"purification_facility", 409220, 258260, 1040},
        {"bunker", 384673, 341937, 565},
    };
}
