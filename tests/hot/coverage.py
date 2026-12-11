import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(os.path.dirname(os.path.dirname(HERE)), "src")

THREADS = {
    "dllmain.cpp": "buildchk message box, detached, never touches mod state",
    "nola_watchdog.h": "hang watchdog thread, stopped & joined by Watchdog::stop in s2x_lua.cpp x0::hot::on_shutdown",
    "s2m_lshold.cpp": "detached one-shot world splice worker, runs to its end in the old image (old images stay mapped)",
    "s2m_menu.cpp": "detached one-shot menu workers, run to their end in the old image",
    "s2m_save_x0.cpp": "PTP_WORK save scan worker, drained & closed by shutdownAsync in x0::hot::on_shutdown",
    "s2m_session_x0.cpp": "shared_ptr<ManifestState> + cooperative stopReq + bounded join/detach in x0::hot::on_shutdown",
    "s2m_vault.cpp": "cloud/vault PTP_WORK worker, drained & closed by cloud_shutdown_worker in x0::hot::on_shutdown",
    "s2n_join.cpp": "detached one-shot join world worker, runs to its end in the old image",
    "s2r_net_bridge.cpp": "relay thread, joined by s2r::x0_stop in hot::shutdown_all",
    "s2r_steam.cpp": "Steam link thread, stopped by s2r::steam_stop_exit in hot::shutdown_all",
    "s2x_fr.cpp": "flight-recorder IO worker, stopped & joined by stop_io_worker in s2x_fr.cpp x0::hot::on_shutdown",
    "s2x_log_sink.h": "async session log file + UE4SS Output::send worker, drained, stopped & joined by stop_ue4ss_log_sink in x0::hot::on_shutdown",
}

PATCHES = {
    "s2n_nat_hooks.cpp": "aggrop stub patches restored by x0::hot::on_shutdown via restore_one",
    "s2r_steam.cpp": "Steam interface vtable slot swap, restored by restore_slot in s2r::steam_stop_exit()",
}

fails = 0


def check(ok, what):
    global fails
    print("%s %s" % ("PASS" if ok else "FAIL", what))
    if not ok:
        fails += 1


def files():
    for f in sorted(os.listdir(SRC)):
        if f.endswith((".cpp", ".h", ".inc")):
            yield (
                f,
                open(os.path.join(SRC, f), encoding="utf-8", errors="replace").read(),
            )


def line(t, i):
    return t.count("\n", 0, i) + 1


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
        raw_det.append("%s:%d" % (f, line(t, m.start())))
    for m in re.finditer(r"Hook::Register\w+Callback\s*\(", t):
        if "x0::hot::cb(" not in t[max(0, m.start() - 40) : m.start()]:
            raw_cb.append("%s:%d" % (f, line(t, m.start())))
    for m in re.finditer(r"(?<![A-Za-z0-9_])RegisterHook\s*\(", t):
        if "x0::hot::ufn(" not in t[max(0, m.start() - 60) : m.start()]:
            raw_hook.append("%s:%d" % (f, line(t, m.start())))
    for reg_start, reg_text in on_shutdown_regions(t):
        for m in re.finditer(r"->unHook\s*\(", reg_text):
            raw_unhook.append("%s:%d" % (f, line(t, reg_start + m.start())))
    sites = [
        line(t, m.start())
        for m in re.finditer(r"\b(VirtualProtect(Ex)?|WriteProcessMemory)\s*\(", t)
    ]
    if sites:
        vp[f] = sites
        offs = [line(t, m.start()) for m in re.finditer(r"x0::hot::on_shutdown\(", t)]
        for ln in sites:
            if not any(abs(o - ln) <= 15 for o in offs):
                uncovered.setdefault(f, []).append(ln)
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
    "every PolyHook detour is a tracked x0::hot::Detour (unhooked on reload) %s"
    % raw_det,
)
check(
    not raw_unhook,
    "zero direct ->unHook() inside x0::hot::on_shutdown (must use unhook_safe/unHookHot) %s"
    % raw_unhook,
)
check(
    not raw_cb,
    "every UE4SS Hook::Register*Callback id goes through x0::hot::cb (unregistered on reload) %s"
    % raw_cb,
)
check(
    not raw_hook,
    "every RegisterHook (qualified or bare) goes through x0::hot::ufn (unregistered on reload) %s"
    % raw_hook,
)
src_text = dict(files())
bad_vp = sorted(
    "%s:%s" % (f, ",".join(map(str, l)))
    for f, l in uncovered.items()
    if f not in PATCHES
)
check(
    not bad_vp,
    "every raw VirtualProtect/WriteProcessMemory (code or vtable write) call site has x0::hot::on_shutdown within 15 lines or its file is listed (new: %s)"
    % bad_vp,
)
for f in sorted(vp):
    how = PATCHES.get(f) or (
        "restored by x0::hot::on_shutdown" if f not in uncovered else "UNKNOWN"
    )
    print("  patch site %s x%d: %s" % (f, len(vp[f]), how))
unknown = sorted(set(thr) - set(THREADS))
check(
    not unknown, "every thread site has a known stop path on reload (new: %s)" % unknown
)
check(
    not jthreads,
    "zero std::jthread in src/ (Loader Lock deadlock hazard) %s" % jthreads,
)
for f in sorted(thr):
    print("  thread site %s x%d: %s" % (f, thr[f], THREADS.get(f, "UNKNOWN")))
hot = open(os.path.join(SRC, "s2x_hot.cpp"), encoding="utf-8").read()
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
    check(need in hot, "hot::shutdown_all calls %s" % need)
hl = open(os.path.join(SRC, "s2x_hot_logic.h"), encoding="utf-8").read()
check("bool on = false;" in hl, "hotreload defaults off (opt-in via flags.txt)")
print("%s hot reload coverage: %d failures" % ("FAIL" if fails else "PASS", fails))
sys.exit(1 if fails else 0)
