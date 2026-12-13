// Offline checks for the ItemPrototypes `.cfg` detector overlay parser (s2x_overlay_logic.h).
// Pure header-only logic: no engine, no Win32, no pak IO.
#include "../../src/s2x_overlay_logic.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace x0::overlay;

namespace
{
int g_fail = 0, g_ok = 0;
void check(bool c, const char *what)
{
    if (c)
        ++g_ok;
    else
    {
        ++g_fail;
        std::printf("FAIL %s\n", what);
    }
}

// The detector tier patch a popular QoL pak ships: per-detector `{bpatch}` blocks with a
// float suffix on Veles and a `//` header.
const char *kQolPatch = "// Detector Radii (S.T.A.L.K.E.R. 2 Patch 2.1+)\n"
                        "// Upstream: https://example.invalid/mods/822\n"
                        "\n"
                        "Echo : struct.begin {bpatch}\n"
                        "   ShowArtifactRadius = 400.0\n"
                        "   DetectorWorkRadius = 5000.0\n"
                        "struct.end\n"
                        "\n"
                        "Gilka : struct.begin {bpatch}\n"
                        "   ShowArtifactRadius = 800.0\n"
                        "   DetectorWorkRadius = 10000.0\n"
                        "struct.end\n"
                        "\n"
                        "Bear : struct.begin {bpatch}\n"
                        "   ShowArtifactRadius = 500.0\n"
                        "   DetectorWorkRadius = 6000.0\n"
                        "struct.end\n"
                        "\n"
                        "Veles : struct.begin {bpatch}\n"
                        "   ShowArtifactRadius = 600.f\n"
                        "   DetectorWorkRadius = 7000.0\n"
                        "struct.end\n";

const DetCfgOv *find(const std::vector<DetCfgOv> &v, const char *sid)
{
    for (const auto &e : v)
        if (e.sid == sid)
            return &e;
    return nullptr;
}

void parseCases()
{
    std::vector<DetCfgOv> v;
    det_cfg_apply(v, kQolPatch);
    check(v.size() == 4, "bpatch: one entry per detector block");
    const DetCfgOv *echo = find(v, "Echo");
    check(echo && echo->hasShow && echo->showRad == 400.0 && echo->hasWork && echo->workRad == 5000.0,
          "bpatch: Echo show=400 work=5000");
    const DetCfgOv *veles = find(v, "Veles");
    check(veles && veles->hasShow && veles->showRad == 600.0 && veles->workRad == 7000.0,
          "bpatch: `600.f` float suffix parses as 600");
    check(find(v, "Gilka") && find(v, "Gilka")->showRad == 800.0, "bpatch: Gilka show=800");

    // A nested struct inside a detector block must not shadow the outer radii, and `[i]` array
    // rows must be ignored.
    std::vector<DetCfgOv> nested;
    det_cfg_apply(nested, "Bear : struct.begin {bpatch}\n"
                          "   ShowArtifactRadius = 500.0\n"
                          "   EffectPrototypeSIDs : struct.begin\n"
                          "      DetectorWorkRadius = 9999.0\n"
                          "      [0] = Foo\n"
                          "   struct.end\n"
                          "   DetectorWorkRadius = 6000.0\n"
                          "struct.end\n");
    check(nested.size() == 1 && nested[0].workRad == 6000.0 && nested[0].showRad == 500.0,
          "bpatch: nested struct values are ignored");

    // `SID = ...` wins over the block key; brace blocks are accepted too.
    std::vector<DetCfgOv> brace;
    det_cfg_apply(brace, "SomeBlock {\n"
                         "  SID = Echo\n"
                         "  DetectorWorkRadius = 4800.0\n"
                         "}\n");
    check(brace.size() == 1 && brace[0].sid == "Echo" && brace[0].workRad == 4800.0 && !brace[0].hasShow,
          "bpatch: `SID =` overrides the block key in a brace block");

    // Comment handling keeps `//` inside a value but drops a trailing comment.
    std::vector<DetCfgOv> comments;
    det_cfg_apply(comments, "Echo : struct.begin {bpatch}\n"
                            "   ShowArtifactRadius = 410.0 // raised\n"
                            "struct.end\n");
    check(comments.size() == 1 && comments[0].showRad == 410.0, "bpatch: trailing comment is stripped");

    // Garbage that must not produce entries.
    std::vector<DetCfgOv> junk;
    det_cfg_apply(junk, "[*] = AArtifactWeirdBall\n"
                        "ShowArtifactRadius = 400.0\n"
                        "Echo : struct.begin {bpatch}\n"
                        "   ShowArtifactRadius = notanumber\n"
                        "struct.end\n");
    check(junk.empty(), "bpatch: stray keys and non-numeric values produce no entry");
}

void pathCases()
{
    check(
        is_item_proto_cfg_path("Stalker2/Content/GameLite/GameData/ItemPrototypes/ItemPrototypes_patch_Detectors.cfg"),
        "path: ItemPrototypes/*.cfg matches");
    check(is_item_proto_cfg_path("Stalker2\\content\\gamelite\\gamedata\\itemprototypes.cfg"),
          "path: ItemPrototypes.cfg matches case-insensitively with backslashes");
    check(is_item_proto_cfg_path("Content/GameLite/GameData/ItemPrototypes.cfg"),
          "path: mount-prefix-less ItemPrototypes.cfg matches");
    check(!is_item_proto_cfg_path("Stalker2/Content/GameLite/GameData/ItemPrototypesX/Foo.cfg"),
          "path: a sibling directory does not match");
    check(!is_item_proto_cfg_path("Stalker2/Content/GameLite/GameData/AnomalyPrototypes/Anomaly.cfg"),
          "path: AnomalyPrototypes does not match");
    check(!is_item_proto_cfg_path("Stalker2/Content/GameLite/GameData/ItemPrototypes/Readme.txt"),
          "path: non-cfg entries do not match");

    check(is_item_proto_cfg_path(
              "Stalker2/Content/GameLite/ModGameData/ProjectItemizationReborn_Main/ItemPrototypes/Det.cfg"),
          "path: ModGameData/<Plugin>/ItemPrototypes/*.cfg matches");
    check(is_item_proto_cfg_path("Stalker2/Content/GameLite/ModGameData/SomePlugin/ItemPrototypes.cfg"),
          "path: ModGameData/<Plugin>/ItemPrototypes.cfg matches");
    check(is_item_proto_cfg_path("Stalker2/Mods/Plug/Content/GameLite/ModGameData/Plug/ItemPrototypes/A.cfg"),
          "path: Mods/<Plugin>/Content/.../ModGameData/<Plugin>/ItemPrototypes/*.cfg matches");
    check(!is_item_proto_cfg_path("Stalker2/Content/GameLite/ModGameData/ItemPrototypes/A.cfg"),
          "path: ModGameData with no plugin directory does not match");
    check(!is_item_proto_cfg_path("Stalker2/Content/GameLite/ModGameData/Plug/ItemPrototypesX/A.cfg"),
          "path: ModGameData sibling of ItemPrototypes does not match");
    check(!is_item_proto_cfg_path("Stalker2/Content/GameLite/ModGameData/Plug/ItemGeneratorPrototypes/A.cfg"),
          "path: ModGameData other prototype tables do not match");
    check(!is_item_proto_cfg_path("Stalker2/Content/GameLite/ModGameData/Plug/Sub/ItemPrototypes/A.cfg"),
          "path: ItemPrototypes nested below the plugin directory does not match");

    check(det_cfg_pass("Stalker2/Content/GameLite/GameData/ItemPrototypes/A.cfg") == 0, "pass: GameData is pass 0");
    check(det_cfg_pass("Stalker2/Content/GameLite/ModGameData/Plug/ItemPrototypes/A.cfg") == 1,
          "pass: ModGameData/<Plugin> is pass 1");
    check(det_cfg_pass("Stalker2\\Mods\\Plug\\Content\\GameLite\\ModGameData\\Plug\\ItemPrototypes.cfg") == 1,
          "pass: backslashes and the Mods/<Plugin> mount are pass 1");
}

void precedenceCases()
{
    // UE5 mounts non-`_P` paks before `_P` paks, so the later file wins per field while a field the
    // later file leaves out keeps the earlier value.
    std::vector<DetCfgOv> acc;
    det_cfg_apply(acc, "Echo : struct.begin {bpatch}\n"
                       "   ShowArtifactRadius = 400.0\n"
                       "   DetectorWorkRadius = 5000.0\n"
                       "struct.end\n");
    det_cfg_apply(acc, "Echo : struct.begin {bpatch}\n"
                       "   DetectorWorkRadius = 9000.0\n"
                       "struct.end\n");
    const DetCfgOv *e = find(acc, "Echo");
    check(acc.size() == 1 && e && e->showRad == 400.0 && e->workRad == 9000.0,
          "mount order: later pak overrides only the field it sets");
    det_cfg_apply(acc, "Echo : struct.begin {bpatch}\n"
                       "   ShowArtifactRadius = 650.0\n"
                       "struct.end\n");
    e = find(acc, "Echo");
    check(e && e->showRad == 650.0 && e->workRad == 9000.0, "mount order: last writer wins per field");

    // The game loads every GameData file before any ModGameData file, so a plugin value survives a
    // GameData pak that mounts later, and a plugin pak that mounts earlier still loses to nothing.
    std::vector<DetCfgOv> passAcc;
    det_cfg_apply(passAcc,
                  "Gilka : struct.begin {bpatch}\n"
                  "   ShowArtifactRadius = 800.0\n"
                  "   DetectorWorkRadius = 7000.0\n"
                  "struct.end\n",
                  1);
    det_cfg_apply(passAcc,
                  "Gilka : struct.begin {bpatch}\n"
                  "   ShowArtifactRadius = 300.0\n"
                  "struct.end\n",
                  0);
    const DetCfgOv *g = find(passAcc, "Gilka");
    check(g && g->showRad == 800.0 && g->workRad == 7000.0,
          "pass order: a later-mounting GameData pak does not override a ModGameData value");
    det_cfg_apply(passAcc,
                  "Gilka : struct.begin {bpatch}\n"
                  "   DetectorWorkRadius = 6000.0\n"
                  "struct.end\n",
                  1);
    g = find(passAcc, "Gilka");
    check(g && g->showRad == 800.0 && g->workRad == 6000.0, "pass order: within ModGameData the later pak wins");

    std::vector<DetCfgOv> lowFirst;
    det_cfg_apply(lowFirst,
                  "Gilka : struct.begin {bpatch}\n"
                  "   ShowArtifactRadius = 300.0\n"
                  "struct.end\n",
                  0);
    det_cfg_apply(lowFirst,
                  "Gilka : struct.begin {bpatch}\n"
                  "   ShowArtifactRadius = 800.0\n"
                  "struct.end\n",
                  1);
    g = find(lowFirst, "Gilka");
    check(g && g->showRad == 800.0 && g->showPass == 1, "pass order: ModGameData overrides an earlier GameData value");
}

void staleCases()
{
    check(overlay_stale("0123456789abcdef", false), "stale: mods present and no pack_data hit warns");
    check(!overlay_stale("0123456789abcdef", true), "stale: pack_data hit does not warn");
    check(!overlay_stale("vanilla", false), "stale: no mod paks (vanilla) does not warn");
    check(!overlay_stale("vanilla", true), "stale: vanilla with a hit does not warn");
    check(!overlay_stale("", false), "stale: empty sig does not warn");
}

// Embedded tables the overlay must merge per key instead of replacing whole: a pack that ships one
// row of them must not drop every other row.
void schemaCases()
{
    auto is = [](const char *name, Mode mode, int keyCols, bool header) {
        const Schema s = schema_for(name);
        return s.mode == mode && s.key_cols == keyCols && s.has_header == header;
    };
    check(is("revive_dot.tsv", Mode::D1Eav, 0, true), "schema: revive_dot.tsv is a D1 EAV table");
    check(is("revive_immune.tsv", Mode::D1Eav, 0, true), "schema: revive_immune.tsv is a D1 EAV table");
    check(is("REVIVE_IMMUNE.TSV", Mode::D1Eav, 0, true), "schema: table names match case-insensitively");
    check(is("s2u_qspeaker.tsv", Mode::KeyedTsv, 2, true), "schema: s2u_qspeaker.tsv keys on (guid, quest)");
    check(is("s2u_qpick.tsv", Mode::FullReplace, 0, false), "schema: s2u_qpick.tsv stays full replace");
    check(is("s2u_lockbrk.tsv", Mode::KeyedTsv, 1, false), "schema: s2u_lockbrk.tsv stays a keyed loose override");
}
} // namespace

int main()
{
    schemaCases();
    parseCases();
    pathCases();
    precedenceCases();
    staleCases();
    std::printf("det_cfg parser: %d checks, %d failed\n", g_ok + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
