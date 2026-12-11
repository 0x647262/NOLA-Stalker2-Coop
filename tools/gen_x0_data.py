import argparse
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "data")
SRC = os.path.join(ROOT, "src")
RUNTIME = "nola_runtime.tsv"
RUNTIME_COLS = ("kind", "name", "class", "where", "rows", "marker", "note")


def rc_name(fn):
    return re.sub(r"[^A-Z0-9]", "_", fn.upper())


def runtime_rows(data_dir):
    with open(os.path.join(data_dir, RUNTIME), encoding="utf-8", newline="") as f:
        lines = f.read().split("\n")
    head = lines[0].rstrip("\r").split("\t")
    rows = [
        dict(zip(head, l.rstrip("\r").split("\t") + [""] * len(head), strict=False))
        for l in lines[1:]
        if l.strip()
    ]
    return head, rows


def validate_and_render(data_dir=DATA, rc_out=None):
    data_dir = os.path.abspath(data_dir)
    rc_out = os.path.abspath(rc_out or os.path.join(SRC, "s2x_data.rc"))
    head, rows = runtime_rows(data_dir)
    if tuple(head) != RUNTIME_COLS:
        raise SystemExit(f"{RUNTIME} columns {head}, expected {RUNTIME_COLS}")
    seen = set()
    bad = []
    for r in rows:
        r["rows"] = ""
        if r["kind"] not in ("file", "flag") or r["class"] not in ("a", "b", "c"):
            bad.append("{} {}: kind/class".format(r["kind"], r["name"]))
        if (r["kind"], r["name"]) in seen:
            bad.append("duplicate row {} {}".format(r["kind"], r["name"]))
        seen.add((r["kind"], r["name"]))
        if r["kind"] == "file" and r["class"] == "a":
            src = os.path.join(data_dir, r["name"])
            if not os.path.isfile(src):
                bad.append("class a table {} is not in {}".format(r["name"], data_dir))
    if bad:
        raise SystemExit("; ".join(bad))
    emb = sorted(r["name"] for r in rows if r["kind"] == "file" and r["class"] == "a")
    rc_dir = os.path.dirname(rc_out)
    rc_lines = []
    for t in emb:
        abs_t = os.path.join(data_dir, t)
        try:
            rel = os.path.relpath(abs_t, rc_dir)
        except ValueError:
            rel = abs_t
        rel_rc = rel.replace("/", "\\").replace("\\", "\\\\")
        rc_lines.append(f'{rc_name(t)} RCDATA "{rel_rc}"\n')
    return data_dir, rc_out, head, rows, emb, "".join(rc_lines)


def write_rc(data_dir=DATA, rc_out=None, check=False):
    data_dir, rc_out, head, rows, emb, expected_rc = validate_and_render(
        data_dir, rc_out
    )
    if check:
        if not os.path.isfile(rc_out):
            raise SystemExit(f"missing rc file: {rc_out}")
        with open(rc_out, encoding="ascii", newline="") as f:
            actual_rc = f.read().replace("\r\n", "\n")
        if actual_rc != expected_rc:
            raise SystemExit(
                f"{rc_out} is out of date with {RUNTIME} (rerun tools/gen_x0_data.py)"
            )
        print(
            f"PASS gen_x0_data --check: {len(rows)} runtime rows, {len(emb)} class-a entries match {os.path.basename(rc_out)}"
        )
        return
    with open(
        os.path.join(data_dir, RUNTIME), "w", encoding="utf-8", newline="\n"
    ) as f:
        f.write("\t".join(head) + "\n")
        f.writelines("\t".join(r[c] for c in head) + "\n" for r in rows)
    rc_dir = os.path.dirname(rc_out)
    os.makedirs(rc_dir, exist_ok=True)
    with open(rc_out, "w", encoding="ascii", newline="\n") as f:
        f.write(expected_rc)
    for t in emb:
        print(t, rc_name(t))


def main():
    ap = argparse.ArgumentParser(
        description="Validate nola_runtime.tsv and generate s2x_data.rc."
    )
    ap.add_argument(
        "--rc", action="store_true", help="Accepted for backward compatibility"
    )
    ap.add_argument(
        "--check",
        action="store_true",
        help="Validate nola_runtime.tsv and verify s2x_data.rc matches without writing",
    )
    ap.add_argument(
        "--data-dir",
        default=DATA,
        help="Directory containing nola_runtime.tsv and class-a tables",
    )
    ap.add_argument(
        "--rc-out",
        default=os.path.join(SRC, "s2x_data.rc"),
        help="Output path for s2x_data.rc",
    )
    a = ap.parse_args()
    write_rc(a.data_dir, a.rc_out, check=a.check)


if __name__ == "__main__":
    main()
