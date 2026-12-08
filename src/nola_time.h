#pragma once
// Session-owned clock sentinel bridge. Modules that only need log timestamps
// (items, damage, quest) call these without a direct dependency on Session.
// Without a session (offline tests, early boot) every query reports "missing"
// and callers omit the field instead of falling back to raw wall deltas.

#include <string>

namespace nola
{
    namespace time
    {
        using Fn = bool (*)(long long wallMs, long long& out);
        using FnView = bool (*)(int view, long long wallMs, long long& out);
        struct Api
        {
            Fn local = nullptr;          // local wall ms -> local sentinel ms
            Fn peer = nullptr;           // peer wall ms (view 0) -> local sentinel ms (needs CLK1)
            FnView peerView = nullptr;   // peer wall ms (per view) -> local sentinel ms
        };
        inline Api& api()
        {
            static Api a;
            return a;
        }
        inline void bind(const Api& a) { api() = a; }
        inline bool local(long long wallMs, long long& out) { return api().local && api().local(wallMs, out); }
        inline bool peer(long long wallMs, long long& out) { return api().peer && api().peer(wallMs, out); }
        inline bool peerView(int view, long long wallMs, long long& out)
        {
            if (api().peerView) return api().peerView(view, wallMs, out);
            return view == 0 && peer(wallMs, out);
        }
        inline std::string st(long long wallMs)
        {
            long long v = 0;
            return local(wallMs, v) ? " st=" + std::to_string(v) : std::string();
        }
        inline std::string stPeer(long long wallMs)
        {
            long long v = 0;
            return peer(wallMs, v) ? " st=" + std::to_string(v) : std::string();
        }
    }
}
