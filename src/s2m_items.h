#pragma once
#include "nola_loglevel.h"
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "s2m_save.h"
#include "s2x_istate.h"

#if defined(S2X_DEVCMD)
namespace cen
{
struct Row;
void ev(const char *fam, const char *why, const std::string &key);
} // namespace cen
#define NOLA_CEN_EV(f, w, k) ::cen::ev(f, w, k)
#else
#define NOLA_CEN_EV(f, w, k) ((void)0)
#endif

namespace s2m_items
{
using Obj = uint64_t;
using Counts = std::map<std::string, long long>;

// Which inventory a read or write targets.
enum class InvWhere : int
{
    Pawn = 0,
    Container = 1,
    Ground = 2,
};
constexpr int inv_where_id(InvWhere w)
{
    return static_cast<int>(w);
}
constexpr const char *inv_where_name(int w)
{
    switch (static_cast<InvWhere>(w))
    {
    case InvWhere::Pawn:
        return "pawn";
    case InvWhere::Container:
        return "container";
    case InvWhere::Ground:
        return "ground";
    }
    return "unknown";
}
constexpr const char *inv_where_name(InvWhere w)
{
    return inv_where_name(inv_where_id(w));
}

// One detector radius override read from a mod pak's ItemPrototypes `.cfg` (`{bpatch}` blocks).
// Missing fields keep the shipped `s2u_detector.tsv` value.
struct DetCfgOverride
{
    std::string sid;
    bool hasShow = false;
    double showRad = 0.0;
    bool hasWork = false;
    double workRad = 0.0;
};

struct V3
{
    double x = 0, y = 0, z = 0;
};

struct Rot3
{
    double pitch = 0, yaw = 0, roll = 0;
};

// What a spawned ground container is doing to stay out of sight, for the drop diagnostic: -1 means not readable.
struct DropVis
{
    int hidden = -1;    // actor hidden in game
    int collision = -1; // actor collision enabled
    int phys = -1;      // the mesh simulates physics
    double z = 0;       // actor height
    double floorZ = 0;  // the local pawn's foot height, the nearest ground that is known without a trace
    bool hasZ = false;
};

struct DeadMark
{
    uint64_t key = 0;
    double x = 0, y = 0, z = 0;
    int32_t localUid = 0;
};

class Env
{
  public:
    virtual ~Env()
    {
    }
    virtual double now() = 0;
    virtual bool host() = 0;
    // True when the caller is on the game thread; save hooks can fire elsewhere.
    virtual bool onGameThread()
    {
        return true;
    }
    virtual double fnum(const char *key, double def) = 0;
    virtual bool fhas(const char *key) = 0;
    virtual std::string fstr(const char *key, const std::string &def) = 0;
    virtual void log(const std::string &line) = 0;
    virtual void log(nola::LogLevel, const std::string &line)
    {
        log(line);
    }

    virtual bool part(const char *tag, std::string &out) = 0;
    virtual bool peerLoopback() = 0;
    virtual int peerSessions() = 0;
    virtual bool peerSilent() = 0;
    // Peer view `v` explicitly signalled loading (in_world == 0). Unlike peerSilent(), a short
    // network hitch never reports loading.
    virtual bool peerLoading(int /*view*/)
    {
        return false;
    }
    virtual bool remote(double &x, double &y, double &recv) = 0;
    virtual bool lookOn() = 0;
    virtual std::string lookPut(const std::string &text) = 0;
    virtual bool lookGet(const std::string &hash, std::string &text) = 0;
    virtual std::optional<double> gameSecs() = 0;
    virtual uint64_t localEpoch()
    {
        return 0;
    }
    virtual double wallSecs() = 0;
    virtual int random(int lo, int hi) = 0;
    virtual std::optional<double> keyLatch() = 0;
    virtual bool keyDownG() = 0;

    virtual bool readText(const std::string &name, std::string &out) = 0;
    virtual bool appendText(const std::string &name, const std::string &text) = 0;
    virtual bool writeText(const std::string &name, const std::string &text) = 0;
    virtual bool dataText(const std::string &name, std::string &out) = 0;

