import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(os.path.dirname(os.path.dirname(HERE)), "src")

THREADS = {
    "dllmain.cpp": "buildchk message box, detached, never touches mod state",
    "nola_watchdog.h": "hang watchdog thread, stopped & joined by Watchdog::stop in s2x_lua.cpp x0::hot::on_shutdown",
    "s2m_menu.cpp": "detached one-shot menu workers, run to their end in the old image",
    "s2m_save_x0.cpp": "PTP_WORK save scan worker, drained & closed by shutdownAsync in x0::hot::on_shutdown",
    "s2m_session_x0.cpp": "shared_ptr<ManifestState> + cooperative stopReq + bounded join/detach in x0::hot::on_shutdown",
    "s2m_vault.cpp": "cloud/vault PTP_WORK worker, drained & closed by cloud_shutdown_worker in x0::hot::on_shutdown",
    "s2r_net_bridge.cpp": "relay thread, joined by s2r::x0_stop in hot::shutdown_all",
    "s2r_steam.cpp": "Steam link thread, stopped by s2r::steam_stop_exit in hot::shutdown_all",
    "s2x_fr.cpp": "flight-recorder IO worker, stopped & joined by stop_io_worker in s2x_fr.cpp x0::hot::on_shutdown",
    "s2x_log_sink.h": "async session log file + UE4SS Output::send worker, drained, stopped & joined by stop_ue4ss_log_sink in x0::hot::on_shutdown",
}

# Worker threads that are stopped and joined by an x0::hot::on_shutdown in their own file. The file must
# still contain both, so deleting the stop path fails the check.
SELF_JOINED = {
    "s2m_lshold.cpp": "world splice worker, joined by its x0::hot::on_shutdown",
    "s2n_join.cpp": "join world worker, stopped & joined by s2n_join_shutdown in x0::hot::on_shutdown",
}

PATCHES = {
    "s2r_steam.cpp": "Steam interface vtable slot swap, restored by restore_slot in s2r::steam_stop_exit()",
}

# Patch sites in these files are checked one by one: the top-level function holding each
# VirtualProtect/WriteProcessMemory call must also register an x0::hot::on_shutdown restore.
SITE_CHECKED = ("s2n_nat_hooks.cpp",)

# Detours in s2n_nat_hooks.cpp that do not test a ShuttingDown flag, each with why that is safe. A detour is
# either gated (its body loads a *ShuttingDown flag) or listed here, so adding one forces that decision.
UNGATED_DETOURS = {
    "fo_detour": "timed FindObject pass-through, counters only",
    "gs_detour": "reads the gait record and overrides the return from the copy table, counters only",
    "lu_detour": "SEH-guarded locomotion override of a live copy, no queued state",
    "wp_wrap_detour": "weapon-use block decision, counter only",
    "wp_impl_detour": "weapon-use block decision, counter only",
    "iv_detour": "inventory null guard, counters only",
    "mp_detour": "montage null guard on the game thread, counters only",
    "ma_detour": "make-attack skip decision on the game thread, thread-local cursor",
    "im_detour": "inventory-manager override from static atomic tables, SEH-guarded write",
    "st_detour": "stance override from static atomic tables, no writes",
    "th_detour": "throw-source override from static atomic tables, SEH-guarded write",
    "ho_detour": "skip decision on the game thread, counter only",
    "gen_pick_detour": "one-shot id override, SEH-guarded write",
}

fails = 0


def check(ok, what):
    global fails
    print("{} {}".format("PASS" if ok else "FAIL", what))
    if not ok:
        fails += 1


def files():
    for f in sorted(os.listdir(SRC)):
        if f.endswith((".cpp", ".h", ".inc")):
            with open(os.path.join(SRC, f), encoding="utf-8", errors="replace") as h:
                src = h.read()
            yield (f, src)


def line(t, i):
    return t.count("\n", 0, i) + 1


