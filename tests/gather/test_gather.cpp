#include <cstdio>
#include <string>
#include <vector>

#include "s2m_gather_logic.h"
#include "s2m_ixtap_logic.h"

namespace
{
int g_fails = 0;

void chk(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++g_fails;
}

using gather::Cfg;
using gather::PeerIn;
using gather::State;
using gather::Target;

Target speaker(const char *key = "A")
{
    Target t;
    t.key = key;
    t.active = true;
    return t;
}

PeerIn peer(int pid, double dist, bool eligible = true)
{
    return PeerIn{pid, eligible, dist};
}

void test_table()
{
    gather::Table t;
    const int n = gather::parse("guid\tquest\ttrader\tx\ty\tobj\n"
                                "0027c2c14f2d5f7d31ff7f9ac15b82ca\tQ1\t0\t100\t200\tGiverObj\n"
                                "0027C2C14F2D5F7D31FF7F9AC15B82CA\tQ2\t0\t100\t200\tGiverObj\n"
                                "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAB\tQ3\t1\t0\t0\tTraderObj\r\n"
                                "short\tQ4\t0\t0\t0\tX\n"
                                "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAC\t\t0\t0\t0\tX\n",
                                t);
    chk(n == 3 && t.size() == 2, "parse keeps valid rows and skips header, bad guid and empty quest");
    const auto it = t.find("0027C2C14F2D5F7D31FF7F9AC15B82CA");
    chk(it != t.end() && it->second.quests.size() == 2 && it->second.quests[1] == "Q2",
        "one speaker collects every quest that hosts a dialogue with it");
    chk(it != t.end() && !it->second.trader && it->second.x == 100 && it->second.y == 200 &&
            it->second.obj == "GiverObj",
        "speaker keeps spawn point and prototype");
    const auto tr = t.find("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAB");
    chk(tr != t.end() && tr->second.trader, "trader flag survives CRLF rows");

    gather::Table j;
    gather::parse("guid\tquest\ttrader\tx\ty\tobj\tjournal\n"
                  "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB1\tE05_SQ03\t0\t1\t2\tO\tE05_SQ03\n"
                  "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB1\tE05_SQ03_P\t0\t1\t2\tO\tE05_SQ03\n"
                  "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB1\tE06_MQ01_P\t0\t1\t2\tO\tE06_MQ01,E06_MQ02\n"
                  "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB2\tOLD_Q\t0\t1\t2\tO\t\n",
                  j);
    const auto jb = j.find("BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB1");
    chk(jb != j.end() && jb->second.quests == std::vector<std::string>{"E05_SQ03", "E06_MQ01", "E06_MQ02"},
        "the gate keys on the journal column, once per journal quest, splitting a comma list");
    const auto jo = j.find("BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB2");
    chk(jo != j.end() && jo->second.quests == std::vector<std::string>{"OLD_Q"},
        "a row with an empty journal column falls back to the quest column");
}

void test_gate_rule()
{
    Cfg c;
    {
        State st;
        const auto o = gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 3000)});
        chk(o.block && o.hold && o.logHold && st.holding, "a far player holds the dialogue");
        chk(o.waiting.size() == 1 && o.waiting[0].pid == 1 && o.waiting[0].distCm == 3000,
            "the hold names who is missing and how far");
    }
    {
        State st;
        chk(!gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 1500)}).block,
            "a player exactly at the radius is near enough");
        chk(gather::press(c, st, 101, speaker(), std::vector<PeerIn>{peer(1, 1500.5)}).block,
            "a player just past the radius holds the dialogue");
    }
    {
        State st;
        chk(!gather::press(c, st, 100, speaker(), std::vector<PeerIn>{}).block, "nobody connected: no hold");
        chk(!gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 9000, false)}).block,
            "a far player who is loading, dead or downed is not waited for");
        chk(!st.holding, "an ineligible player never starts a hold");
    }
    {
        State st;
        Target t = speaker();
        t.trader = true;
        const auto o = gather::press(c, st, 100, t, std::vector<PeerIn>{peer(1, 9000)});
        chk(!o.block && !st.holding, "a trader is never held, even with a quest dialogue and a far player");
    }
    {
        State st;
        Target t = speaker();
        t.active = false;
        chk(!gather::press(c, st, 100, t, std::vector<PeerIn>{peer(1, 9000)}).block, "an inactive quest is not held");
        Target none;
        chk(!gather::press(c, st, 100, none, std::vector<PeerIn>{peer(1, 9000)}).block,
            "an actor that is not a speaker is not held");
        Cfg off = c;
        off.on = false;
        chk(!gather::press(off, st, 100, speaker(), std::vector<PeerIn>{peer(1, 9000)}).block,
            "gatherdlg off never holds");
    }
}