    virtual bool valid(Obj o) = 0;
    virtual Obj pawn() = 0;
    virtual Obj controller() = 0;
    virtual Obj first(const char *cls) = 0;
    virtual std::vector<Obj> all(const char *cls) = 0;
    virtual uint64_t addr(Obj o) = 0;
    virtual std::string name(Obj o) = 0;
    virtual std::string cls(Obj o) = 0;
    virtual std::string full(Obj o) = 0;
    virtual bool loc(Obj o, V3 &out) = 0;
    virtual bool setLoc(Obj o, const V3 &v) = 0;
    virtual bool rot(Obj o, Rot3 &out)
    {
        (void)o;
        (void)out;
        return false;
    }
    virtual bool setRot(Obj o, const Rot3 &r)
    {
        (void)o;
        (void)r;
        return false;
    }
    virtual bool alive(Obj o, bool &out) = 0;
    virtual bool maxHp(Obj o, double &out) = 0;
    // Cheap reads of a ground container's visibility state (property reads, no trace); false when it is not readable.
    virtual bool dropVis(Obj o, Obj pawn, DropVis &out)
    {
        (void)o;
        (void)pawn;
        (void)out;
        return false;
    }
    virtual bool hidden(Obj o, bool &out) = 0;
    virtual bool setHidden(Obj o, bool on) = 0;
    virtual bool setCollision(Obj o, bool on) = 0;
    virtual bool setActorTick(Obj o, bool on) = 0;
    virtual Obj interacted(Obj pawnOrPc) = 0;
    virtual bool closeLoot(Obj pawnOrPc) = 0;
    virtual bool visible(Obj widget, bool &out) = 0;
    virtual bool natItems(Obj o, int where, bool all, Counts &out) = 0;
    virtual bool natPut(Obj widget, const std::string &sid, long long d, long long &done) = 0;
    virtual bool natRefresh(Obj widget) = 0;
    virtual bool natInst(Obj o, int where, bool state, std::vector<s2x_is::Inst> &out) = 0;
    virtual bool natPutI(Obj o, int where, const s2x_is::IState &st, long long n, uint32_t &uid) = 0;
    virtual bool natRmI(Obj o, int where, uint32_t uid, long long n, long long &done) = 0;
    virtual bool natApplyI(uint32_t uid, const s2x_is::IState &st) = 0;
    virtual bool natSpawnI(const s2x_is::IState &st, double x, double y, double z) = 0;
    virtual bool invReadable(Obj o) = 0;
    virtual bool count(Obj pawn, const std::string &sid, long long &out) = 0;
    virtual bool worn(Obj, std::string &out)
    {
        out.clear();
        return false;
    }
    virtual bool wornExtra(Obj o, std::string &out)
    {
        return worn(o, out);
    }
    virtual std::optional<long long> guid(Obj pawn) = 0;
    virtual bool money(Obj pawn, long long &out) = 0;
    virtual bool guidHex(Obj o, std::string &out) = 0;
    virtual std::optional<std::string> meshName(Obj o, const char *comp) = 0;
    virtual bool meshVisible(Obj o, bool &out) = 0;
    virtual bool setMeshVisible(Obj o, bool on) = 0;
    virtual int setInteraction(Obj o, bool on) = 0;
    // Moves a corpse's interaction components to the state the game gives its own corpses; a corpse already there is
    // left alone. `refocus` marks a re-check made because the player looks at the corpse.
    virtual int setInteractionDeadBody(Obj o, bool on, bool refocus = false)
    {
        (void)refocus;
        return setInteraction(o, on);
    }
    virtual bool destroyActor(Obj o)
    {
        (void)o;
        return false;
    }
    virtual bool setPhysSim(Obj o, bool on)
    {
        return setArtifactPhysics(o, on);
    }
    // Some GSC item containers ignore `K2_DestroyActor()`. The actor would keep its child meshes
    // rendered while collision and interaction are already off, i.e. a ghost that sits on the
    // floor and cannot be picked up. Strip the visuals, stop the physics and the actor's tick
    // (so the Blueprint cannot switch them back on) and park it far below the map so the
    // engine's own culling takes it out of the scene.
    virtual void retireGroundActor(Obj o)
    {
        if (!o)
            return;
        hideChildPrims(o);
        setPhysSim(o, false);
        setActorTick(o, false);
        V3 q{};
        if (loc(o, q))
        {
            q.z -= 50000.0;
            setLoc(o, q);
        }
    }
    // Hide every child primitive a ground actor renders and switch off its collision, physics and tick; returns the
    // number of primitives touched.
    virtual int hideChildPrims(Obj o)
    {
        (void)o;
        return 0;
    }
    virtual bool remoteDetector(int view, std::string &outSid)
    {
        (void)view;
        outSid.clear();
        return false;
    }
    virtual std::vector<Obj> comps(Obj o, const char *clsPath) = 0;
    virtual bool compActive(Obj c, bool &out) = 0;
    virtual bool compQuiet(Obj c, bool stopAudio) = 0;
    virtual bool compWake(Obj c, bool activate) = 0;
    virtual bool setArtifactPhysics(Obj o, bool on)
    {
        (void)o;
        (void)on;
        return false;
    }
    virtual bool artRevealed(Obj o, bool &out)
    {
        (void)o;
        out = true;
        return false;
    }
    virtual bool artDetectorRequired(Obj o, bool &out)
    {
        (void)o;
        out = true;
        return false;
    }
    virtual bool disableMistTeleport()
    {
        return false;
    }
    virtual bool setArtVisible(Obj o, bool on)
    {
        (void)o;
        (void)on;
        return false;
    }
    // Make a spawned artifact mirror behave like an inventory-dropped artifact for
    // weapon/projectile traces (physics + block-all-channels on its primitives).
    virtual bool setArtShootable(Obj o)
    {
        (void)o;
        return false;
    }
    virtual bool detectorInHands(Obj pw, std::string &outSid)
    {
        (void)pw;
        outSid.clear();
        return false;
    }
    // Detector radius overrides from active mod paks, in mount order. The host/OS layer fills this
    // from its pak scan; offline tests inject a fixed list.
    virtual void detectorCfgOverrides(std::vector<DetCfgOverride> &out)
    {
        out.clear();
    }
    virtual void ioUrgent(const char *why)
    {
        (void)why;
    }
    virtual void screen(const char *, const std::string &, double)
    {
    }
    virtual bool cameraRay(V3 &origin, V3 &dir)
    {
        (void)origin;
        (void)dir;
        return false;
    }
    virtual bool pawnInspectingArtifact(Obj pawn)
    {
        (void)pawn;
        return false;
    }
    virtual bool actorAttachedToPawn(Obj art, Obj pawn)
    {
        (void)art;
        (void)pawn;
        return false;
    }

