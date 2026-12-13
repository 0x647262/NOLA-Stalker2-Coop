#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "s2r_eos_abi.h"

#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

using namespace s2r::eos::abi;

#define EOS_EXP extern "C" __declspec(dllexport)

namespace
{
struct PuidObj
{
    std::string hex;
};
struct LobbyData
{
    std::string id;
    std::string bucket;
    PuidObj *owner = nullptr;
    uint32_t max_members = 2;
    int32_t perm = 0;
    bool disable_migration = false;
    std::vector<PuidObj *> members;
    std::map<std::string, std::string> attrs;
};
struct SearchObj
{
    PuidObj *target = nullptr;
    std::string bucket;
    bool has_param = false;
    bool has_target = false;
    std::vector<LobbyData *> results;
};
// A Find completion that has been queued on a platform but not delivered yet.
struct PendingFind
{
    SearchObj *search = nullptr;
    void(NOLA_EOS_CALL *cb)(const EOS_LobbySearch_FindCallbackInfo *) = nullptr;
    void *ctx = nullptr;
};
struct ModObj
{
    std::string lobby_id;
    std::map<std::string, std::string> pending_attrs;
    uint32_t pending_max = 0;
};
struct DetailsObj
{
    std::string lobby_id;
};
struct Packet
{
    std::string from_hex;
    std::string to_hex;
    uint8_t ch = 0;
    std::string sock;
    std::vector<uint8_t> data;
    bool delayed = false;
};
struct PlatformObj
{
    int index = 0;
    PuidObj *local_uid = nullptr;
    bool authed = false;
    bool conn_est = false;
    std::string joined_lobby;
    std::set<std::string> accepted_peers;
    std::set<std::string> established_peers;
    void(NOLA_EOS_CALL *cb_auth)(const EOS_Connect_AuthExpirationCallbackInfo *) = nullptr;
    void *cb_auth_ctx = nullptr;
    void(NOLA_EOS_CALL *cb_lob_upd)(const EOS_Lobby_LobbyUpdateReceivedCallbackInfo *) = nullptr;
    void *cb_lob_upd_ctx = nullptr;
    void(NOLA_EOS_CALL *cb_mem_stat)(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo *) = nullptr;
    void *cb_mem_stat_ctx = nullptr;
    void(NOLA_EOS_CALL *cb_p2p_req)(const EOS_P2P_OnIncomingConnectionRequestInfo *) = nullptr;
    void *cb_p2p_req_ctx = nullptr;
    void(NOLA_EOS_CALL *cb_p2p_est)(const EOS_P2P_OnPeerConnectionEstablishedInfo *) = nullptr;
    void *cb_p2p_est_ctx = nullptr;
    void(NOLA_EOS_CALL *cb_q_full)(const EOS_P2P_OnIncomingPacketQueueFullInfo *) = nullptr;
    void *cb_q_full_ctx = nullptr;
    std::deque<std::function<void()>> ticks;
};

std::mutex g_mu;
bool g_initialized = false;
bool g_nextInitAlready = false;
bool g_devIdExists = false;
bool g_nextLoginInvalidUser = false;
bool g_releaseFlushesPending = false;
bool g_failCreateSearch = false;
bool g_releaseFiresFind = false;
int g_liveSearches = 0;
uint64_t g_findSeq = 0;
std::map<uint64_t, PendingFind> g_finds;
uint64_t g_lobbySeq = 1;
uint64_t g_nidSeq = 100;
std::map<std::string, PuidObj *> g_puids;
std::map<std::string, LobbyData> g_lobbies;
std::vector<PlatformObj *> g_platforms;
std::vector<Packet> g_packets;

PuidObj *intern_puid(const std::string &hex)
{
    auto it = g_puids.find(hex);
    if (it != g_puids.end())
        return it->second;
    auto *p = new PuidObj{hex};
    g_puids[hex] = p;
    return p;
}

PlatformObj *from_connect(EOS_HConnect h)
{
    return reinterpret_cast<PlatformObj *>(reinterpret_cast<uintptr_t>(h) - 0x10);
}
PlatformObj *from_lobby(EOS_HLobby h)
{
    return reinterpret_cast<PlatformObj *>(reinterpret_cast<uintptr_t>(h) - 0x20);
}
PlatformObj *from_p2p(EOS_HP2P h)
{
    return reinterpret_cast<PlatformObj *>(reinterpret_cast<uintptr_t>(h) - 0x30);
}
EOS_HConnect to_connect(PlatformObj *p)
{
    return reinterpret_cast<EOS_HConnect>(reinterpret_cast<uintptr_t>(p) + 0x10);
}
EOS_HLobby to_lobby(PlatformObj *p)
{
    return reinterpret_cast<EOS_HLobby>(reinterpret_cast<uintptr_t>(p) + 0x20);
}
EOS_HP2P to_p2p(PlatformObj *p)
{
    return reinterpret_cast<EOS_HP2P>(reinterpret_cast<uintptr_t>(p) + 0x30);
}
} // namespace

EOS_EXP void FakeEos_Reset(int initAlready, int devIdExists, int loginInvalidUser)
{
    std::lock_guard<std::mutex> g(g_mu);
    g_initialized = false;
    g_nextInitAlready = initAlready != 0;
    g_devIdExists = devIdExists != 0;
    g_nextLoginInvalidUser = loginInvalidUser != 0;
    g_releaseFlushesPending = false;
    g_failCreateSearch = false;
    g_releaseFiresFind = false;
    g_finds.clear();
    g_lobbies.clear();
    g_packets.clear();
    g_platforms.clear();
}

// When set, EOS_Platform_Release delivers the callbacks still queued on the platform before it is freed, the way an
// SDK that completes outstanding requests on shutdown would.
EOS_EXP void FakeEos_SetReleaseFlushesPending(int on)
{
    std::lock_guard<std::mutex> g(g_mu);
    g_releaseFlushesPending = on != 0;
}

