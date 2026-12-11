#pragma once
// Startup `~mods/*.pak` scan results that are not TSV overlays: the ItemPrototypes `.cfg` detector
// radius overrides merged in UE5 mount order. Declared here (not in s2x_int.h) so the items module
// and its offline tests can consume it without pulling the whole bridge state in.
#include "s2x_overlay_logic.h"
#include <vector>

namespace x0::in
{
// Detector `ShowArtifactRadius` / `DetectorWorkRadius` overrides from every non-NOLA `~mods` pak that
// ships `GameData/ItemPrototypes*.cfg`, merged in mount order (non-`_P` paks first, then `_P`,
// alphabetical within each class): one entry per detector SID, last writer wins per field.
// Thread-safe: the overlay snapshot is computed once under its own lock and copied out.
std::vector<x0::overlay::DetCfgOv> detector_cfg_overrides();
} // namespace x0::in
