#include "fake_or.h"
#include "s2m_wshot.h"
#include "nola_diag.h"
#include "s2m_console_logic.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace s2m_aiwatch
{
void tick();
}
namespace s2m_console
{
bool handle(std::string_view full, std::string *reply);
} // namespace s2m_console

using fo::Obj;
using fo::W;
using namespace s2m_wshot::pure;

namespace
{
std::vector<std::string> toks(const std::string &l)
{
    std::vector<std::string> v;
    std::istringstream s(l);
    std::string t;
    while (s >> t)
        v.push_back(t);
    return v;
}
std::string rest(const std::string &l, int n)
{
    size_t p = 0;
    for (int i = 0; i < n; ++i)
    {
        while (p < l.size() && l[p] == ' ')
            ++p;
        while (p < l.size() && l[p] != ' ')
            ++p;
    }
    while (p < l.size() && l[p] == ' ')
        ++p;
    return l.substr(p);
}
double D(const std::string &s)
{
    return std::strtod(s.c_str(), nullptr);
}
Obj *N(const std::string &n)
{
    auto it = W().byName.find(n);
    return it == W().byName.end() ? nullptr : it->second;
}
Obj *me()
{
    for (auto &o : W().objs)
        if (o->alive && o->cls == "BP_Stalker2Character_C")
            return o.get();
    return nullptr;
}
Obj *sub(Obj *owner, const std::string &cls, const std::string &name)
{
    Obj *o = fo::make(cls, name);
    o->owner = owner;
    return o;
}
std::string hexs(const std::string &s)
{
    static const char *H = "0123456789abcdef";
    std::string o;
    for (unsigned char c : s)
    {
        o.push_back(H[c >> 4]);
        o.push_back(H[c & 15]);
    }
    return o;
}
std::string unhex(const std::string &s)
{
    std::string o;
    for (size_t i = 0; i + 1 < s.size(); i += 2)
        o.push_back((char)std::strtol(s.substr(i, 2).c_str(), nullptr, 16));
    return o;
}
std::string num(double v)
{
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}

int run_pure(const char *path)
{
    std::ifstream f(path, std::ios::binary);
    std::string line;
    while (std::getline(f, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        size_t tab = line.find('\t');
        if (tab == std::string::npos)
            continue;
        std::string kind = line.substr(0, tab), a = unhex(line.substr(tab + 1)), out;
        if (kind == "wvrule")
        {
            auto r = wv_rule(a);
            out = r ? (r->path + "|" + r->vx + "|" + r->sid) : "nil";
        }
        else if (kind == "wssafe")
            out = ws_safe(a) ? "1" : "0";
        else if (kind == "wvsafe")
            out = wv_safe(a) ? "1" : "0";
        else if (kind == "wsparse")
        {
            for (auto &e : ws_parse(a))
                out += num(e.sq) + "," + e.nm + "," + e.k + "," + e.pl + "," + num(e.n) + ";";
        }
        else if (kind == "strip")
            out = strip_dot(a) + "|" + strip_class(a) + "|" + (has_dot_leaf(a) ? "1" : "0") + "|" + last_seg(a);
        else if (kind == "cmd")
            out = s2m_console::cmd_name(a);
        else
            continue;
        std::printf("%s\t%s\t%s\n", kind.c_str(), hexs(a).c_str(), hexs(out).c_str());
    }
    return 0;
}

Obj *pawn(const std::string &n, double x, double y, double z, double yaw, long long uid, long long pid)
{
    Obj *p = fo::make("BP_NPC_C", n);
    p->pawn = true;
    p->loc = {x, y, z};
    p->rot = {0, yaw, 0};
    p->uid = uid;
    p->pid = pid;
    p->ctl = sub(p, "AIController", n + "_ctl");
    p->brain = sub(p->ctl, "BrainComponent", n + "_brain");
    p->ctl->brain = p->brain;
    p->cm = sub(p, "CharacterMovementComponent", n + "_cm");
    p->mesh = sub(p, "SkeletalMeshComponent", n + "_mesh");
    p->ai = sub(p->mesh, "AnimInstance", n + "_ai");
    p->mesh->ai = p->ai;
    return p;
}
Obj *montage(const std::string &full)
{
    if (full == "-")
        return nullptr;
    size_t d = full.rfind('.');
    std::string nm = d == std::string::npos ? full : full.substr(d + 1);
    return fo::make("AnimMontage", nm, false, full);
}

int run_scen(const char *path)
{
    std::ifstream f(path, std::ios::binary);
    std::string line;
    int ln = 0;
    fo::init_modules();
    std::string lastText;
    bool hasText = false;
    while (std::getline(f, line))
    {
        ++ln;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        auto t = toks(line);
        if (t.empty() || t[0][0] == ';')
            continue;
        W().trace.clear();
        const std::string &c = t[0];
        if (c == "role")
            W().role = t[1];
        else if (c == "t")
            fo::advance(D(t[1]));
        else if (c == "flag")
            W().flags[t[1]] =
                (t[2].find('.') != std::string::npos) ? x0::Val::F(D(t[2])) : x0::Val::I(std::atoll(t[2].c_str()));
        else if (c == "me")
        {
            Obj *m = me();
            if (!m)
            {
                m = fo::make("BP_Stalker2Character_C", "Me");
                m->pawn = true;
            }
            m->loc = {D(t[1]), D(t[2]), D(t[3])};
        }
        else if (c == "newme")
        {
            Obj *m = me();
            x0::Vec3 l = m ? m->loc : x0::Vec3{};
            if (m)
                m->alive = false;
            Obj *n = fo::make("BP_Stalker2Character_C", "Me");
            n->pawn = true;
            n->loc = l;
        }
        else if (c == "remote")
        {
            W().snap.ok = true;
            if (t[1] == "none")
                W().snap.has_pos = false;
            else
            {
                W().snap.has_pos = true;
                W().snap.x = D(t[1]);
                W().snap.y = D(t[2]);
                W().snap.z = D(t[3]);
            }
        }
        else if (c == "pawn")
            pawn(t[1], D(t[2]), D(t[3]), D(t[4]), D(t[5]), std::atoll(t[6].c_str()), std::atoll(t[7].c_str()));
        else if (c == "mv")
        {
            Obj *o = N(t[1]);
            o->loc = {D(t[2]), D(t[3]), D(t[4])};
            if (t.size() > 5)
                o->rot.yaw = D(t[5]);
        }
        else if (c == "vel")
            N(t[1])->vel = {D(t[2]), D(t[3]), 0};
        else if (c == "threat")
            N(t[1])->threat = t[2] == "1";
        else if (c == "dead")
            N(t[1])->isAlive = false;
        else if (c == "gone")
            N(t[1])->alive = false;
        else if (c == "lock")
            W().lock = t[1] == "-" ? "" : t[1];
        else if (c == "sleep")
            me()->sleeping = t[1] == "1";
        else if (c == "cmcon")
            N(t[1])->cm->tickOn = true;
        else if (c == "x1")
        {
            W().snap.ok = true;
            W().snap.seq = (uint64_t)std::atoll(t[1].c_str());
            W().snap.t = D(t[2]);
            W().x1 = t.size() > 3 ? rest(line, 3) : "";
        }
        else if (c == "weapon")
        {
            Obj *o = N(t[1]);
            o->weapon = sub(o, "SkeletalMeshComponent", t[1] + "_wpn");
            o->weapon->skel = fo::make("SkeletalMesh", t[2]);
            if (t.size() > 3 && t[3] != "-")
            {
                std::string s = t[3];
                size_t b = 0;
                while (b <= s.size())
                {
                    size_t e = s.find(',', b);
                    o->weapon->socks.insert(s.substr(b, e == std::string::npos ? std::string::npos : e - b));
                    if (e == std::string::npos)
                        break;
                    b = e + 1;
                }
            }
        }
        else if (c == "montage")
            N(t[1])->ai->mont = montage(t[2]);
        else if (c == "face")
        {
            Obj *o = N(t[1]);
            o->ai->face = sub(o->ai, "SkeletalMeshComponent", t[1] + "_face");
            o->ai->face->ai = sub(o->ai->face, "AnimInstance", t[1] + "_fai");
        }
        else if (c == "facemont")
            N(t[1])->ai->face->ai->mont = montage(t[2]);
        else if (c == "animref")
        {
            Obj *m = N(t[1])->ai->mont;
            if (m)
                m->animRef = montage(t[2]);
        }
        else if (c == "speaker")
        {
            Obj *o = N(t[1]);
            Obj *vc = fo::make("VoiceoverSpeechComponent", t[1] + "_vc");
            vc->spk = sub(o, "AkComponent", t[1] + "_spk");
        }
        else if (c == "spkev")
        {
            Obj *s = N(t[1] + "_spk");
            if (t[2] == "-")
                s->ev = nullptr;
            else
            {
                size_t d = t[2].rfind('.');
                s->ev = fo::make("AkAudioEvent", t[2].substr(d + 1), false, t[2]);
            }
        }
        else if (c == "asset")
        {
            size_t d = t[2].rfind('.');
            fo::make(t[1], t[2].substr(d + 1), true, t[2]);
        }
        else if (c == "natactor")
            W().nat[t[1]] = N(t[2]);
        else if (c == "mgr")
        {
            fo::make("CustomConsoleManagerAM", "AM");
            fo::make("CustomConsoleManagerSS", "SS");
        }
        else if (c == "med")
            fo::make("CppMediator", "Default__CppMediator", true, "/Script/Stalker2.Default__CppMediator");
        else if (c == "cdo")
        {
            fo::make("AkGameplayStatics", "AkGS", true, "/Script/AkAudio.Default__AkGameplayStatics");
            fo::make("NiagaraFunctionLibrary", "Niagara", true, "/Script/Niagara.Default__NiagaraFunctionLibrary");
        }
        else if (c == "step")
        {
            if (t[1] == "ws")
                W().rows["wshotWs"]();
            else if (t[1] == "aiw")
                W().rows["aiwatch"]();
        }
        else if (c == "out")
        {
            std::string s = W().tags["WS"]();
            fo::tr("out " + s);
        }
        else if (c == "shot")
        {
            Obj *o = N(t[1]);
            Obj *k = N(t[1] + "_iac");
            if (!k)
                k = sub(o, "ItemAppearanceComponent", t[1] + "_iac");
            W().hooks[L"/Script/Stalker2.ItemAppearanceComponent:OnShotSoundStart"](fo::ref(k));
        }
        else
        {
            std::printf("bad command line %d: %s\n", ln, line.c_str());
            return 2;
        }
        (void)lastText;
        (void)hasText;
        std::vector<std::string> tr = W().trace;
        std::sort(tr.begin(), tr.end());
        std::printf("== %d %s\n", ln, line.c_str());
        for (auto &s : tr)
            std::printf("%s\n", s.c_str());
    }
    return 0;
}
} // namespace

static int run_console()
{
    auto count_lines = [](const std::string &s) -> size_t {
        if (s.empty())
            return 0;
        return 1 + static_cast<size_t>(std::count(s.begin(), s.end(), '\n'));
    };

    nola::diag::set_enabled(false);
    std::string reply;
    if (!s2m_console::handle("nola log status", &reply) || reply.find("OFF") == std::string::npos ||
        reply.find("nola.log") == std::string::npos || reply.find('\n') == std::string::npos)
        return 1;
    if (!s2m_console::handle("nola logging status", &reply) || reply.find("OFF") == std::string::npos ||
        reply.find("nola.log") == std::string::npos)
        return 101;
    if (!s2m_console::handle("nola log debug", &reply) || !nola::diag::enabled() ||
        reply.find("ON") == std::string::npos || reply.find("nola.log") == std::string::npos ||
        reply.find("output: UE4SS.log") != std::string::npos)
        return 2;
    if (!s2m_console::handle("nola log status", &reply) || reply.find("ON") == std::string::npos)
        return 3;
    if (!s2m_console::handle("nola logging off", &reply) || nola::diag::enabled() ||
        reply.find("to UE4SS.log") != std::string::npos || reply.find('\n') == std::string::npos)
        return 4;
    if (!s2m_console::handle("nola log warn", &reply) || reply.find("level: warn") == std::string::npos ||
        reply.find("nola.log") == std::string::npos || reply.find("output: UE4SS.log") != std::string::npos)
        return 11;
    if (!s2m_console::handle("nola logging silent", &reply) || reply.find("level: silent") == std::string::npos ||
        reply.find("nola.log") == std::string::npos)
        return 12;
    if (!s2m_console::handle("nola log level error", &reply) || reply.find("level: error") == std::string::npos ||
        reply.find("nola.log") == std::string::npos)
        return 13;
    if (!s2m_console::handle("nola logging info", &reply) || reply.find("level: info") == std::string::npos ||
        reply.find("nola.log") == std::string::npos)
        return 14;
    if (!s2m_console::handle("nola log dump", &reply) || reply.find("state: OFF") == std::string::npos)
        return 16;

    // Bare `nola`, `nola help`, and unknown subcommands fit <= 13 lines and include `nola host`
    if (!s2m_console::handle("nola", &reply) || reply.find("NOLA commands") == std::string::npos ||
        reply.find("nola host") == std::string::npos || count_lines(reply) > 13)
        return 17;
    if (!s2m_console::handle("nola ccc", &reply) || reply.find("nola host") == std::string::npos)
        return 5;
    if (!s2m_console::handle("nola statsu", &reply) || reply.find("did you mean 'status'?") == std::string::npos ||
        reply.find("nola host") == std::string::npos)
        return 18;
    if (!s2m_console::handle("nola help", &reply) || reply.find("NOLA commands") == std::string::npos ||
        count_lines(reply) > 13)
        return 6;

    // All help topics + aliases
    const std::pair<const char *, const char *> topics[] = {
        {"nola help status", "nola status mods"},
        {"nola help st", "nola status all"},
        {"nola help mods", "nola status mods"},
        {"nola help host", "nola host eos"},
        {"nola help join", "[filter]"},
        {"nola help leave", "aliases: off, disconnect"},
        {"nola help off", "aliases: off, disconnect"},
        {"nola help peer", "eos|steam|ip"},
        {"nola help peers", "nola peer reconnect"},
        {"nola help scan", "nola peer restart"},
        {"nola help name", "Quote \"show\" or \"clear\""},
        {"nola help config", "nola config diff"},
        {"nola help cfg", "nola config reset"},
        {"nola help difficulty", "nola difficulty"},
        {"nola help log", "nola log debug"},
        {"nola logging help", "nola log debug"},
        {"nola help perf", "nola perf threads"},
        {"nola help debug", "nola debug savestore"},
        {"nola help dbg", "nola debug unstick"},
        {"nola help clock", "nola debug fr"},
        {"nola help emresume", "nola debug census"},
        {"nola help bogus", "unknown help topic 'bogus'"},
    };
    int tcode = 20;
    for (const auto &tc : topics)
    {
        if (!s2m_console::handle(tc.first, &reply) || reply.find(tc.second) == std::string::npos)
            return tcode;
        ++tcode;
    }

    // Quote-aware tokenizer & raw_remainder_after
    {
        auto qt = s2m_console::tokenize("nola peer join \"Strider Wolf\"");
        if (qt.size() != 4 || qt[3].text != "Strider Wolf" || !qt[3].quoted)
            return 50;
        auto qt2 = s2m_console::tokenize("nola peer invite 'Wolf \\'Alpha\\''");
        if (qt2.size() != 4 || qt2[3].text != "Wolf 'Alpha'" || !qt2[3].quoted)
            return 51;
        auto nq1 = s2m_console::tokenize("nola name \"show\"");
        auto nq2 = s2m_console::tokenize("nola name show");
        auto nq3 = s2m_console::tokenize("nola name \"clear\"");
        if (nq1.size() != 3 || !nq1[2].quoted || nq1[2].text != "show")
            return 52;
        if (nq2.size() != 3 || nq2[2].quoted || nq2[2].text != "show")
            return 53;
        if (nq3.size() != 3 || !nq3[2].quoted || nq3[2].text != "clear")
            return 54;
        if (s2m_console::raw_remainder_after("nola name   Strider Wolf  ", 2) != "Strider Wolf")
            return 55;
        if (s2m_console::raw_remainder_after("nola name", 2) != "")
            return 56;
        if (s2m_console::raw_remainder_after("nola_mod_state MyMod MyKey \"\"", 3) != "")
            return 67;
        if (s2m_console::raw_remainder_after("nola_mod_emit MyMod MyKey \"hello world\"", 3) != "hello world")
            return 68;
        if (!s2m_console::handle("nola_mod_world_state MyMod Key val", &reply) || !reply.empty())
            return 69;
        if (!s2m_console::handle("nola_mod_emit", &reply) || reply.find("Usage:") == std::string::npos)
            return 70;
    }

    // Verb resolution, alias parity & logfmt sanitizer
    {
        s2m_console::Verb v = s2m_console::Verb::help;
        const char *canon = nullptr;
        if (!s2m_console::resolve_verb("off", v, canon) || v != s2m_console::Verb::leave ||
            std::string(canon) != "leave")
            return 57;
        if (!s2m_console::resolve_verb("disconnect", v, canon) || v != s2m_console::Verb::leave)
            return 58;
        if (!s2m_console::resolve_verb("st", v, canon) || v != s2m_console::Verb::status)
            return 59;
        if (!s2m_console::resolve_verb("logging", v, canon) || v != s2m_console::Verb::log)
            return 60;
        if (!s2m_console::resolve_verb("cfg", v, canon) || v != s2m_console::Verb::config)
            return 61;
        if (!s2m_console::resolve_verb("dbg", v, canon) || v != s2m_console::Verb::debug)
            return 62;
        if (s2m_console::sanitize_cmd_raw("nola\tstatus\r\n  mods\x07", 12) != "nola status")
            return 63;
        std::string row =
            s2m_console::format_peer_row(1, "ip", "ZoneHost", "192.168.1.5:27777", "HOSTING (1/4, 2ms)", "lan");
        if (row.find("[1] ip | ZoneHost | 192.168.1.5:27777 | HOSTING (1/4, 2ms) [lan]") == std::string::npos)
            return 64;
    }

    // Session gating for peer restart / reconnect (solo boot_role != active session)
    {
        s2m_console::SessionProbe soloHost;
        soloHost.boot_host = true;
        auto dSolo = s2m_console::classify_session(soloHost);
        if (dSolo.in_session || dSolo.is_host || dSolo.is_join)
            return 66;

        s2m_console::SessionProbe pendingSteamJoin;
        pendingSteamJoin.boot_host = true;
        pendingSteamJoin.has_steam_lobby = true;
        auto dJoin = s2m_console::classify_session(pendingSteamJoin);
        if (!dJoin.in_session || dJoin.is_host || !dJoin.is_join)
            return 67;

        s2m_console::SessionProbe rawIpClient;
        rawIpClient.raw_ip_live = true;
        rawIpClient.boot_client = true;
        auto dIp = s2m_console::classify_session(rawIpClient);
        if (!dIp.in_session || dIp.is_host || !dIp.is_join)
            return 68;

        s2m_console::SessionProbe eosHost;
        eosHost.eos_hosting = true;
        auto dEos = s2m_console::classify_session(eosHost);
        if (!dEos.in_session || !dEos.is_host || dEos.is_join)
            return 69;
    }

    // Debug action dispatch table (vault, anoms, tp, allowlisted cmds)
    {
        using s2m_console::DebugOp;
        if (s2m_console::resolve_debug_op("vault") != DebugOp::vault ||
            s2m_console::resolve_debug_op("anoms") != DebugOp::anoms ||
            s2m_console::resolve_debug_op("tp") != DebugOp::tp ||
            s2m_console::resolve_debug_op("tptohost") != DebugOp::tptohost ||
            s2m_console::resolve_debug_op("tphosttome") != DebugOp::tphosttome ||
            s2m_console::resolve_debug_op("tpto1") != DebugOp::tpto ||
            s2m_console::resolve_debug_op("unstick") != DebugOp::unstick ||
            s2m_console::resolve_debug_op("fr") != DebugOp::allowlisted_cmd ||
            s2m_console::resolve_debug_op("census") != DebugOp::allowlisted_cmd ||
            s2m_console::resolve_debug_op("inv") != DebugOp::allowlisted_cmd ||
            s2m_console::resolve_debug_op("savestore") != DebugOp::allowlisted_cmd ||
            s2m_console::resolve_debug_op("idropnow") != DebugOp::unknown)
            return 70;
    }

    // s2q silent fast-path (no help output, returns true)
    reply = "stale";
    if (!s2m_console::handle("s2q H 1", &reply) || !reply.empty())
        return 65;

    {
        auto v = s2m_wshot::pure::ws_parse("1,PLY,s,SK_AK74,1,d10.5:-20.0,s1;2,PLY,s,SK_PM,2");
        if (v.size() != 2 || !v[0].sil || !v[0].dir || v[1].sil)
            return 10;
    }
    {
        auto v =
            s2m_wshot::pure::ws_parse("4,Bandit1,x,Voiceover/Bandit/VO_Hi,0;5,Bandit1,v,Voiceover/Bandit/VO_Yo,65");
        if (v.size() != 2 || v[0].k != "x" || v[0].pl != "Voiceover/Bandit/VO_Hi" || v[0].n != 0 || v[1].k != "v" ||
            v[1].n != 65)
            return 11;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2 || std::string(argv[1]) != "console")
    {
        std::printf("usage: test_orphans console\n");
        return 2;
    }
    int rc = run_console();
    if (rc == 0)
        std::printf("PASS console selftest\n");
    return rc;
}
