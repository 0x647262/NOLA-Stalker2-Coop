#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace RC
{
class CppUserModBase;
}
namespace RC::Unreal
{
class UFunction;
}

namespace x0::hot
{
struct DetourHandle
{
    virtual ~DetourHandle() = default;
    virtual bool is_hooked() = 0;
    virtual bool unhook_safe() = 0;
};

struct Reg
{
    std::mutex mu;
    std::vector<DetourHandle *> dets;
    std::vector<uint64_t> cbs;
    struct Ufn
    {
        RC::Unreal::UFunction *f;
        std::pair<int, int> ids;
        int32_t idx;
    };
    std::vector<Ufn> ufns;
    std::vector<std::function<void()>> downs;
};

inline Reg &reg()
{
    static Reg r;
    return r;
}

inline uint64_t cb(uint64_t id)
{
    std::lock_guard<std::mutex> g(reg().mu);
    reg().cbs.push_back(id);
    return id;
}

std::pair<int, int> ufn(RC::Unreal::UFunction *f, std::pair<int, int> ids);

inline void on_shutdown(std::function<void()> f)
{
    std::lock_guard<std::mutex> g(reg().mu);
    reg().downs.push_back(std::move(f));
}

inline std::string detour_summary()
{
    std::lock_guard<std::mutex> g(reg().mu);
    size_t total = reg().dets.size(), hooked = 0;
    for (auto *d : reg().dets)
        if (d && d->is_hooked())
            ++hooked;
    return std::to_string(hooked) + "/" + std::to_string(total) + " detours, " + std::to_string(reg().cbs.size()) +
           " cbs, " + std::to_string(reg().ufns.size()) + " ufn";
}

RC::CppUserModBase *wrap(RC::CppUserModBase *m);
int shutdown_all();
} // namespace x0::hot