    virtual bool startNode(const std::string &sid, std::string &err) = 0;
    virtual bool createItem(const std::string &sid, long long uid, long long n) = 0;
    virtual bool spawnObj(const std::string &sid, double x, double y, double z, std::string &err) = 0;
    virtual bool spawnItem(const std::string &sid, double x, double y, double z) = 0;
    virtual bool uiDrop(uint32_t uid, long long n) = 0;
    virtual bool killUid(long long uid) = 0;
    virtual bool setUnkillable(long long uid, bool on) = 0;
    virtual bool destroyModel(long long uid) = 0;

    virtual bool isOwnBody(Obj o) = 0;
    virtual Obj targetPawn() = 0;
    virtual Obj puppetPawn() = 0;
    virtual bool bodySpawning() = 0;
    virtual std::string worldKey() = 0;
    virtual bool worldOpen() = 0;
    virtual bool storyNpc(Obj o) = 0;
    virtual std::optional<long long> npcUid(uint64_t addr, const std::string &name) = 0;
    virtual bool natOn() = 0;
    virtual bool natDead(const std::string &hid) = 0;
    virtual bool natCorpse(const std::string &hid, V3 &out) = 0;
    virtual std::string lkHold(const std::string &slot, const std::string &key, double age, double lease,
                               double hmax) = 0;
    virtual int lkOff(uint64_t addr, int on, double lease) = 0;
    virtual std::optional<double> clSwap(const std::string &hid, uint64_t loot, uint64_t src) = 0;
    virtual void clSwapTick() = 0;
    virtual bool removeItem(Obj o, const std::string &sid, long long n, long long &removed) = 0;
    virtual uint64_t natBody(const std::string &hid, int &st) = 0;
    virtual void natClOwn(uint64_t a, bool on) = 0;
    virtual void gcFeed(int mode, const std::vector<uint64_t> &keep) = 0;
    virtual void natGcKeep(std::vector<uint64_t> &keep) = 0;
    virtual std::string gcStat() = 0;
    virtual bool qiCorpse(Obj corpse, const std::string &id) = 0;
    virtual bool qiHostKeep(const std::string &id, Obj pawn) = 0;
    virtual bool isLiveQuest(const std::string &)
    {
        return false;
    }