void test_override_and_timeout()
{
    Cfg c;
    const std::vector<PeerIn> away{peer(1, 5000)};
    {
        State st;
        gather::press(c, st, 100, speaker(), away);
        auto o = gather::press(c, st, 105, speaker(), away);
        chk(o.block && !o.hold && o.release == nullptr, "a second press before the override delay stays blocked");
        o = gather::press(c, st, 109.5, speaker(), away);
        chk(o.block, "still blocked just before gatherdlgo");
        o = gather::press(c, st, 110, speaker(), away);
        chk(!o.block && o.release && std::string(o.release) == "override" && !st.holding,
            "a press after gatherdlgo starts the dialogue and releases the hold");
        o = gather::press(c, st, 111, speaker(), away);
        chk(!o.block && !o.hold, "the speaker stays released for the presses that follow");
        o = gather::press(c, st, 200, speaker(), away);
        chk(o.block && o.hold, "the release grant expires");
        o = gather::press(c, st, 205, speaker("B"), away);
        chk(o.block && o.hold && o.release && std::string(o.release) == "retarget",
            "another speaker gets its own hold");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), away);
        auto o = gather::tick(c, st, 129.9, away);
        chk(o.block && !o.release && st.holding, "the wait goes on until gathermax");
        o = gather::tick(c, st, 130, away);
        chk(!o.block && o.release && std::string(o.release) == "timeout" && !st.holding,
            "gathermax releases the hold without a press");
        o = gather::press(c, st, 131, speaker(), away);
        chk(!o.block && !o.hold, "after the timeout the next press starts the dialogue");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), away);
        auto o = gather::press(c, st, 131, speaker(), away);
        chk(!o.block && o.release && std::string(o.release) == "timeout", "a press past gathermax passes as a timeout");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), away);
        const auto o = gather::press(c, st, 100.05, speaker(), away);
        chk(o.block && !o.hold && !o.logHold, "a double fire of one physical press is blocked quietly");
        const auto o2 = gather::press(c, st, 110.1, speaker(), away);
        chk(!o2.block && o2.release && std::string(o2.release) == "override",
            "the debounce does not delay a real second press");
    }
}

void test_release_reasons()
{
    Cfg c;
    {
        State st;
        gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 5000), peer(2, 4000)});
        auto o = gather::tick(c, st, 101, std::vector<PeerIn>{peer(1, 800), peer(2, 4000)});
        chk(o.block && st.holding && o.waiting.size() == 1 && o.waiting[0].pid == 2,
            "one of two players arriving keeps the hold on the other");
        o = gather::tick(c, st, 102, std::vector<PeerIn>{peer(1, 800), peer(2, 900)});
        chk(!o.block && o.release && std::string(o.release) == "near", "everyone near releases the hold");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 5000)});
        const auto o = gather::tick(c, st, 101, std::vector<PeerIn>{peer(1, 5000, false)});
        chk(o.release && std::string(o.release) == "peer_gone", "the waited-on player leaving releases the hold");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 5000)});
        const auto o = gather::tick(c, st, 101, std::vector<PeerIn>{});
        chk(o.release && std::string(o.release) == "peer_gone", "a disconnected player releases the hold");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 5000)});
        const auto o = gather::press(c, st, 102, speaker(), std::vector<PeerIn>{peer(1, 700)});
        chk(!o.block && o.release && std::string(o.release) == "near", "a press once everyone is near passes");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 5000)});
        Target trader = speaker();
        trader.trader = true;
        const auto o = gather::press(c, st, 101, trader, std::vector<PeerIn>{peer(1, 5000)});
        chk(!o.block && o.release && std::string(o.release) == "retarget" && !st.holding,
            "pressing on a trader drops the hold on another speaker");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 5000)});
        const char *why = gather::scene_started(st);
        chk(why && std::string(why) == "scene" && !st.holding, "a dialogue that starts some other way ends the hold");
        chk(gather::scene_started(st) == nullptr, "no hold, nothing to end");
    }
    {
        State st;
        gather::press(c, st, 100, speaker(), std::vector<PeerIn>{peer(1, 5000)});
        Cfg off = c;
        off.on = false;
        const auto o = gather::tick(off, st, 101, std::vector<PeerIn>{peer(1, 5000)});
        chk(o.release && std::string(o.release) == "disabled" && !st.holding, "switching gatherdlg off ends a hold");
    }
}