// When set, releasing a search whose Find completion is still queued delivers that completion synchronously from
// inside EOS_LobbySearch_Release, and it is then not delivered again by the platform tick.
EOS_EXP void FakeEos_SetReleaseFiresFind(int on)
{
    std::lock_guard<std::mutex> g(g_mu);
    g_releaseFiresFind = on != 0;
}

// Number of search handles created and not yet released.
EOS_EXP int FakeEos_LiveSearches()
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_liveSearches;
}

// When set, EOS_Lobby_CreateLobbySearch fails, which makes Link::join_code / join_puid fail synchronously.
EOS_EXP void FakeEos_SetFailCreateSearch(int on)
{
    std::lock_guard<std::mutex> g(g_mu);
    g_failCreateSearch = on != 0;
}

EOS_EXP void FakeEos_TriggerAuthExpire(EOS_HPlatform hp)
{
    std::lock_guard<std::mutex> g(g_mu);
    auto *p = reinterpret_cast<PlatformObj *>(hp);
    if (p && p->cb_auth)
    {
        p->ticks.push_back([p] {
            EOS_Connect_AuthExpirationCallbackInfo ci{p->cb_auth_ctx,
                                                      reinterpret_cast<EOS_ProductUserId>(p->local_uid)};
            p->cb_auth(&ci);
        });
    }
}

EOS_EXP const char *NOLA_EOS_CALL EOS_GetVersion()
{
    return "1.17.0-39599718-fake";
}

EOS_EXP const char *NOLA_EOS_CALL EOS_EResult_ToString(EOS_EResult r)
{
    switch (r)
    {
    case EOS_EResult::EOS_Success:
        return "EOS_Success";
    case EOS_EResult::EOS_InvalidCredentials:
        return "EOS_InvalidCredentials";
    case EOS_EResult::EOS_InvalidUser:
        return "EOS_InvalidUser";
    case EOS_EResult::EOS_InvalidParameters:
        return "EOS_InvalidParameters";
    case EOS_EResult::EOS_IncompatibleVersion:
        return "EOS_IncompatibleVersion";
    case EOS_EResult::EOS_AlreadyConfigured:
        return "EOS_AlreadyConfigured";
    case EOS_EResult::EOS_NotFound:
        return "EOS_NotFound";
    case EOS_EResult::EOS_DuplicateNotAllowed:
        return "EOS_DuplicateNotAllowed";
    default:
        return "EOS_Other";
    }
}