    virtual std::string peerId() = 0;
    virtual std::string campaign() = 0;
    virtual bool cuOn() = 0;
    virtual s2m_save::QState *cuQ() = 0;
    virtual std::map<std::string, int> *cuApplied() = 0;
    virtual int cuApply(const std::string &ev) = 0;
    virtual bool cuRbReady() = 0;
    virtual void cuRbDone(const std::string &why) = 0;

    virtual bool mc() = 0;
    virtual int views() = 0;
    virtual int viewPid(int v) = 0;
    virtual int myPid() = 0;
    virtual bool partV(const char *tag, std::string &out, int v) = 0;
    virtual bool remoteV(int v, double &x, double &y, double &recv) = 0;
    virtual bool remoteV3(int v, double &x, double &y, double &z, double &recv)
    {
        z = 0.0;
        return remoteV(v, x, y, recv);
    }
    virtual int viewSessions(int v) = 0;
    virtual void setDeadMarkers(const std::vector<DeadMark> &)
    {
    }
    // Refreshes the compass marker of a corpse whose loot just changed. Skipped: the game itself would not
    // refresh it. Fault: the unit flags or the marker function were unavailable.
    enum class MarkResult
    {
        Skipped,
        Called,
        Fault
    };
    virtual MarkResult lootMark(Obj)
    {
        return MarkResult::Skipped;
    }
    virtual std::vector<Obj> invWidgets()
    {
        auto ws = all("InventoryNew");
        if (ws.empty())
        {
            Obj w = first("InventoryNew");
            if (valid(w))
                ws.push_back(w);
        }
        return ws;
    }
    virtual uint64_t invKeyGen()
    {
        return 0;
    }
    virtual uintptr_t widgetCtr(Obj)
    {
        return 0;
    }
    virtual bool restoreSuppress()
    {
        return false;
    }
};

void bind(Env *env);
Env *env();
void reset();
void *swapState(void *st);

void tick100();
void frameTick();
void onInteractKey();
void catchupIn();
void onPeer();
void campaignRotated();
void roleChanged();

std::string outK();
std::string outLoot();
std::string outGround();
std::string outGroundT();
std::string outU();
std::string outStash();
std::string outArt();
std::string outArtAR();
std::string outCl();
std::string outKH();
std::string outGH();
std::string outGC();
std::string outGR();
std::string outIDR();
std::string outIDM();
std::string outIDS();
std::string outIDU();
std::string outUR();
std::string outYR();
std::string outCLH();

const std::vector<std::string> &lootSids();
bool isQuestItem(const std::string &sid);
// A static item the host has to collect itself as part of a quest (see s2m_quest_pickup.h).
bool hostQuestGround(Obj actor);
bool qshareOn();
// Copies of a quest item the shared-pickup ledger granted this peer that it still holds (at most `have`).
long long qshareHeld(const std::string &sid, long long have);
Counts invSnap(Obj pawn, long long *money = nullptr);
bool natPawnCounts(Counts &out);
bool itemRemove(const std::string &kind, const std::string &a, const std::string &b, const std::string &c);
std::string refreshUI();
bool itemSend(const std::string &kind, const std::string &a, const std::string &b, const std::string &c);
std::optional<std::string> contSidId(const std::string &id);
std::optional<std::string> contSidPos(double x, double y, double z);
std::optional<std::string> contKey(const std::string &id);
bool artPlaceTaken(int place, const std::string &who);
std::string stashNote(const std::string &ops);
bool runBusy();
std::optional<std::string> lockMine();
bool invOpen();
bool stashOpen();
bool openStash(uintptr_t *outCtr, uint64_t *outWidget);
bool lootPending();
bool isLootBody(Obj o);
bool lootBodySeen(Obj o);
void lootReshow(Obj o);
std::string status();
std::string statusExtra();
std::string idropNow(const std::string &sid, long long n);
// Order-independent 64-bit digests of the taken ledger and the active drop registry (read-only).
uint64_t digest_taken();
uint64_t digest_drops();
#if defined(S2X_DEVCMD)
void census(std::vector<cen::Row> &out);
#endif

namespace pure
{
struct XItem
{
    std::string sid;
    long long n = 0;
};
std::vector<XItem> xItems(const std::string &s);
struct SignItem
{
    char sign = '+';
    std::string sid;
    long long n = 0;
};
std::vector<SignItem> signItems(const std::string &s);
std::vector<XItem> starItems(const std::string &s);
std::string fmt0(double v);
std::string numStr(double v);
std::string lockId(const std::string &cls, double x, double y, double z);
std::string invDelta(const Counts &a, const Counts &b);
std::string lsEnc(const Counts &t);
Counts lsDec(const std::string &s);
std::string clEnc(const Counts &t);
Counts clDec(const std::string &s);
Counts clAdd(const Counts &a, const Counts &b);
void ssOps(Counts &led, const std::string &ops);
std::string ssText(const Counts &led);
std::vector<std::string> ylChunks(std::string txt);
std::vector<std::string> nodeBits(const std::string &prefix, const std::string &sid, long long n);
bool keyParts(const std::string &k, std::string &p, long long &x, long long &y, long long &z);
bool keyClose(const std::string &a, const std::string &b, bool keyfix, long long tol);
std::optional<std::string> keyGet(const std::set<std::string> &map, const std::string &k, bool keyfix, long long tol);
// Client mirror hop: `hopSeconds()` is how long one correction of `len` cm takes (short hops finish
// faster), `hopAdvance()` moves progress `t` by `dt`, and `hopAt()` eases the horizontal path while
// lifting it mid-flight so a long correction reads as a hop instead of a teleport.
double hopSeconds(double len);
double hopAdvance(double t, double len, double dt);
V3 hopAt(const V3 &from, const V3 &to, double t);
// Artifact movement classification for the `#AR` wake-up cadence: a real jump (native hop or
// teleport) keeps the 10 Hz cadence, while a continuously carried `AArtifactWeirdBolt` drops to
// 5 Hz and logs at most once per 5 s.
struct ArtMove
{
    bool jump = false; // discontinuity large enough to be a hop, not a carry
    bool carry = false;
};
ArtMove artMoveOf(const std::string &sid, double dist);
double artMoveLogGap(const ArtMove &m);
double artMoveUrgentGap(const ArtMove &m);
bool tokOk(const std::string &v);
bool idCoords(const std::string &id, double &x, double &y, double &z);
std::string stripWs(const std::string &s);
std::string stripGuid(const std::string &op);
struct EqRow
{
    std::string kind;
    std::optional<std::string> ammo;
    std::optional<double> max;
};
Counts clHold(const Counts &want, const std::map<std::string, EqRow> &eq, bool clammo1);
std::pair<Counts, Counts> clRest(Counts &gv, const Counts &want, const Counts &t, const Counts &q,
                                 const std::set<std::string> *Q);
long long qgGive(long long n, long long tot, long long have);
std::string qgKey(const char *kind, const std::string &src, const std::string &sid, long long n, long long tot,
                  const std::string &who);
bool qgParse(const std::string &k, std::string &kind, std::string &src, std::string &sid, long long &n, long long &tot,
             std::string &who);
} // namespace pure
} // namespace s2m_items