gather::ToastText english()
{
    using nola_text::Lang;
    using nola_text::T;
    return {nola_text::tx(T::gather_wait, Lang::en), nola_text::tx(T::gather_override, Lang::en),
            nola_text::tx(T::gather_auto, Lang::en)};
}

void test_toast()
{
    Cfg c;
    const gather::ToastText tx = english();
    const std::vector<gather::NamedWaiter> one{{"Ann", 2049}};
    std::string s = gather::compose_toast(c, tx, one, 3.0);
    chk(s == "Waiting for Ann (20 m)\nWaiting ends in 27 s",
        "toast shows the player, the distance in metres and the countdown");
    chk(s.find("Press again") == std::string::npos, "the override hint waits for gatherdlgo");
    s = gather::compose_toast(c, tx, one, 10.0);
    chk(s == "Waiting for Ann (20 m)\nPress again to start anyway\nWaiting ends in 20 s",
        "the override hint appears once gatherdlgo has passed");
    const std::vector<gather::NamedWaiter> two{{"Ann", 2049}, {"Bob", 5000}};
    s = gather::compose_toast(c, tx, two, 0.2);
    chk(s == "Waiting for Ann (20 m)\nWaiting for Bob (50 m)\nWaiting ends in 30 s", "one line per waiting player");
    chk(gather::compose_toast(c, tx, std::vector<gather::NamedWaiter>{}, 1.0).empty(), "nobody waiting: no toast");
    s = gather::compose_toast(c, tx, one, 30.0);
    chk(s.find("Waiting ends") == std::string::npos, "no countdown once the wait is over");

    gather::ToastState ts;
    chk(gather::toast_step(ts, "") == gather::ToastAct::none, "no toast and nothing wanted: nothing to do");
    chk(gather::toast_step(ts, "a") == gather::ToastAct::set, "first text creates the toast");
    chk(gather::toast_step(ts, "a") == gather::ToastAct::none, "unchanged text leaves the toast alone");
    chk(gather::toast_step(ts, "b") == gather::ToastAct::set, "changed text updates it in place");
    chk(gather::toast_step(ts, "") == gather::ToastAct::clear, "nothing waiting clears it");
    chk(gather::toast_step(ts, "") == gather::ToastAct::none, "already cleared");
    chk(gather::toast_step(ts, "b") == gather::ToastAct::set, "a later hold shows it again");
}

int g_callsA = 0, g_callsB = 0;
bool gateA()
{
    ++g_callsA;
    return false;
}
bool gateB()
{
    ++g_callsB;
    return true;
}
bool gateC()
{
    return false;
}
bool gateD()
{
    return false;
}
bool gateE()
{
    return false;
}

void test_gate_list()
{
    s2m_ixtap::GateList gl;
    chk(!gl.any() && gl.size() == 0, "an empty list blocks nothing");
    chk(gl.add(&gateA) && gl.add(&gateB), "two gates register");
    for (int i = 0; i < 50; ++i)
    {
        gl.add(&gateA);
        gl.add(&gateB);
    }
    chk(gl.size() == 2, "registering the same gate every tick never takes another slot");
    g_callsA = g_callsB = 0;
    chk(gl.any(), "any gate that says block blocks the press");
    chk(g_callsA == 1 && g_callsB == 1, "both gates survive re-registration and are consulted");
    chk(!gl.add(nullptr), "a null gate is refused");
    chk(gl.add(&gateC) && gl.add(&gateD) && !gl.add(&gateE) && gl.size() == s2m_ixtap::GateList::kMax,
        "the list is bounded");
    chk(gl.add(&gateA), "an already registered gate still reports success when the list is full");

    s2m_ixtap::GateList only;
    only.add(&gateA);
    only.add(&gateC);
    chk(!only.any(), "no gate blocking passes the press");
}
} // namespace

int main()
{
    test_table();
    test_gate_rule();
    test_override_and_timeout();
    test_release_reasons();
    test_toast();
    test_gate_list();
    std::printf("gather: %d failures\n", g_fails);
    return g_fails ? 1 : 0;
}