EOS_EXP EOS_Bool NOLA_EOS_CALL EOS_ProductUserId_IsValid(EOS_ProductUserId id)
{
    return id != nullptr ? EOS_TRUE : EOS_FALSE;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_ProductUserId_ToString(EOS_ProductUserId id, char *out, int32_t *len)
{
    if (!id || !out || !len || *len < 33)
        return EOS_EResult::EOS_InvalidParameters;
    auto *p = reinterpret_cast<PuidObj *>(id);
    std::memcpy(out, p->hex.c_str(), p->hex.size() + 1);
    *len = static_cast<int32_t>(p->hex.size() + 1);
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_ProductUserId NOLA_EOS_CALL EOS_ProductUserId_FromString(const char *s)
{
    if (!s || std::strlen(s) != 32)
        return nullptr;
    std::lock_guard<std::mutex> g(g_mu);
    return reinterpret_cast<EOS_ProductUserId>(intern_puid(s));
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_Initialize(const EOS_InitializeOptions *opt)
{
    if (!opt || opt->ApiVersion != EOS_INITIALIZE_API_LATEST)
        return EOS_EResult::EOS_IncompatibleVersion;
    std::lock_guard<std::mutex> g(g_mu);
    if (g_initialized || g_nextInitAlready)
    {
        g_initialized = true;
        return EOS_EResult::EOS_AlreadyConfigured;
    }
    g_initialized = true;
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_HPlatform NOLA_EOS_CALL EOS_Platform_Create(const EOS_Platform_Options *opt)
{
    if (!opt || opt->ApiVersion < 12)
        return nullptr;
    if ((opt->Flags & EOS_PF_DISABLE_OVERLAY) == 0)
        return nullptr;
    std::lock_guard<std::mutex> g(g_mu);
    auto *p = new PlatformObj();
    p->index = static_cast<int>(g_platforms.size()) + 1;
    char hex[40];
    std::snprintf(hex, sizeof hex, "0002000000000000000000000000%04x", p->index);
    p->local_uid = intern_puid(hex);
    g_platforms.push_back(p);
    return reinterpret_cast<EOS_HPlatform>(p);
}

EOS_EXP void NOLA_EOS_CALL EOS_Platform_Release(EOS_HPlatform hp)
{
    auto *p = reinterpret_cast<PlatformObj *>(hp);
    std::deque<std::function<void()>> flush;
    {
        std::lock_guard<std::mutex> g(g_mu);
        g_platforms.erase(std::remove(g_platforms.begin(), g_platforms.end(), p), g_platforms.end());
        if (g_releaseFlushesPending)
            flush.swap(p->ticks);
    }
    for (auto &fn : flush)
        fn();
    delete p;
}

EOS_EXP void NOLA_EOS_CALL EOS_Platform_Tick(EOS_HPlatform hp)
{
    auto *p = reinterpret_cast<PlatformObj *>(hp);
    if (!p)
        return;
    std::deque<std::function<void()>> todo;
    {
        std::lock_guard<std::mutex> g(g_mu);
        todo.swap(p->ticks);
    }
    for (auto &fn : todo)
        fn();
}

EOS_EXP EOS_HConnect NOLA_EOS_CALL EOS_Platform_GetConnectInterface(EOS_HPlatform hp)
{
    return to_connect(reinterpret_cast<PlatformObj *>(hp));
}
EOS_EXP EOS_HLobby NOLA_EOS_CALL EOS_Platform_GetLobbyInterface(EOS_HPlatform hp)
{
    return to_lobby(reinterpret_cast<PlatformObj *>(hp));
}
EOS_EXP EOS_HP2P NOLA_EOS_CALL EOS_Platform_GetP2PInterface(EOS_HPlatform hp)
{
    return to_p2p(reinterpret_cast<PlatformObj *>(hp));
}

EOS_EXP void NOLA_EOS_CALL
EOS_Connect_CreateDeviceId(EOS_HConnect hc, const EOS_Connect_CreateDeviceIdOptions *opt, void *ctx,
                           void(NOLA_EOS_CALL *cb)(const EOS_Connect_CreateDeviceIdCallbackInfo *))
{
    auto *p = from_connect(hc);
    EOS_EResult rc = (!opt || !opt->DeviceModel || !*opt->DeviceModel)
                         ? EOS_EResult::EOS_InvalidParameters
                         : (g_devIdExists ? EOS_EResult::EOS_DuplicateNotAllowed : EOS_EResult::EOS_Success);
    std::lock_guard<std::mutex> g(g_mu);
    p->ticks.push_back([cb, rc, ctx] {
        EOS_Connect_CreateDeviceIdCallbackInfo ci{rc, ctx};
        cb(&ci);
    });
}

EOS_EXP void NOLA_EOS_CALL EOS_Connect_Login(EOS_HConnect hc, const EOS_Connect_LoginOptions *opt, void *ctx,
                                             void(NOLA_EOS_CALL *cb)(const EOS_Connect_LoginCallbackInfo *))
{
    auto *p = from_connect(hc);
    std::lock_guard<std::mutex> g(g_mu);
    bool bad = !opt || !opt->Credentials || !opt->UserLoginInfo || !opt->UserLoginInfo->DisplayName ||
               !*opt->UserLoginInfo->DisplayName ||
               (opt->Credentials->Type == EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN &&
                opt->Credentials->Token != nullptr);
    p->ticks.push_back([p, bad, ctx, cb] {
        if (bad)
        {
            EOS_Connect_LoginCallbackInfo ci{EOS_EResult::EOS_InvalidParameters, ctx, nullptr, nullptr};
            cb(&ci);
            return;
        }
        if (g_nextLoginInvalidUser)
        {
            g_nextLoginInvalidUser = false;
            EOS_Connect_LoginCallbackInfo ci{EOS_EResult::EOS_InvalidUser, ctx, nullptr,
                                             reinterpret_cast<EOS_ContinuanceToken>(0x1234)};
            cb(&ci);
            return;
        }
        p->authed = true;
        EOS_Connect_LoginCallbackInfo ci{EOS_EResult::EOS_Success, ctx,
                                         reinterpret_cast<EOS_ProductUserId>(p->local_uid), nullptr};
        cb(&ci);
    });
}

EOS_EXP void NOLA_EOS_CALL EOS_Connect_CreateUser(EOS_HConnect hc, const EOS_Connect_CreateUserOptions *opt, void *ctx,
                                                  void(NOLA_EOS_CALL *cb)(const EOS_Connect_CreateUserCallbackInfo *))
{
    auto *p = from_connect(hc);
    std::lock_guard<std::mutex> g(g_mu);
    bool ok = opt && opt->ContinuanceToken != nullptr;
    p->ticks.push_back([p, ok, ctx, cb] {
        p->authed = ok;
        EOS_Connect_CreateUserCallbackInfo ci{ok ? EOS_EResult::EOS_Success : EOS_EResult::EOS_InvalidParameters, ctx,
                                              ok ? reinterpret_cast<EOS_ProductUserId>(p->local_uid) : nullptr};
        cb(&ci);
    });
}

EOS_EXP EOS_NotificationId NOLA_EOS_CALL
EOS_Connect_AddNotifyAuthExpiration(EOS_HConnect hc, const EOS_Connect_AddNotifyAuthExpirationOptions *, void *ctx,
                                    void(NOLA_EOS_CALL *cb)(const EOS_Connect_AuthExpirationCallbackInfo *))
{
    auto *p = from_connect(hc);
    p->cb_auth = cb;
    p->cb_auth_ctx = ctx;
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_Connect_RemoveNotifyAuthExpiration(EOS_HConnect hc, EOS_NotificationId)
{
    auto *p = from_connect(hc);
    p->cb_auth = nullptr;
}

EOS_EXP void NOLA_EOS_CALL EOS_Lobby_CreateLobby(EOS_HLobby hl, const EOS_Lobby_CreateLobbyOptions *opt, void *ctx,
                                                 void(NOLA_EOS_CALL *cb)(const EOS_Lobby_CreateLobbyCallbackInfo *))
{
    auto *p = from_lobby(hl);
    std::lock_guard<std::mutex> g(g_mu);
    if (!opt || !opt->BucketId || !*opt->BucketId ||
        opt->PermissionLevel != EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED)
    {
        p->ticks.push_back([cb, ctx] {
            EOS_Lobby_CreateLobbyCallbackInfo ci{EOS_EResult::EOS_InvalidParameters, ctx, nullptr};
            cb(&ci);
        });
        return;
    }
    std::string lid = "LOBBY_" + std::to_string(g_lobbySeq++);
    LobbyData ld;
    ld.id = lid;
    ld.bucket = opt->BucketId;
    ld.owner = reinterpret_cast<PuidObj *>(opt->LocalUserId);
    ld.max_members = opt->MaxLobbyMembers;
    ld.perm = static_cast<int32_t>(opt->PermissionLevel);
    ld.disable_migration = opt->bDisableHostMigration == EOS_TRUE;
    ld.members.push_back(ld.owner);
    g_lobbies[lid] = ld;
    p->joined_lobby = lid;
    p->ticks.push_back([lid, cb, ctx] {
        EOS_Lobby_CreateLobbyCallbackInfo ci{EOS_EResult::EOS_Success, ctx, lid.c_str()};
        cb(&ci);
    });
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_Lobby_UpdateLobbyModification(EOS_HLobby,
                                                                    const EOS_Lobby_UpdateLobbyModificationOptions *opt,
                                                                    EOS_HLobbyModification *out)
{
    if (!opt || !opt->LobbyId || !out)
        return EOS_EResult::EOS_InvalidParameters;
    *out = reinterpret_cast<EOS_HLobbyModification>(new ModObj{opt->LobbyId, {}, 0});
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL
EOS_LobbyModification_AddAttribute(EOS_HLobbyModification hm, const EOS_LobbyModification_AddAttributeOptions *opt)
{
    auto *m = reinterpret_cast<ModObj *>(hm);
    if (!m || !opt || !opt->Attribute || !opt->Attribute->Key)
        return EOS_EResult::EOS_InvalidParameters;
    if (opt->Attribute->ValueType == EOS_EAttributeType::EOS_AT_STRING && opt->Attribute->Value.AsUtf8)
        m->pending_attrs[opt->Attribute->Key] = opt->Attribute->Value.AsUtf8;
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL
EOS_LobbyModification_SetMaxMembers(EOS_HLobbyModification hm, const EOS_LobbyModification_SetMaxMembersOptions *opt)
{
    auto *m = reinterpret_cast<ModObj *>(hm);
    if (!m || !opt)
        return EOS_EResult::EOS_InvalidParameters;
    m->pending_max = opt->MaxMembers;
    return EOS_EResult::EOS_Success;
}

EOS_EXP void NOLA_EOS_CALL EOS_LobbyModification_Release(EOS_HLobbyModification hm)
{
    delete reinterpret_cast<ModObj *>(hm);
}

EOS_EXP void NOLA_EOS_CALL EOS_Lobby_UpdateLobby(EOS_HLobby hl, const EOS_Lobby_UpdateLobbyOptions *opt, void *ctx,
                                                 void(NOLA_EOS_CALL *cb)(const EOS_Lobby_UpdateLobbyCallbackInfo *))
{
    auto *p = from_lobby(hl);
    auto *m = reinterpret_cast<ModObj *>(opt ? opt->LobbyModificationHandle : nullptr);
    std::lock_guard<std::mutex> g(g_mu);
    std::string lid = m ? m->lobby_id : "";
    auto it = g_lobbies.find(lid);
    if (it != g_lobbies.end() && m)
    {
        for (auto &[k, v] : m->pending_attrs)
            it->second.attrs[k] = v;
        if (m->pending_max >= 2)
            it->second.max_members = m->pending_max;
    }
    p->ticks.push_back([lid, cb, ctx] {
        EOS_Lobby_UpdateLobbyCallbackInfo ci{EOS_EResult::EOS_Success, ctx, lid.c_str()};
        cb(&ci);
    });
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_Lobby_CreateLobbySearch(EOS_HLobby, const EOS_Lobby_CreateLobbySearchOptions *,
                                                              EOS_HLobbySearch *out)
{
    {
        std::lock_guard<std::mutex> g(g_mu);
        if (g_failCreateSearch)
            return EOS_EResult::EOS_InvalidParameters;
    }
    {
        std::lock_guard<std::mutex> g(g_mu);
        ++g_liveSearches;
    }
    *out = reinterpret_cast<EOS_HLobbySearch>(new SearchObj());
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_LobbySearch_SetParameter(EOS_HLobbySearch hs,
                                                               const EOS_LobbySearch_SetParameterOptions *opt)
{
    auto *s = reinterpret_cast<SearchObj *>(hs);
    if (!s || !opt || !opt->Parameter)
        return EOS_EResult::EOS_InvalidParameters;
    if (s->has_target)
        return EOS_EResult::EOS_InvalidParameters; // Mutual exclusion check!
    s->has_param = true;
    if (std::string(opt->Parameter->Key) == "bucket" && opt->Parameter->Value.AsUtf8)
        s->bucket = opt->Parameter->Value.AsUtf8;
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_LobbySearch_SetTargetUserId(EOS_HLobbySearch hs,
                                                                  const EOS_LobbySearch_SetTargetUserIdOptions *opt)
{
    auto *s = reinterpret_cast<SearchObj *>(hs);
    if (!s || !opt || !opt->TargetUserId)
        return EOS_EResult::EOS_InvalidParameters;
    if (s->has_param)
        return EOS_EResult::EOS_InvalidParameters; // Mutual exclusion check!
    s->has_target = true;
    s->target = reinterpret_cast<PuidObj *>(opt->TargetUserId);
    return EOS_EResult::EOS_Success;
}

EOS_EXP void NOLA_EOS_CALL EOS_LobbySearch_Find(EOS_HLobbySearch hs, const EOS_LobbySearch_FindOptions *opt, void *ctx,
                                                void(NOLA_EOS_CALL *cb)(const EOS_LobbySearch_FindCallbackInfo *))
{
    auto *s = reinterpret_cast<SearchObj *>(hs);
    std::lock_guard<std::mutex> g(g_mu);
    s->results.clear();
    for (auto &[id, ld] : g_lobbies)
    {
        if (s->has_target)
        {
            if (std::find(ld.members.begin(), ld.members.end(), s->target) != ld.members.end())
                s->results.push_back(&ld);
        }
        else if (s->has_param)
        {
            if (ld.bucket == s->bucket)
                s->results.push_back(&ld);
        }
    }
    PlatformObj *targetP = nullptr;
    auto *luid = opt ? reinterpret_cast<PuidObj *>(opt->LocalUserId) : nullptr;
    for (auto *pl : g_platforms)
    {
        if (pl->local_uid == luid)
        {
            targetP = pl;
            break;
        }
    }
    if (targetP)
    {
        const uint64_t id = ++g_findSeq;
        g_finds[id] = PendingFind{s, cb, ctx};
        targetP->ticks.push_back([id] {
            PendingFind pf;
            {
                std::lock_guard<std::mutex> g(g_mu);
                auto it = g_finds.find(id);
                if (it == g_finds.end())
                    return; // already delivered from EOS_LobbySearch_Release
                pf = it->second;
                g_finds.erase(it);
            }
            EOS_LobbySearch_FindCallbackInfo ci{EOS_EResult::EOS_Success, pf.ctx};
            pf.cb(&ci);
        });
    }
    else
    {
        EOS_LobbySearch_FindCallbackInfo ci{EOS_EResult::EOS_Success, ctx};
        cb(&ci);
    }
}

EOS_EXP uint32_t NOLA_EOS_CALL EOS_LobbySearch_GetSearchResultCount(EOS_HLobbySearch hs,
                                                                    const EOS_LobbySearch_GetSearchResultCountOptions *)
{
    auto *s = reinterpret_cast<SearchObj *>(hs);
    std::lock_guard<std::mutex> g(g_mu);
    return s ? static_cast<uint32_t>(s->results.size()) : 0;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_LobbySearch_CopySearchResultByIndex(
    EOS_HLobbySearch hs, const EOS_LobbySearch_CopySearchResultByIndexOptions *opt, EOS_HLobbyDetails *out)
{
    auto *s = reinterpret_cast<SearchObj *>(hs);
    std::lock_guard<std::mutex> g(g_mu);
    if (!s || !opt || !out || opt->LobbyIndex >= s->results.size())
        return EOS_EResult::EOS_InvalidParameters;
    *out = reinterpret_cast<EOS_HLobbyDetails>(new DetailsObj{s->results[opt->LobbyIndex]->id});
    return EOS_EResult::EOS_Success;
}

EOS_EXP void NOLA_EOS_CALL EOS_LobbySearch_Release(EOS_HLobbySearch hs)
{
    auto *s = reinterpret_cast<SearchObj *>(hs);
    PendingFind pf;
    {
        std::lock_guard<std::mutex> g(g_mu);
        --g_liveSearches;
        if (g_releaseFiresFind)
        {
            for (auto it = g_finds.begin(); it != g_finds.end(); ++it)
            {
                if (it->second.search == s)
                {
                    pf = it->second;
                    g_finds.erase(it);
                    break;
                }
            }
        }
    }
    if (pf.cb)
    {
        EOS_LobbySearch_FindCallbackInfo ci{EOS_EResult::EOS_Success, pf.ctx};
        pf.cb(&ci);
    }
    delete s;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_Lobby_CopyLobbyDetailsHandle(EOS_HLobby,
                                                                   const EOS_Lobby_CopyLobbyDetailsHandleOptions *opt,
                                                                   EOS_HLobbyDetails *out)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!opt || !opt->LobbyId || !out || !g_lobbies.count(opt->LobbyId))
        return EOS_EResult::EOS_NotFound;
    *out = reinterpret_cast<EOS_HLobbyDetails>(new DetailsObj{opt->LobbyId});
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_ProductUserId NOLA_EOS_CALL EOS_LobbyDetails_GetLobbyOwner(EOS_HLobbyDetails hd,
                                                                       const EOS_LobbyDetails_GetLobbyOwnerOptions *)
{
    auto *d = reinterpret_cast<DetailsObj *>(hd);
    std::lock_guard<std::mutex> g(g_mu);
    auto it = d ? g_lobbies.find(d->lobby_id) : g_lobbies.end();
    return it == g_lobbies.end() ? nullptr : reinterpret_cast<EOS_ProductUserId>(it->second.owner);
}

EOS_EXP uint32_t NOLA_EOS_CALL EOS_LobbyDetails_GetMemberCount(EOS_HLobbyDetails hd,
                                                               const EOS_LobbyDetails_GetMemberCountOptions *)
{
    auto *d = reinterpret_cast<DetailsObj *>(hd);
    std::lock_guard<std::mutex> g(g_mu);
    auto it = d ? g_lobbies.find(d->lobby_id) : g_lobbies.end();
    return it == g_lobbies.end() ? 0 : static_cast<uint32_t>(it->second.members.size());
}

EOS_EXP EOS_ProductUserId NOLA_EOS_CALL
EOS_LobbyDetails_GetMemberByIndex(EOS_HLobbyDetails hd, const EOS_LobbyDetails_GetMemberByIndexOptions *opt)
{
    auto *d = reinterpret_cast<DetailsObj *>(hd);
    std::lock_guard<std::mutex> g(g_mu);
    auto it = d ? g_lobbies.find(d->lobby_id) : g_lobbies.end();
    if (it == g_lobbies.end() || !opt || opt->MemberIndex >= it->second.members.size())
        return nullptr;
    return reinterpret_cast<EOS_ProductUserId>(it->second.members[opt->MemberIndex]);
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_LobbyDetails_CopyInfo(EOS_HLobbyDetails hd,
                                                            const EOS_LobbyDetails_CopyInfoOptions *,
                                                            EOS_LobbyDetails_Info **out)
{
    auto *d = reinterpret_cast<DetailsObj *>(hd);
    std::lock_guard<std::mutex> g(g_mu);
    auto it = d ? g_lobbies.find(d->lobby_id) : g_lobbies.end();
    if (it == g_lobbies.end() || !out)
        return EOS_EResult::EOS_NotFound;
    auto *info = new EOS_LobbyDetails_Info{};
    info->ApiVersion = 1;
    info->LobbyId = _strdup(it->second.id.c_str());
    info->LobbyOwnerUserId = reinterpret_cast<EOS_ProductUserId>(it->second.owner);
    info->MaxMembers = it->second.max_members;
    info->AvailableSlots = it->second.members.size() >= it->second.max_members
                               ? 0
                               : it->second.max_members - static_cast<uint32_t>(it->second.members.size());
    info->BucketId = _strdup(it->second.bucket.c_str());
    *out = info;
    return EOS_EResult::EOS_Success;
}

EOS_EXP void NOLA_EOS_CALL EOS_LobbyDetails_Info_Release(EOS_LobbyDetails_Info *info)
{
    if (!info)
        return;
    std::free(const_cast<char *>(info->LobbyId));
    std::free(const_cast<char *>(info->BucketId));
    delete info;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_LobbyDetails_CopyAttributeByKey(
    EOS_HLobbyDetails hd, const EOS_LobbyDetails_CopyAttributeByKeyOptions *opt, EOS_Lobby_Attribute **out)
{
    auto *d = reinterpret_cast<DetailsObj *>(hd);
    std::lock_guard<std::mutex> g(g_mu);
    auto it = d ? g_lobbies.find(d->lobby_id) : g_lobbies.end();
    if (it == g_lobbies.end() || !opt || !opt->AttrKey || !out)
        return EOS_EResult::EOS_NotFound;
    auto ait = it->second.attrs.find(opt->AttrKey);
    if (ait == it->second.attrs.end())
        return EOS_EResult::EOS_NotFound;
    auto *ad = new EOS_Lobby_AttributeData{};
    ad->ApiVersion = 1;
    ad->Key = _strdup(ait->first.c_str());
    ad->ValueType = EOS_EAttributeType::EOS_AT_STRING;
    ad->Value.AsUtf8 = _strdup(ait->second.c_str());
    auto *attr = new EOS_Lobby_Attribute{1, ad, EOS_ELobbyAttributeVisibility::EOS_LAV_PUBLIC};
    *out = attr;
    return EOS_EResult::EOS_Success;
}

EOS_EXP void NOLA_EOS_CALL EOS_Lobby_Attribute_Release(EOS_Lobby_Attribute *a)
{
    if (!a)
        return;
    if (a->Data)
    {
        std::free(const_cast<char *>(a->Data->Key));
        std::free(const_cast<char *>(a->Data->Value.AsUtf8));
        delete a->Data;
    }
    delete a;
}

EOS_EXP void NOLA_EOS_CALL EOS_LobbyDetails_Release(EOS_HLobbyDetails hd)
{
    delete reinterpret_cast<DetailsObj *>(hd);
}

EOS_EXP void NOLA_EOS_CALL EOS_Lobby_JoinLobby(EOS_HLobby hl, const EOS_Lobby_JoinLobbyOptions *opt, void *ctx,
                                               void(NOLA_EOS_CALL *cb)(const EOS_Lobby_JoinLobbyCallbackInfo *))
{
    auto *p = from_lobby(hl);
    auto *d = reinterpret_cast<DetailsObj *>(opt ? opt->LobbyDetailsHandle : nullptr);
    auto *uid = reinterpret_cast<PuidObj *>(opt ? opt->LocalUserId : nullptr);
    std::lock_guard<std::mutex> g(g_mu);
    auto it = d ? g_lobbies.find(d->lobby_id) : g_lobbies.end();
    if (it == g_lobbies.end() || !uid)
    {
        p->ticks.push_back([cb, ctx] {
            EOS_Lobby_JoinLobbyCallbackInfo ci{EOS_EResult::EOS_NotFound, ctx, nullptr};
            cb(&ci);
        });
        return;
    }
    if (it->second.members.size() >= it->second.max_members)
    {
        p->ticks.push_back([cb, ctx] {
            EOS_Lobby_JoinLobbyCallbackInfo ci{EOS_EResult::EOS_LimitExceeded, ctx, nullptr};
            cb(&ci);
        });
        return;
    }
    if (std::find(it->second.members.begin(), it->second.members.end(), uid) == it->second.members.end())
        it->second.members.push_back(uid);
    std::string lid = it->second.id;
    p->joined_lobby = lid;
    for (auto *pl : g_platforms)
    {
        if (pl->joined_lobby == lid && pl != p && pl->cb_lob_upd)
        {
            pl->ticks.push_back([pl, lid] {
                EOS_Lobby_LobbyUpdateReceivedCallbackInfo ui{pl->cb_lob_upd_ctx, lid.c_str()};
                pl->cb_lob_upd(&ui);
            });
        }
    }
    p->ticks.push_back([lid, cb, ctx] {
        EOS_Lobby_JoinLobbyCallbackInfo ci{EOS_EResult::EOS_Success, ctx, lid.c_str()};
        cb(&ci);
    });
}

EOS_EXP void NOLA_EOS_CALL EOS_Lobby_LeaveLobby(EOS_HLobby hl, const EOS_Lobby_LeaveLobbyOptions *opt, void *ctx,
                                                void(NOLA_EOS_CALL *cb)(const EOS_Lobby_LeaveLobbyCallbackInfo *))
{
    auto *p = from_lobby(hl);
    std::lock_guard<std::mutex> g(g_mu);
    std::string lid = opt && opt->LobbyId ? opt->LobbyId : "";
    auto *uid = reinterpret_cast<PuidObj *>(opt ? opt->LocalUserId : nullptr);
    auto it = g_lobbies.find(lid);
    if (it != g_lobbies.end() && uid)
    {
        it->second.members.erase(std::remove(it->second.members.begin(), it->second.members.end(), uid),
                                 it->second.members.end());
        for (auto *pl : g_platforms)
        {
            if (pl->joined_lobby == lid && pl != p && pl->cb_mem_stat)
            {
                pl->ticks.push_back([pl, lid, uid] {
                    EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo si{pl->cb_mem_stat_ctx, lid.c_str(),
                                                                       reinterpret_cast<EOS_ProductUserId>(uid),
                                                                       EOS_ELobbyMemberStatus::EOS_LMS_LEFT};
                    pl->cb_mem_stat(&si);
                });
            }
        }
    }
    p->joined_lobby.clear();
    if (cb)
    {
        p->ticks.push_back([lid, cb, ctx] {
            EOS_Lobby_LeaveLobbyCallbackInfo ci{EOS_EResult::EOS_Success, ctx, lid.c_str()};
            cb(&ci);
        });
    }
}

EOS_EXP void NOLA_EOS_CALL EOS_Lobby_DestroyLobby(EOS_HLobby hl, const EOS_Lobby_DestroyLobbyOptions *opt, void *ctx,
                                                  void(NOLA_EOS_CALL *cb)(const EOS_Lobby_DestroyLobbyCallbackInfo *))
{
    auto *p = from_lobby(hl);
    std::lock_guard<std::mutex> g(g_mu);
    std::string lid = opt && opt->LobbyId ? opt->LobbyId : "";
    auto *uid = reinterpret_cast<PuidObj *>(opt ? opt->LocalUserId : nullptr);
    for (auto *pl : g_platforms)
    {
        if (pl->joined_lobby == lid && pl != p && pl->cb_mem_stat)
        {
            pl->ticks.push_back([pl, lid, uid] {
                EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo si{pl->cb_mem_stat_ctx, lid.c_str(),
                                                                   reinterpret_cast<EOS_ProductUserId>(uid),
                                                                   EOS_ELobbyMemberStatus::EOS_LMS_CLOSED};
                pl->cb_mem_stat(&si);
            });
        }
    }
    g_lobbies.erase(lid);
    p->joined_lobby.clear();
    if (cb)
    {
        p->ticks.push_back([lid, cb, ctx] {
            EOS_Lobby_DestroyLobbyCallbackInfo ci{EOS_EResult::EOS_Success, ctx, lid.c_str()};
            cb(&ci);
        });
    }
}

EOS_EXP EOS_NotificationId NOLA_EOS_CALL
EOS_Lobby_AddNotifyLobbyUpdateReceived(EOS_HLobby hl, const EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions *, void *ctx,
                                       void(NOLA_EOS_CALL *cb)(const EOS_Lobby_LobbyUpdateReceivedCallbackInfo *))
{
    auto *p = from_lobby(hl);
    p->cb_lob_upd = cb;
    p->cb_lob_upd_ctx = ctx;
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_Lobby_RemoveNotifyLobbyUpdateReceived(EOS_HLobby hl, EOS_NotificationId)
{
    from_lobby(hl)->cb_lob_upd = nullptr;
}
EOS_EXP EOS_NotificationId NOLA_EOS_CALL EOS_Lobby_AddNotifyLobbyMemberUpdateReceived(
    EOS_HLobby, const EOS_Lobby_AddNotifyLobbyMemberUpdateReceivedOptions *, void *,
    void(NOLA_EOS_CALL *)(const EOS_Lobby_LobbyMemberUpdateReceivedCallbackInfo *))
{
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_Lobby_RemoveNotifyLobbyMemberUpdateReceived(EOS_HLobby, EOS_NotificationId)
{
}
EOS_EXP EOS_NotificationId NOLA_EOS_CALL EOS_Lobby_AddNotifyLobbyMemberStatusReceived(
    EOS_HLobby hl, const EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions *, void *ctx,
    void(NOLA_EOS_CALL *cb)(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo *))
{
    auto *p = from_lobby(hl);
    p->cb_mem_stat = cb;
    p->cb_mem_stat_ctx = ctx;
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_Lobby_RemoveNotifyLobbyMemberStatusReceived(EOS_HLobby hl, EOS_NotificationId)
{
    from_lobby(hl)->cb_mem_stat = nullptr;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_P2P_SetPacketQueueSize(EOS_HP2P, const EOS_P2P_SetPacketQueueSizeOptions *opt)
{
    return (opt && opt->IncomingPacketQueueMaxSizeBytes >= 4ULL * 1024ULL * 1024ULL)
               ? EOS_EResult::EOS_Success
               : EOS_EResult::EOS_InvalidParameters;
}
EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_P2P_SetRelayControl(EOS_HP2P, const EOS_P2P_SetRelayControlOptions *opt)
{
    return opt ? EOS_EResult::EOS_Success : EOS_EResult::EOS_InvalidParameters;
}
EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_P2P_AcceptConnection(EOS_HP2P hp, const EOS_P2P_AcceptConnectionOptions *opt)
{
    auto *p = from_p2p(hp);
    auto *rem = opt ? reinterpret_cast<PuidObj *>(opt->RemoteUserId) : nullptr;
    if (!rem || !opt->SocketId || opt->SocketId->ApiVersion != 1)
        return EOS_EResult::EOS_InvalidParameters;
    std::lock_guard<std::mutex> g(g_mu);
    p->accepted_peers.insert(rem->hex);
    if (!p->established_peers.count(rem->hex) && p->cb_p2p_est)
    {
        p->established_peers.insert(rem->hex);
        p->ticks.push_back([p, rem] {
            EOS_P2P_SocketId sid{1, "NOLA2"};
            EOS_P2P_OnPeerConnectionEstablishedInfo ci{p->cb_p2p_est_ctx,
                                                       reinterpret_cast<EOS_ProductUserId>(p->local_uid),
                                                       reinterpret_cast<EOS_ProductUserId>(rem),
                                                       &sid,
                                                       0,
                                                       1};
            p->cb_p2p_est(&ci);
        });
    }
    return EOS_EResult::EOS_Success;
}
EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_P2P_CloseConnection(EOS_HP2P hp, const EOS_P2P_CloseConnectionOptions *opt)
{
    auto *p = from_p2p(hp);
    auto *rem = opt ? reinterpret_cast<PuidObj *>(opt->RemoteUserId) : nullptr;
    if (rem)
    {
        std::lock_guard<std::mutex> g(g_mu);
        p->accepted_peers.erase(rem->hex);
        p->established_peers.erase(rem->hex);
    }
    return EOS_EResult::EOS_Success;
}
EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_P2P_CloseConnections(EOS_HP2P hp, const EOS_P2P_CloseConnectionsOptions *)
{
    auto *p = from_p2p(hp);
    std::lock_guard<std::mutex> g(g_mu);
    p->accepted_peers.clear();
    p->established_peers.clear();
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_P2P_SendPacket(EOS_HP2P, const EOS_P2P_SendPacketOptions *opt)
{
    if (!opt || opt->ApiVersion != 3 || !opt->LocalUserId || !opt->RemoteUserId || !opt->SocketId ||
        opt->SocketId->ApiVersion != 1 || std::strcmp(opt->SocketId->SocketName, "NOLA2") != 0)
        return EOS_EResult::EOS_InvalidParameters;
    auto *from = reinterpret_cast<PuidObj *>(opt->LocalUserId);
    auto *to = reinterpret_cast<PuidObj *>(opt->RemoteUserId);
    Packet pk;
    pk.from_hex = from->hex;
    pk.to_hex = to->hex;
    pk.ch = opt->Channel;
    pk.sock = opt->SocketId->SocketName;
    pk.delayed = opt->bAllowDelayedDelivery == EOS_TRUE;
    const auto *b = static_cast<const uint8_t *>(opt->Data);
    pk.data.assign(b, b + opt->DataLengthBytes);
    std::lock_guard<std::mutex> g(g_mu);
    g_packets.push_back(std::move(pk));
    return EOS_EResult::EOS_Success;
}

EOS_EXP EOS_EResult NOLA_EOS_CALL EOS_P2P_ReceivePacket(EOS_HP2P, const EOS_P2P_ReceivePacketOptions *opt,
                                                        EOS_ProductUserId *OutPeerId, EOS_P2P_SocketId *OutSocketId,
                                                        uint8_t *OutChannel, void *OutData, uint32_t *OutBytesWritten)
{
    if (!opt || opt->ApiVersion != 2 || !opt->LocalUserId)
        return EOS_EResult::EOS_InvalidParameters;
    // Showstopper 4 invariant: EOSSDK-Win64-Shipping checks OutSocketId->ApiVersion == 1 on entry!
    if (!OutSocketId || OutSocketId->ApiVersion != 1)
        return EOS_EResult::EOS_IncompatibleVersion;
    auto *loc = reinterpret_cast<PuidObj *>(opt->LocalUserId);
    std::lock_guard<std::mutex> g(g_mu);
    for (auto it = g_packets.begin(); it != g_packets.end(); ++it)
    {
        if (it->to_hex != loc->hex)
            continue;
        uint32_t sz = static_cast<uint32_t>(std::min<size_t>(it->data.size(), opt->MaxDataSizeBytes));
        std::memcpy(OutData, it->data.data(), sz);
        *OutBytesWritten = sz;
        *OutPeerId = reinterpret_cast<EOS_ProductUserId>(intern_puid(it->from_hex));
        *OutChannel = it->ch;
        std::snprintf(OutSocketId->SocketName, sizeof(OutSocketId->SocketName), "%s", it->sock.c_str());
        g_packets.erase(it);
        return EOS_EResult::EOS_Success;
    }
    return EOS_EResult::EOS_NotFound;
}

EOS_EXP EOS_NotificationId NOLA_EOS_CALL
EOS_P2P_AddNotifyPeerConnectionRequest(EOS_HP2P hp, const EOS_P2P_AddNotifyPeerConnectionRequestOptions *, void *ctx,
                                       void(NOLA_EOS_CALL *cb)(const EOS_P2P_OnIncomingConnectionRequestInfo *))
{
    auto *p = from_p2p(hp);
    p->cb_p2p_req = cb;
    p->cb_p2p_req_ctx = ctx;
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_P2P_RemoveNotifyPeerConnectionRequest(EOS_HP2P hl, EOS_NotificationId)
{
    from_p2p(hl)->cb_p2p_req = nullptr;
}
EOS_EXP EOS_NotificationId NOLA_EOS_CALL EOS_P2P_AddNotifyPeerConnectionEstablished(
    EOS_HP2P hp, const EOS_P2P_AddNotifyPeerConnectionEstablishedOptions *, void *ctx,
    void(NOLA_EOS_CALL *cb)(const EOS_P2P_OnPeerConnectionEstablishedInfo *))
{
    auto *p = from_p2p(hp);
    p->cb_p2p_est = cb;
    p->cb_p2p_est_ctx = ctx;
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_P2P_RemoveNotifyPeerConnectionEstablished(EOS_HP2P hl, EOS_NotificationId)
{
    from_p2p(hl)->cb_p2p_est = nullptr;
}
EOS_EXP EOS_NotificationId NOLA_EOS_CALL
EOS_P2P_AddNotifyPeerConnectionInterrupted(EOS_HP2P, const EOS_P2P_AddNotifyPeerConnectionInterruptedOptions *, void *,
                                           void(NOLA_EOS_CALL *)(const EOS_P2P_OnPeerConnectionInterruptedInfo *))
{
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_P2P_RemoveNotifyPeerConnectionInterrupted(EOS_HP2P, EOS_NotificationId)
{
}
EOS_EXP EOS_NotificationId NOLA_EOS_CALL
EOS_P2P_AddNotifyPeerConnectionClosed(EOS_HP2P, const EOS_P2P_AddNotifyPeerConnectionClosedOptions *, void *,
                                      void(NOLA_EOS_CALL *)(const EOS_P2P_OnRemoteConnectionClosedInfo *))
{
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_P2P_RemoveNotifyPeerConnectionClosed(EOS_HP2P, EOS_NotificationId)
{
}
EOS_EXP EOS_NotificationId NOLA_EOS_CALL EOS_P2P_AddNotifyIncomingPacketQueueFull(
    EOS_HP2P hp, const EOS_P2P_AddNotifyIncomingPacketQueueFullOptions *, void *ctx,
    void(NOLA_EOS_CALL *cb)(const EOS_P2P_OnIncomingPacketQueueFullInfo *))
{
    auto *p = from_p2p(hp);
    p->cb_q_full = cb;
    p->cb_q_full_ctx = ctx;
    return ++g_nidSeq;
}
EOS_EXP void NOLA_EOS_CALL EOS_P2P_RemoveNotifyIncomingPacketQueueFull(EOS_HP2P hl, EOS_NotificationId)
{
    from_p2p(hl)->cb_q_full = nullptr;
}
