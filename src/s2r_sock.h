#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#pragma comment(lib, "ws2_32.lib")

#include <string>
#include <unordered_map>
#include <utility>

namespace s2r::sock
{
    class WsaScope
    {
        bool started_ = false;

      public:
        WsaScope() = default;
        ~WsaScope() { reset(); }
        WsaScope(const WsaScope&) = delete;
        WsaScope& operator=(const WsaScope&) = delete;
        WsaScope(WsaScope&& o) noexcept : started_(std::exchange(o.started_, false)) {}
        WsaScope& operator=(WsaScope&& o) noexcept
        {
            if (this != &o)
            {
                reset();
                started_ = std::exchange(o.started_, false);
            }
            return *this;
        }

        bool init()
        {
            if (started_) return true;
            WSADATA wsa{};
            if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
            started_ = true;
            return true;
        }

        void reset()
        {
            if (started_)
            {
                WSACleanup();
                started_ = false;
            }
        }

        bool started() const { return started_; }
        explicit operator bool() const { return started_; }
    };

    inline double clock_s()
    {
        static const double inv = []
        {
            LARGE_INTEGER f{};
            QueryPerformanceFrequency(&f);
            return f.QuadPart > 0 ? 1.0 / (double)f.QuadPart : 0.0;
        }();
        LARGE_INTEGER c{};
        QueryPerformanceCounter(&c);
        return (double)c.QuadPart * inv;
    }

    inline void disable_connreset(SOCKET s)
    {
        if (s == INVALID_SOCKET) return;
        BOOL off = FALSE;
        DWORD ret = 0;
        WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &ret, nullptr, nullptr);
    }

    inline void configure_udp(SOCKET s, bool nonblocking = true, int rcvbuf = (1 << 20), int sndbuf = (1 << 20))
    {
        if (s == INVALID_SOCKET) return;
        if (nonblocking)
        {
            u_long nb = 1;
            ioctlsocket(s, FIONBIO, &nb);
        }
        if (rcvbuf > 0) setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf));
        if (sndbuf > 0) setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sndbuf), sizeof(sndbuf));
        disable_connreset(s);
    }

    class UdpSock
    {
        SOCKET s_ = INVALID_SOCKET;

      public:
        UdpSock() = default;
        explicit UdpSock(SOCKET s) : s_(s) {}
        ~UdpSock() { close(); }
        UdpSock(const UdpSock&) = delete;
        UdpSock& operator=(const UdpSock&) = delete;
        UdpSock(UdpSock&& o) noexcept : s_(std::exchange(o.s_, INVALID_SOCKET)) {}
        UdpSock& operator=(UdpSock&& o) noexcept
        {
            if (this != &o)
            {
                close();
                s_ = std::exchange(o.s_, INVALID_SOCKET);
            }
            return *this;
        }

        SOCKET get() const { return s_; }
        bool valid() const { return s_ != INVALID_SOCKET; }
        explicit operator bool() const { return valid(); }
        SOCKET release() { return std::exchange(s_, INVALID_SOCKET); }

        void reset(SOCKET s = INVALID_SOCKET)
        {
            if (s_ != INVALID_SOCKET) closesocket(s_);
            s_ = s;
        }

        void close() { reset(INVALID_SOCKET); }

        void configure(bool nonblocking = true, int rcvbuf = (1 << 20), int sndbuf = (1 << 20)) const
        {
            configure_udp(s_, nonblocking, rcvbuf, sndbuf);
        }
    };

    class WaitTimer
    {
        HANDLE h_ = nullptr;

      public:
        WaitTimer()
        {
            h_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            if (!h_) h_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        }
        ~WaitTimer()
        {
            if (h_) CloseHandle(h_);
        }
        WaitTimer(const WaitTimer&) = delete;
        WaitTimer& operator=(const WaitTimer&) = delete;
        WaitTimer(WaitTimer&& o) noexcept : h_(std::exchange(o.h_, nullptr)) {}
        WaitTimer& operator=(WaitTimer&& o) noexcept
        {
            if (this != &o)
            {
                if (h_) CloseHandle(h_);
                h_ = std::exchange(o.h_, nullptr);
            }
            return *this;
        }

        HANDLE handle() const { return h_; }
        bool valid() const { return h_ != nullptr; }
        explicit operator bool() const { return valid(); }

        bool arm_ms(double ms, LONGLONG min_ticks = 1000) const
        {
            if (!h_) return false;
            LONGLONG ticks = (LONGLONG)(ms * 10000.0);
            if (ticks < min_ticks) ticks = min_ticks;
            LARGE_INTEGER due{};
            due.QuadPart = -ticks;
            return SetWaitableTimer(h_, &due, 0, nullptr, nullptr, FALSE) != FALSE;
        }
    };

    class WarnThrottle
    {
        double interval_s_ = 5.0;
        std::unordered_map<std::string, double> last_;

      public:
        explicit WarnThrottle(double interval_s = 5.0) : interval_s_(interval_s) {}

        bool allow(const char* key, double now)
        {
            auto it = last_.find(key);
            if (it != last_.end() && now - it->second < interval_s_) return false;
            last_[key] = now;
            return true;
        }

        bool allow(const char* key) { return allow(key, clock_s()); }

        void clear() { last_.clear(); }
    };
}