def strip_comments(t):
    """t with comment text blanked; length and newlines are kept so offsets stay valid."""
    out = list(t)
    i, n = 0, len(t)
    while i < n:
        c = t[i]
        nxt = t[i + 1 : i + 2]
        if c == "/" and nxt == "/":
            j = t.find("\n", i)
            j = n if j < 0 else j
            for k in range(i, j):
                out[k] = " "
            i = j
        elif c == "/" and nxt == "*":
            j = t.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k in range(i, j):
                if t[k] != "\n":
                    out[k] = " "
            i = j
        elif c in "\"'":
            i += 1
            while i < n and t[i] != c and t[i] != "\n":
                i += 2 if t[i] == "\\" else 1
            i += 1
        else:
            i += 1
    return "".join(out)


def top_level_block(t, i):
    """The column-0 `}`-closed block around offset i (clang-format layout)."""
    a = t.rfind("\n}\n", 0, i)
    b = t.find("\n}\n", i)
    return t[0 if a < 0 else a + 3 : len(t) if b < 0 else b + 3]


GATE = r"\b\w*ShuttingDown\s*\.\s*load\s*\("


def is_gated(body):
    """True when the body loads a *ShuttingDown flag in code (a comment does not count)."""
    return re.search(GATE, strip_comments(body)) is not None


def uncovered_sites(t):
    """Lines of VirtualProtect/WriteProcessMemory calls whose function has no on_shutdown."""
    c = strip_comments(t)
    return [
        line(c, m.start())
        for m in re.finditer(r"\b(VirtualProtect(Ex)?|WriteProcessMemory)\s*\(", c)
        if "x0::hot::on_shutdown(" not in top_level_block(c, m.start())
    ]


def self_joined_ok(t):
    c = strip_comments(t)
    return "x0::hot::on_shutdown(" in c and ".join()" in c


def ungated_detours(t, allow):
    return sorted(
        n
        for n, body in detour_defs(t).items()
        if body is not None and not is_gated(body) and n not in allow
    )


def detour_defs(t):
    """Names handed to x0::hot::Detour / bul_hook mapped to their function bodies."""
    t = strip_comments(t)
    names = set(
        re.findall(r"new\s+x0::hot::Detour\s*\([^;,]*,\s*\(uint64_t\)\s*&\s*(\w+)", t)
    )
    names |= set(re.findall(r"bul_hook\s*\([^;]*?\(void\s*\*\)\s*&\s*(\w+)", t))
    out = {}
    for n in sorted(names):
        m = re.search(r"^[^\s#/}][^;\n]*?\b" + n + r"\s*\([^;{]*\)\s*\n\{", t, re.M)
        out[n] = t[m.start() : t.find("\n}\n", m.start())] if m else None
    return out


def on_shutdown_regions(t):
    for m in re.finditer(r"x0::hot::on_shutdown\s*\(", t):
        i = m.end()
        depth = 1
        n = len(t)
        while i < n and depth > 0:
            ch = t[i]
            if ch == "/" and i + 1 < n and t[i + 1] == "/":
                nl = t.find("\n", i + 2)
                i = n if nl == -1 else nl + 1
                continue
            if ch == "/" and i + 1 < n and t[i + 1] == "*":
                end = t.find("*/", i + 2)
                i = n if end == -1 else end + 2
                continue
            if ch in ('"', "'"):
                q = ch
                i += 1
                while i < n:
                    if t[i] == "\\":
                        i += 2
                        continue
                    if t[i] == q:
                        i += 1
                        break
                    i += 1
                continue
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            i += 1
        yield m.start(), t[m.start() : i]


