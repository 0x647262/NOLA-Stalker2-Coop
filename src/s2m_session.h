#pragma once
#include "nola_loglevel.h"
#include "s2r_link_logic.h"
#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace s2m
{

struct Val
{
    int t = 0;
    double n = 0;
    std::string s;
    std::string str() const;
    bool operator==(const Val &o) const
    {
        return t == o.t && n == o.n && s == o.s;
    }
};

struct Clock
{
    double gs = 0;
    double gt = 0;
    std::optional<double> wt;
};

struct Bed
{
    std::string key;
    int cur = -1;
};

struct EmSnap
{
    bool ok = false;
    bool drift = false;
    bool on = false;
    bool paused = false;
    double start = 0.0;
    double end = 0.0;
    double since = 0.0;
};

struct RemoteInfo
{
    double recv = 0;
    std::optional<double> t;
    std::string sid;
    std::string hello;
    std::string manifest;
    std::string detail;
    bool left = false;
    bool bye = false;
    bool local = false;
};

struct RemotePos
{
    double x = 0, y = 0, z = 0, yaw = 0, recv = 0;
};

enum class SetTime
{
    NoMgr,
    Fail,
    Ok
};

class SessionEnv
{
  public:
    virtual ~SessionEnv()
    {
    }
    virtual double clock() = 0;
    virtual long long unixTime() = 0;
    // Wall clock in milliseconds. The default keeps old test environments working;
    // the game environment overrides it with the precise system clock.
    virtual long long wallMs()
    {
        return unixTime() * 1000;
    }
    virtual void log(const std::string &line) = 0;
    virtual void log(nola::LogLevel, const std::string &line)
    {
        log(line);
    }
    virtual void screen(const char *, const std::string &, double)
    {
    }
    virtual void screenClear(const char *)
    {
    }
    virtual bool host() = 0;
    virtual bool coop()
    {
        return true;
    }

    virtual double fnum(const char *key, double def) = 0;
    virtual std::string fstr(const char *key, const std::string &def) = 0;
    virtual int ftype(const char *key) = 0;
    virtual Val fget(const char *key) = 0;
    virtual void fset(const char *key, const Val &v) = 0;

    virtual bool x1part(const char *tag, std::string &out) = 0;
    virtual int remoteWx() = 0;
    virtual bool remoteTod(const char *key, double &out) = 0;
    virtual bool remote(RemoteInfo &out) = 0;
    virtual bool remotePos(RemotePos &out) = 0;
    virtual int views()
    {
        return 1;
    }
    virtual int maxClients()
    {
        return 1;
    }
    virtual int viewPid(int v)
    {
        return v == 0 ? (host() ? 1 : 0) : -1;
    }
    virtual bool remoteView(int v, RemoteInfo &out)
    {
        return v == 0 && remote(out);
    }
    // This process and the peer on view `v` as the link handshake told them. False when the transport did not
    // exchange them.
    virtual bool linkSelf(s2r::link::Ident &)
    {
        return false;
    }
    virtual bool linkPeer(int, s2r::link::PeerLink &)
    {
        return false;
    }
    virtual bool x1partView(int v, const char *tag, std::string &out)
    {
        return v == 0 && x1part(tag, out);
    }
    virtual bool remotePosView(int v, RemotePos &out)
    {
        return v == 0 && remotePos(out);
    }
    virtual int viewState(int v)
    {
        return v == 0 ? 1 : 0;
    }
    virtual double viewLastRxAge(int v)
    {
        (void)v;
        return -1.0;
    }
    virtual bool sxBusy()
    {
        return false;
    }
    // True while the loading-screen hold is splicing the join save. A host
    // config that has not arrived yet is still in transit, not missing.
    virtual bool lsholdBusy()
    {
        return false;
    }
    virtual int myPid()
    {
        return host() ? 0 : 1;
    }
    virtual void onPeerSilent() = 0;
    virtual void onNewSession() = 0;
    virtual std::string myNonce() = 0;
    virtual std::string modVer() = 0;
    virtual std::string coreVer() = 0;
    virtual std::string buildMd5() = 0;
    virtual std::string modManifest() = 0;
    virtual std::string overlayPakSig()
    {
        return {};
    }
    virtual std::string binMods()
    {
        return {};
    }
    virtual std::string modDetail()
    {
        return {};
    }
    // Budget for the #MH payload measured per peer; 0 = not measured yet.
    virtual int modDetailBudget()
    {
        return 0;
    }
    virtual std::string modDetailForBudget(int budget)
    {
        (void)budget;
        return modDetail();
    }

    virtual bool readClock(Clock &c) = 0;
    virtual int targetWeather() = 0;
    virtual bool getReqDur(double &d) = 0;
    virtual bool setReqDur(double d) = 0;
    virtual SetTime cmdSetTime(int h, int m, int s, bool weather) = 0;
    virtual bool cmdWeather(bool force, int w) = 0;
    virtual bool cmdEm(const char *fn) = 0;
    virtual bool cmdStartSleep() = 0;
    virtual bool cmdSkipHours(int h) = 0;
    virtual bool cmdUnkillable(const std::string &uid, bool on) = 0;
    virtual int emissionActive() = 0;
    virtual bool emRead(double gs, EmSnap &out)
    {
        (void)gs;
        (void)out;
        return false;
    }
    virtual bool emShift(double gs, double deltaS, EmSnap &out)
    {
        (void)gs;
        (void)deltaS;
        (void)out;
        return false;
    }

    virtual bool ioPawn(uintptr_t &addr) = 0;
    virtual bool anyPawn(uintptr_t &addr) = 0;
    virtual bool pawnSleeping() = 0;
    virtual bool pawnAlive(bool &v) = 0;
    virtual bool pawnHp(double &v) = 0;
    virtual bool pawnGuid(std::string &uid) = 0;
    virtual bool getSleepiness(double &v) = 0;
    virtual bool setSleepiness(double v) = 0;
    virtual bool applyWeirdFlowerWakeEffect()
    {
        return false;
    }
    virtual bool getHunger(double &v) = 0;
    virtual bool forceSetHp(double v) = 0;
    virtual bool localPos(double &x, double &y, double &z) = 0;
    virtual bool tpfNow(double x, double y, double z, double yaw, const char *why) = 0;

    virtual void beds(std::vector<Bed> &out) = 0;
    virtual bool bedSet(const std::string &key, int v) = 0;

    virtual bool nodeathDead() = 0;
    virtual bool lifeDown() = 0;
    virtual std::string ftLock() = 0;
    virtual bool cineGodHeld() = 0;

    virtual bool gamePaused(bool &paused) = 0;
    virtual bool setGamePaused(bool paused, bool &ret) = 0;
    virtual bool inCinematic() = 0;
    virtual std::string hcKeys()
    {
        return {};
    }
    virtual std::string customName()
    {
        return {};
    }
    virtual std::string steamName()
    {
        return {};
    }
    virtual std::string nameSeed()
    {
        return {};
    }
};
using Env = SessionEnv;

struct Peer
{
    std::string state = "none";
    int live = 0;
    bool loopback = false;
    bool warned = false;
    bool firstSeen = false;
    bool helloOk = false;
    std::optional<double> firstT;
    bool hasId = false;
    std::string id, sid, nonce, role, mod, core, diff, manifest, detail, name;
    bool detailChecked = false, modWarned = false;
    double sessAt = -1e9;
    int detailBad = 0;
    int ups = 0;
    int sessions = 0;
    int lefts = 0;
    double silentAt = 0;
    double leftAt = 0;
    bool loading = false;
    double lastTick = -1e9;
};

struct Stats
{
    std::optional<double> sl, hp, hu;
};

struct Pre
{
    bool valid = false;
    Clock c;
    Stats st;
    double at = 0;
};

struct Mine
{
    int seq = 0;
    long long ts = 0;
    char st = 'S';
    double h = 0;
    double t0 = 0;
    Pre pre;
    double lim = 0;
    double untilT = 0;
    std::optional<double> endAt, ok, done, woke;
    std::string no;
    char ra = 0;
    int nv = 1;
    std::map<int, char> va;
};

struct Fol
{
    std::string key;
    int seq = 0;
    long long ts = 0;
    double t0 = 0;
    Pre pre;
    std::optional<double> h;
    std::string phase;
    std::optional<double> virt, nat, cancel, closed, undone, doneAt;
    bool skip = false;
    bool toastShown = false;
    bool wfJump = false;
    int view = 0;
    int pid = -1;
};

struct Ans
{
    int seq = 0;
    long long ts = 0;
    char a = '-';
    double untilT = 0;
    int pid = -1;
};

class Session
{
  public:
    explicit Session(Env &env);
    void tick100();
    void tick1000();
    void onSnapshot();
    void onHc(const std::string &payload);
    void onClock(int view, const std::string &payload);
    void onClockReply(int view, const std::string &payload);
    void onFlagChanged(const std::string &key, const Val &after);
    std::string outHello();
    std::string outManifest();
    std::string outManifestDetail();
    std::string outEm();
    std::string outTail();
    // Dedicated #HC producer: full on content change, keyframe every few seconds,
    // empty when byte-identical. Never consumed by the shared SL/SB tail.
    std::string outHc();
    // Clock sentinel exchange (#CK request / #CR reply) and conversions.
    std::string outClock();
    std::string outClockReply();
    std::string outClockView(int view);
    std::string outClockReplyView(int view);
    void clockPing();
    std::string clockState() const;
    bool sentinelLocal(long long wallMs, long long &out) const;
    bool sentinelPeer(long long peerWallMs, long long &out) const;
    bool sentinelPeerView(int view, long long peerWallMs, long long &out) const;
    bool hcAdopted(const std::string &key) const
    {
        return hc_.ad.count(key) != 0;
    }
    bool hcOwn(const std::string &key, Val &out) const
    {
        if (!hc_.ad.count(key))
            return false;
        auto it = hc_.own.find(key);
        out = (it != hc_.own.end()) ? it->second : Val{};
        return true;
    }
    void hcSetOwn(const std::string &key, const Val &v)
    {
        if (hc_.ad.count(key))
            hc_.own[key] = v;
    }
    std::string headTimeFields();
    bool emNoSave() const
    {
        return em_.noSave;
    }
    bool emGod() const
    {
        return !em_.god.empty();
    }
    bool emPaused() const
    {
        return em_.paused;
    }
    bool emSaveHeld() const
    {
        return em_.saveHold;
    }
    bool emSaveBegin(const char *why = "save");
    bool emSaveEnd(const char *why = "done");
    bool emResumeManual();
    int wtBackBlocked() const
    {
        return wtBackBlk_;
    }
    std::string status() const;
    std::string modStatus() const;
    std::string localName() const;
    std::string localNameSource() const;
    std::string outName() const;
    std::string peerName(int view) const;
    const Peer &peer() const
    {
        return peer_;
    }
    int errors() const
    {
        return errs_;
    }
    bool setGameTime(int h, int m, int s, const std::string &why, bool weather);

    static const char *kHcKeys;

  private:
    struct Wx
    {
        std::optional<uintptr_t> paddr;
        int sess = -1;
        bool instant = false;
        bool done = false;
        double lockAt = 0;
        std::optional<double> checkAt;
        int checkWant = 0;
        std::string checkHow;
        bool retried = false;
        int host = -2;
        int mine = -2;
        int setTo = -2;
        double next = 0;
        double retryAt = 0;
        int slot8Log = 0;
        bool em7Done = false;
        bool em7Active = false;
        bool em7SawHostOn = false;
        bool em7PrevHostOn = false;
        double em7Since = 0.0;
        double em7DoneAt = 0.0;
        double em7HoldUntil = 0.0;
        int em7DoneN = -1;
        double em7Log = -1e9;
        void resetEm7Wave()
        {
            em7Done = false;
            em7Active = false;
            em7SawHostOn = false;
            em7Since = 0.0;
            em7DoneAt = 0.0;
            em7HoldUntil = 0.0;
            em7DoneN = -1;
            em7Log = -1e9;
        }
    };
    struct Em
    {
        int n = 0;
        std::optional<bool> on;
        double at = 0;
        bool paused = false;
        bool saveHold = false;
        double saveHoldAt = 0;
        double pauseRetryAt = 0;
        double releaseRetryAt = 0;
        int pauseRetries = 0;
        std::optional<uintptr_t> addr;
        double stopAt = 0;
        int stops = 0;
        std::optional<double> offAt;
        std::optional<double> newAt;
        std::optional<double> gs0;
        bool ran = false;
        std::string god;
        double godAt = 0;
        bool godLogged = false;
        std::optional<double> hp;
        double calmAt = 0;
        bool noSave = false;
        std::optional<double> hostOnAt, mineOn;
        bool armed = false;
        bool ron = false;
        int hk = 0;
        std::optional<double> hostSince;
        int seenK = -1;
        int chkK = -1;
        int startedN = -1;
        bool alignDisabled = false;
        int alignSeq = -1;
        int seqAligns = 0;
        double alignAt = -1e9;
        double hostRxAt = -1e9;
        int hostRxSeq = -1;
        double hostSinceGs = -1.0;
        bool hasHostSince = false;
        double outSinceGs = -1.0;
        bool hasOutSince = false;
        int alignSess = -1;
        void resetAlignWave()
        {
            alignSeq = -1;
            seqAligns = 0;
            alignAt = -1e9;
            hostRxAt = -1e9;
            hostRxSeq = -1;
            hostSinceGs = -1.0;
            hasHostSince = false;
        }
    };
    struct Sl
    {
        int seq = 0;
        bool active = false;
        std::optional<uintptr_t> addr;
        std::optional<bool> wasSlp;
        double nextAt = -1000;
        double hurtAt = -1000;
        std::optional<double> lastHp;
        double jumpAt = -1000;
        Pre pre, prePrev;
        std::optional<Mine> mine;
        std::optional<Fol> fol;
        std::optional<Ans> ans;
        std::string rkey;
        std::string rkeyV[4];
        double coolUntil = -1000;
        std::optional<double> park;
        std::string busyTx;
        char obusy = 0;
        char bedOff = 0;
        double bedAt = 0;
        std::map<std::string, int> bedSv;
    };
    struct Hc
    {
        std::map<std::string, Val> own, ad;
        std::string sumKey, mdKey, noLog, lastAdopt;
        std::optional<double> noAt;
        // First #HC ever received for the current peer. Once set, the missing
        // config watchdog must not re-arm: a peer that already sent its config
        // is only omitting unchanged keyframes, not failing to answer.
        bool gotAny = false;
        std::string gotId;
        std::string outS;
        double outAt = 0;
        bool hasOut = false;
        std::string lastSent;
        double lastSentAt = -1e9;
        std::string forceKey;
        uint64_t omitN = 0;
        double logAt = -1e9;
        double lastFullAt = -1e9;
        bool inSync = false;
        std::string rxBuf;
        bool hasRx = false;
    };
    // Per-session clock sentinel. All steady values are local steady milliseconds;
    // the offset/skew are only valid while `valid` and `now - at` is fresh.
    struct CkSample
    {
        double at = -1e9;
        double rttMs = 0;
        double offsetMs = 0;
        long long wallSkewLocalMs = 0;
    };
    struct Ck
    {
        bool valid = false;
        std::string nonce;
        double at = -1e9;
        double rttMs = 0, offsetMs = 0;
        long long wallSkewLocalMs = 0;
        int samples = 0;
        int rejected = 0;
        std::string lastReject;
        std::vector<CkSample> win;
    };
    struct CkReq
    {
        bool pending = false;
        bool emit = false;
        std::string nonce;
        double t0 = 0;
        long long w0 = 0;
        double sentAt = -1e9;
        long long n = 0;
    };
    struct Tb
    {
        bool on = false;
        long long wall0 = 0;
        double steady0 = 0;
        long long lastWall = 0;
        double lastSteady = 0;
        int resets = 0;
    };
    struct Np
    {
        int n = 0, sup = 0;
        double logAt = -1e9;
        std::vector<double> hits;
        std::optional<uintptr_t> addr;
        double at = 0;
        double holdUntil = 0;
    };

    double F(const char *k, double d)
    {
        return env_.fnum(k, d);
    }
    void log(const std::string &s)
    {
        env_.log(s);
    }

    void refreshClock();
    void fastTime();
    void peerTick();
    void viewsTick();
    void modCheck(Peer &p, const std::string &who);
    int playersUp() const;
    std::string leftMsg(int pid) const;
    void wxTick();
    void emTick();
    void noPause();
    void slTick();
    void sleepStep();
    void hcTick();
    void clockTick();
    void clockReply(int v, const std::string &in, double now);
    void clockAnswer(int v, const std::string &in, double now);

    void emRelease(const std::string &why);
    bool emReset(const std::string &why);
    void wxLock(double now, const std::string &why);

    std::optional<Clock> slClock();
    Stats slStats();
    bool slSetTod(std::optional<double> gt, std::optional<double> wt, const std::string &why);
    bool slSetChk(std::optional<double> gt, std::optional<double> wt, const std::string &why, std::optional<Clock> c0,
                  std::string &msg, std::optional<Clock> &r0, std::optional<Clock> &r1);
    bool slSkip(double h, const std::string &why, const Pre &pre, std::string &msg);
    void slUndo(const Pre &pre, double now, const std::string &why);
    void slBed(double now);
    void slBeds(char ob, double now);
    void slPark(std::optional<double> untilT);
    char slBusy(double now);
    void slAnswer(const Fol &Fo, char a, double now);
    void slAsk(double now, const std::string &key, int seq, long long ts, std::optional<double> h, int view = 0,
               int pid = -1);
    bool slPull(int seq, int view = 0);
    void slIn(double now);
    void slInV(double now, int v, const std::string &sg);
    int slNv();
    void slMineAns(int v, char ans, double now);
    void hcGiveBack(const std::string &why, const std::string *only);
    void hcAdopt(const std::string &rest);

    Env &env_;
    Peer peer_;
    static constexpr int kViews = 4;
    Peer vpeer_[kViews];
    Wx wx_;
    Em em_;
    Sl sl_;
    Hc hc_;
    Ck ck_[kViews];
    CkReq ckReq_[kViews];
    Tb tb_;
    std::string ckReply_[kViews];
    double ckReplyUntil_[kViews] = {-1e9, -1e9, -1e9, -1e9};
    std::string ckLastNonce_[kViews];
    double ckLastNonceAt_[kViews] = {-1e9, -1e9, -1e9, -1e9};
    double ckNext_[kViews] = {-1e9, -1e9, -1e9, -1e9};
    int ckSess_[kViews] = {-1, -1, -1, -1};
    Np np_;
    std::optional<double> gameSecs_, gtod_, wtod_;
    std::optional<int> wxCache_;
    double clkAt_ = -1e9;
    double wxAt_ = 0;
    double syncAtGt_ = 0, syncAtWt_ = 0;
    int wtBackBlk_ = 0;
    int settimeDone_ = 0;
    double mdBurstStart_ = -1e9;
    double mdPeriodicUntil_ = -1e9;
    double mdNext_ = 0;
    int mdSess_ = -1;
    int mdTxCount_ = 0;
    int mdPulseCount_ = 0;
    bool mdWasOn_ = false;
    bool cslp_ = false;
    int errs_ = 0;
    int errSleep_ = 0, errHc_ = 0, errNp_ = 0, errTick_ = 0;
};

std::unique_ptr<Session> session_create(Env &env);

inline bool pct_safe_char(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' ||
           c == '.' || c == ',' || c == ':' || c == '=' || c == '+' || c == '-';
}

inline std::string pct_encode(std::string_view s, size_t maxOut = SIZE_MAX)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(std::min(s.size(), maxOut));
    for (unsigned char c : s)
    {
        if (pct_safe_char(c))
        {
            if (out.size() + 1 > maxOut)
                break;
            out.push_back((char)c);
        }
        else
        {
            if (out.size() + 3 > maxOut)
                break;
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

inline int pct_hex_val(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

inline std::string pct_decode(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '%' && i + 2 < s.size())
        {
            int hi = pct_hex_val(s[i + 1]);
            int lo = pct_hex_val(s[i + 2]);
            if (hi >= 0 && lo >= 0)
            {
                out.push_back((char)((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

inline std::string sanitize_player_name(std::string_view raw, size_t maxBytes = 48)
{
    auto is_ws = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    };
    auto trim = [&](std::string_view v) {
        while (!v.empty() && is_ws((unsigned char)v.front()))
            v.remove_prefix(1);
        while (!v.empty() && is_ws((unsigned char)v.back()))
            v.remove_suffix(1);
        return v;
    };
    std::string_view s = trim(raw);
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\'')))
    {
        s.remove_prefix(1);
        s.remove_suffix(1);
        s = trim(s);
    }

    std::string out;
    out.reserve(std::min(s.size(), maxBytes));
    size_t i = 0;
    const size_t n = s.size();
    while (i < n)
    {
        unsigned char b = (unsigned char)s[i];
        if (b < 0x80)
        {
            ++i;
            if (b < 0x20 || b == 0x7F)
                continue;
            if (out.empty() && b == ' ')
                continue;
            if (out.size() + 1 > maxBytes)
                break;
            out.push_back((char)b);
            continue;
        }
        size_t seqLen = 0;
        if (b >= 0xC2 && b <= 0xDF && i + 1 < n && ((unsigned char)s[i + 1] & 0xC0) == 0x80)
            seqLen = 2;
        else if (b >= 0xE0 && b <= 0xEF && i + 2 < n && ((unsigned char)s[i + 1] & 0xC0) == 0x80 &&
                 ((unsigned char)s[i + 2] & 0xC0) == 0x80)
        {
            unsigned char b1 = (unsigned char)s[i + 1];
            if ((b == 0xE0 && b1 < 0xA0) || (b == 0xED && b1 >= 0xA0))
                seqLen = 0;
            else
                seqLen = 3;
        }
        else if (b >= 0xF0 && b <= 0xF4 && i + 3 < n && ((unsigned char)s[i + 1] & 0xC0) == 0x80 &&
                 ((unsigned char)s[i + 2] & 0xC0) == 0x80 && ((unsigned char)s[i + 3] & 0xC0) == 0x80)
        {
            unsigned char b1 = (unsigned char)s[i + 1];
            if ((b == 0xF0 && b1 < 0x90) || (b == 0xF4 && b1 > 0x8F))
                seqLen = 0;
            else
                seqLen = 4;
        }
        if (seqLen == 0)
        {
            ++i;
            continue;
        }
        if (out.size() + seqLen > maxBytes)
            break;
        out.append(s.substr(i, seqLen));
        i += seqLen;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

inline std::string default_player_name(int pid, std::string_view seed = {})
{
    static constexpr const char *kPool[] = {
        "Skif", "Strider", "Richter", "Strelok", "Scar", "Korshunov", "Degtyarev", "Nimble",
    };
    static constexpr size_t kPoolN = sizeof(kPool) / sizeof(kPool[0]);
    uint32_t h = 0;
    if (!seed.empty())
    {
        h = 2166136261u;
        for (unsigned char c : seed)
        {
            h ^= c;
            h *= 16777619u;
        }
    }
    uint32_t idx = (h + static_cast<uint32_t>(pid < 0 ? 0 : pid)) % static_cast<uint32_t>(kPoolN);
    return kPool[idx];
}

} // namespace s2m

namespace s2m_session
{
std::string local_name();
std::string local_name_source();
std::string custom_name();
void reload_custom_name();
std::string peer_name(int view);
std::string mod_status();
} // namespace s2m_session
