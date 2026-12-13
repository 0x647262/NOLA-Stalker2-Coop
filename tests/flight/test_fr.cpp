#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "s2x_fr_core.h"

static int g_fail = 0;
static int g_pass = 0;

static void check(bool ok, const char *name, const std::string &detail = {})
{
    if (ok)
    {
        ++g_pass;
        std::printf("PASS %s\n", name);
    }
    else
    {
        ++g_fail;
        std::printf("FAIL %s %s\n", name, detail.c_str());
    }
}

static bool write_file(const char *path, const std::vector<uint8_t> &b)
{
    FILE *f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f)
        return false;
    bool ok = std::fwrite(b.data(), 1, b.size(), f) == b.size();
    std::fclose(f);
    return ok;
}

int main(int argc, char **argv)
{
    const char *wrap = argc > 1 ? argv[1] : "out\\wrap.frd";
    using namespace frc;
    {
        const uint32_t cap = 1024;
        std::vector<uint8_t> mem(bytes_for(cap));
        Ring r;
        check(r.attach(mem.data(), mem.size(), cap, true, 10000000, 5000, 1700000000000000LL, 4242), "attach ring");
        for (uint32_t i = 0; i < 2600; ++i)
            r.put(5000 + i * 100, 1700000000000000LL + i * 10, k_log, (uint8_t)(i % f_count), -1, "w", i, i * 7, i, 0,
                  "rec " + std::to_string(i));
        check(r.count() == 2600, "count after wrap", std::to_string(r.count()));
        const Rec *recs = reinterpret_cast<const Rec *>(mem.data() + kHdrSize);
        bool slots = true;
        uint64_t lo = 2600 - cap, minn = ~0ULL, maxn = 0;
        for (uint32_t s = 0; s < cap; ++s)
        {
            const Rec &x = recs[s];
            if (x.n == 0 || (x.n - 1) % cap != s || x.n - 1 < lo)
                slots = false;
            if (x.seq != (uint32_t)(x.n - 1))
                slots = false;
            minn = x.n < minn ? x.n : minn;
            maxn = x.n > maxn ? x.n : maxn;
        }
        check(slots, "every slot holds a record of the last cap writes");
        check(minn == lo + 1 && maxn == 2600, "oldest and newest record after wrap",
              std::to_string(minn) + ".." + std::to_string(maxn));
        const Rec &last = recs[(2600 - 1) % cap];
        check(std::string(last.text) == "rec 2599" && std::string(last.tag) == "w", "newest record text and tag");
        std::vector<uint8_t> copy(r.bytes());
        check(r.copy_to(copy.data(), copy.size()), "snapshot copy");
        Hdr *h = reinterpret_cast<Hdr *>(copy.data());
        put_str(h->role, sizeof h->role, "host");
        put_str(h->sid, sizeof h->sid, "1729500000-77");
        put_str(h->host, sizeof h->host, "TESTPC");
        put_str(h->reason, sizeof h->reason, "wrap_test");
        put_str(h->tracked, sizeof h->tracked, "QB");
        check(write_file(wrap, copy), "write the wrap.frd fixture", wrap);
    }
    {
        std::string longt(200, 'x');
        char buf[16];
        put_str(buf, sizeof buf,
                std::string("ab\x01\x7f"
                            "cd"));
        check(std::string(buf) == "ab..cd", "non-printable bytes become dots", buf);
        put_str(buf, sizeof buf, longt);
        check(std::string(buf).size() == 15, "text is cut to the field");
    }
    {
        int n = 0;
        std::string tags;
        each_tag("lead#QB:1;a|b;c#HC:x#bad#Q9:z", [&](std::string_view t, std::string_view p) {
            ++n;
            tags += std::string(t) + "=" + std::string(p) + " ";
        });
        check(n == 3 && tags == "QB=1;a|b;c HC=x Q9=z ", "x1 tag split matches the bridge rules", tags);
    }
    {
        auto split = [](std::string_view x1) {
            std::string o;
            each_tag(x1,
                     [&](std::string_view t, std::string_view p) { o += std::string(t) + "=" + std::string(p) + ";"; });
            return o;
        };
        check(split("#AB:x#y") == "AB=x;", "x1 tag split: '#' inside a payload ends the frame");
        check(split("#AB:#") == "AB=;", "x1 tag split: lone '#' payload is empty");
        check(split("#AB:x#CD:z") == "AB=x;CD=z;", "x1 tag split: two frames");
        check(split("#AB:") == "AB=;", "x1 tag split: empty payload");
        check(split("#AB x").empty(), "x1 tag split: missing ':' is not a frame");
        check(split("#AB:1#CD:2") == "AB=1;CD=2;", "x1 tag split: back-to-back frames");
        check(split("lead#AB:x") == "AB=x;", "x1 tag split: leading text is skipped");
        check(split("#aB:x").empty() && split("#:x").empty() && split("#1B:x").empty(),
              "x1 tag split: tag must be [A-Z][A-Z0-9]*");
        check(split("#AB:x#y#CD:z") == "AB=x;CD=z;", "x1 tag split: text after a stray '#' is dropped");
        check(split("#AB:x#") == "AB=x;", "x1 tag split: trailing '#' is dropped");
        check(split("#A#B:q") == "B=q;", "x1 tag split: header after a tagless '#'");
    }
    {
        const uint32_t cap = 256;
        std::vector<uint8_t> mem(bytes_for(cap));
        Ring r;
        r.attach(mem.data(), mem.size(), cap, true, 1000, 0, 0, 1);
        TagTab tab;
        Clock c{100, 1, 10.0};
        int a = tag_diff(r, tab, c, k_tx_tag, 1, 8, "#QB:1;x;y#H:1", 0.25);
        c.t = 10.05;
        int b = tag_diff(r, tab, c, k_tx_tag, 1, 9, "#QB:1;x;y#H:1", 0.25);
        c.t = 10.1;
        int d = tag_diff(r, tab, c, k_tx_tag, 1, 10, "#QB:2;x;y#H:1", 0.25);
        c.t = 10.2;
        int e = tag_diff(r, tab, c, k_tx_tag, 1, 11, "#QB:3;x;y#H:1", 0.25);
        c.t = 10.6;
        int f = tag_diff(r, tab, c, k_tx_tag, 1, 12, "#QB:3;x;y#H:1", 0.25);
        check(a == 2 && b == 0, "unchanged tags are not recorded again", std::to_string(a) + "," + std::to_string(b));
        check(d == 0 && e == 0, "changes inside 0.25 s are coalesced", std::to_string(d) + "," + std::to_string(e));
        const Rec *recs = reinterpret_cast<const Rec *>(mem.data() + kHdrSize);
        bool last_ok = f == 1 && r.count() == 3 && std::string(recs[2].tag) == "QB" && recs[2].aux == 2 &&
                       recs[2].hash == fnv("3;x;y") && recs[2].seq == 12;
        check(last_ok, "the settled value is recorded later with the coalesced count",
              std::to_string(f) + " aux=" + std::to_string(recs[2].aux));
    }
    {
        // Dot-split <mod>.<event> log head parsing, 7-char tag, family resolution, and f_inv id extraction.
        const uint32_t cap = 64;
        std::vector<uint8_t> mem(bytes_for(cap));
        Ring r;
        r.attach(mem.data(), mem.size(), cap, true, 1000, 0, 0, 1);

        LogHead h1 = parse_log_head("quest.qbranch id=1 ok=1");
        check(h1.mod == "quest" && h1.event == "qbranch" && resolve_fam(h1) == f_quest,
              "dot-split resolves event fam (quest.qbranch)");
        r.put(1, 1, k_log, resolve_fam(h1), -1, h1.event, 0, 0, 0, 0, "quest.qbranch id=1 ok=1");

        LogHead h2 = parse_log_head("net.rel10 pend=1 resend=2 rx_recover=0 dup=0 drop=0 ack_rx=5 ack_tx=6");
        check(h2.mod == "net" && h2.event == "rel10" && resolve_fam(h2) == f_net,
              "dot-split falls back to mod fam (net.rel10)");
        r.put(2, 2, k_log, resolve_fam(h2), -1, h2.event, 0, 0, 0, 0, "net.rel10 pend=1");

        LogHead h3 = parse_log_head("perf.framegap10 frames=600 max_ms=18.2 b0=590");
        check(h3.mod == "perf" && h3.event == "framegap10" && resolve_fam(h3) == f_session,
              "dot-split perf.framegap10 -> f_session");
        r.put(3, 3, k_log, resolve_fam(h3), -1, h3.event, 0, 0, 0, 0, "perf.framegap10 frames=600");

        LogHead h4 = parse_log_head("census.inv id=unpaired_visible_npc first_s=140 key=u555");
        check(h4.mod == "census" && h4.event == "inv" && resolve_fam(h4) == f_inv,
              "dot-split census.inv resolves event -> f_inv before mod");
        check(extract_inv_id(h4.rest) == "unpaired_visible_npc", "f_inv extracts id=<val> stripping id= prefix",
              std::string(extract_inv_id(h4.rest)));

        LogHead h5 = parse_log_head("census.wh wall_ms=1760000000000 role=host t_s=100");
        check(h5.mod == "census" && h5.event == "wh" && resolve_fam(h5) == f_session,
              "dot-split census.wh falls back to census -> f_session");

        LogHead h6 = parse_log_head("NOLA INV legacy_rule first=10 key=u1");
        check(h6.mod.empty() && h6.event == "INV" && resolve_fam(h6) == f_inv,
              "legacy NOLA INV still resolves to f_inv");
        check(extract_inv_id(h6.rest) == "legacy_rule", "legacy NOLA INV falls back to first post-event token",
              std::string(extract_inv_id(h6.rest)));

        LogHead h7 = parse_log_head("S2NET relay stats");
        check(h7.net && h7.event == "relay" && resolve_fam(h7) == f_net, "legacy S2NET prefix resolves to f_net");

        // Verify 7-char tag written is event (not mod.event)
        const Rec *recs = reinterpret_cast<const Rec *>(mem.data() + kHdrSize);
        check(std::string(recs[0].tag) == "qbranch" && std::string(recs[1].tag) == "rel10" &&
                  std::string(recs[2].tag) == "framega",
              "7-char Rec::tag stores event name, not mod.event",
              std::string(recs[0].tag) + "," + recs[1].tag + "," + recs[2].tag);

        // Verify English replacements & new <mod> prefixes in s2x_fr_tab.inc
        check(fam_of("campaign") == f_session && fam_of("orphan") == f_npc && fam_of("bodies") == f_body &&
                  fam_of("leash") == f_body,
              "English FR_FAM replacements (session/npc/body)");
        check(fam_of("climate") == f_world && fam_of("sleep") == f_world && fam_of("rest") == f_world &&
                  fam_of("scene") == f_world,
              "English FR_FAM replacements (world)");
        check(fam_of("clock") == f_net && fam_of("flags") == f_session && fam_of("world") == f_world &&
                  fam_of("body") == f_body && fam_of("combat") == f_combat && fam_of("npc") == f_npc &&
                  fam_of("diag") == f_session && fam_of("pop") == f_npc && fam_of("audio") == f_ui &&
                  fam_of("vault") == f_container && fam_of("wshot") == f_combat,
              "new <mod> prefixes resolve to expected families");
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