raw_det, raw_cb, raw_hook, raw_unhook, thr, vp, uncovered, jthreads = (
    [],
    [],
    [],
    [],
    {},
    {},
    {},
    [],
)
for f, t in files():
    if re.search(r"\bstd::jthread\b", t):
        jthreads.append(f)
    if f in ("s2x_hot.cpp", "s2x_hot.h", "s2x_hot_reg.h"):
        continue
    for m in re.finditer(r"new\s+PLH::\w+Detour\s*\(", t):
        raw_det.append(f"{f}:{line(t, m.start())}")
    for m in re.finditer(r"Hook::Register\w+Callback\s*\(", t):
        if "x0::hot::cb(" not in t[max(0, m.start() - 40) : m.start()]:
            raw_cb.append(f"{f}:{line(t, m.start())}")
    for m in re.finditer(r"(?<![A-Za-z0-9_])RegisterHook\s*\(", t):
        if "x0::hot::ufn(" not in t[max(0, m.start() - 60) : m.start()]:
            raw_hook.append(f"{f}:{line(t, m.start())}")
    for reg_start, reg_text in on_shutdown_regions(t):
        for m in re.finditer(r"->unHook\s*\(", reg_text):
            raw_unhook.append(f"{f}:{line(t, reg_start + m.start())}")
    site_pos = [
        m.start()
        for m in re.finditer(r"\b(VirtualProtect(Ex)?|WriteProcessMemory)\s*\(", t)
    ]
    sites = [line(t, p) for p in site_pos]
    if sites:
        vp[f] = sites
        offs = [line(t, m.start()) for m in re.finditer(r"x0::hot::on_shutdown\(", t)]
        for ln in sites:
            if f not in SITE_CHECKED and not any(abs(o - ln) <= 15 for o in offs):
                uncovered.setdefault(f, []).append(ln)
        if f in SITE_CHECKED and uncovered_sites(t):
            uncovered.setdefault(f, []).extend(uncovered_sites(t))
    n = len(
        re.findall(
            r"std::thread(?:\s+[A-Za-z_][A-Za-z0-9_]*)?\s*[({\[]|"
            r"CreateThread\s*\(|_beginthreadex\s*\(|"
            r"CreateThreadpool(?:Work|Timer|Wait|Io)\s*\(|SubmitThreadpoolWork\s*\(|"
            r"QueueUserWorkItem\s*\(|TrySubmitThreadpoolCallback\s*\(|std::async\s*\(",
            t,
        )
    )
    if n:
        thr[f] = n

check(
    not raw_det,
    f"every PolyHook detour is a tracked x0::hot::Detour (unhooked on reload) {raw_det}",
)
check(
    not raw_unhook,
    f"zero direct ->unHook() inside x0::hot::on_shutdown (must use unhook_safe/unHookHot) {raw_unhook}",
)
check(
    not raw_cb,
    f"every UE4SS Hook::Register*Callback id goes through x0::hot::cb (unregistered on reload) {raw_cb}",
)
check(
    not raw_hook,
    f"every RegisterHook (qualified or bare) goes through x0::hot::ufn (unregistered on reload) {raw_hook}",
)
src_text = dict(files())
bad_vp = sorted(
    "{}:{}".format(f, ",".join(map(str, l)))
    for f, l in uncovered.items()
    if f not in PATCHES
)
check(
    not bad_vp,
    f"every raw VirtualProtect/WriteProcessMemory (code or vtable write) call site has x0::hot::on_shutdown within 15 lines or its file is listed (new: {bad_vp})",
)
for f in sorted(vp):
    how = PATCHES.get(f) or (
        "restored by x0::hot::on_shutdown" if f not in uncovered else "UNKNOWN"
    )
    print(f"  patch site {f} x{len(vp[f])}: {how}")
unknown = sorted(set(thr) - set(THREADS) - set(SELF_JOINED))
check(
    not unknown,
    f"every thread site has a known stop path on reload (new: {unknown})",
)
unjoined = sorted(
    f for f in SELF_JOINED if f in thr and not self_joined_ok(src_text[f])
)
check(
    not unjoined,
    f"self-joined thread files keep an on_shutdown with a join (missing: {unjoined})",
)
nat_hooks = src_text["s2n_nat_hooks.cpp"]
defs = detour_defs(nat_hooks)
missing = sorted(n for n, body in defs.items() if body is None)
check(
    bool(defs) and not missing,
    f"every s2n_nat_hooks.cpp detour has a locatable definition (missing: {missing})",
)
ungated = ungated_detours(nat_hooks, UNGATED_DETOURS)
check(
    not ungated,
    f"every s2n_nat_hooks.cpp detour tests a shutdown flag or is listed in UNGATED_DETOURS (new: {ungated})",
)
gated_listed = sorted(
    n for n in UNGATED_DETOURS if n in defs and defs[n] and is_gated(defs[n])
)
check(
    not gated_listed,
    f"UNGATED_DETOURS lists only detours without a shutdown gate (gated now: {gated_listed})",
)
stale = sorted(n for n in UNGATED_DETOURS if n not in defs)
check(not stale, f"UNGATED_DETOURS has no stale entries (stale: {stale})")
for n in sorted(defs):
    if defs[n] and is_gated(defs[n]):
        print(f"  detour {n}: shutdown-gated")
    elif n in UNGATED_DETOURS:
        print(f"  detour {n}: {UNGATED_DETOURS[n]}")
FIXTURE = """
namespace n
{
uint64_t gated_detour(uint8_t *x)
{
    if (g_xShuttingDown.load(std::memory_order_acquire))
        return 0;
    return 1;
}
void commented_detour(void *p)
{
    // g_xShuttingDown.load(std::memory_order_acquire) belongs here
    use(p);
}
void bare_detour(void *p)
{
    use(p);
}
void listed_detour(void *p)
{
    use(p);
}
auto install() -> void
{
    new x0::hot::Detour((uint64_t)a, (uint64_t)&gated_detour, &t1);
    new x0::hot::Detour((uint64_t)b, (uint64_t)&commented_detour, &t2);
    new x0::hot::Detour((uint64_t)c, (uint64_t)&bare_detour, &t3);
    new x0::hot::Detour((uint64_t)d, (uint64_t)&listed_detour, &t4);
}
}
"""
check(
    ungated_detours(FIXTURE, {"listed_detour": "x"})
    == ["bare_detour", "commented_detour"],
    "fixture: the detour gate flags an ungated detour and a flag named only in a comment",
)
check(
    ungated_detours(FIXTURE, {})
    == ["bare_detour", "commented_detour", "listed_detour"],
    "fixture: an unlisted ungated detour is flagged",
)
check(
    not self_joined_ok("// x0::hot::on_shutdown([] { t.join(); });\nvoid f() {}\n")
    and not self_joined_ok("x0::hot::on_shutdown([] { stop(); });\n")
    and self_joined_ok("x0::hot::on_shutdown([] { t.join(); });\n"),
    "fixture: the self-joined check needs a join and an on_shutdown in code",
)
check(
    uncovered_sites(
        "void a()\n{\n    // x0::hot::on_shutdown(restore);\n    VirtualProtect(p, 1, 0, &o);\n}\n"
        "void b()\n{\n    VirtualProtect(p, 1, 0, &o);\n    x0::hot::on_shutdown(restore);\n}\n"
    )
    == [4],
    "fixture: a patch site needs an on_shutdown in its own function, not in a comment",
)
check(
    not jthreads,
    f"zero std::jthread in src/ (Loader Lock deadlock hazard) {jthreads}",
)
for f in sorted(thr):
    how = THREADS.get(f) or SELF_JOINED.get(f, "UNKNOWN")
    print(f"  thread site {f} x{thr[f]}: {how}")
with open(os.path.join(SRC, "s2x_hot.cpp"), encoding="utf-8") as f:
    hot = f.read()
for need in (
    "s2m_items_hot_flush()",
    "s2m_quest_hot_flush()",
    "s2r::x0_stop()",
    "s2r::steam_stop_exit()",
    "s2m_downview_unload()",
    "UnregisterCallback",
    "UnregisterHook",
    "unhook_safe()",
):
    check(need in hot, f"hot::shutdown_all calls {need}")
with open(os.path.join(SRC, "s2x_hot_logic.h"), encoding="utf-8") as f:
    hl = f.read()
check("bool on = false;" in hl, "hotreload defaults off (opt-in via flags.txt)")
print("{} hot reload coverage: {} failures".format("FAIL" if fails else "PASS", fails))
sys.exit(1 if fails else 0)
