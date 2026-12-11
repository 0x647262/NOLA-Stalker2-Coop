import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(REPO, "cppbuild", "Output", "NolaNative", "NolaNative.vcxproj")
CONFIG = "Game__Shipping__Win64"
OUT = os.path.join(HERE, "out")


def tag(block, name):
    m = re.search(rf"<{name}>(.*?)</{name}>", block, re.DOTALL)
    return m.group(1).strip() if m else ""


def main():
    if not os.path.exists(PROJ):
        print(f"missing {PROJ}: build the worktree first (tools/wt.ps1 build)")
        return 2
    with open(PROJ, encoding="utf-8") as f:
        text = f.read()
    group = None
    for m in re.finditer(
        rf'<ItemDefinitionGroup Condition="[^"]*{CONFIG}\|x64\'?"[^>]*>(.*?)</ItemDefinitionGroup>',
        text,
        re.DOTALL,
    ):
        group = m.group(1)
    if group is None:
        for m in re.finditer(
            r'<ItemDefinitionGroup Condition="([^"]*)">(.*?)</ItemDefinitionGroup>',
            text,
            re.DOTALL,
        ):
            if CONFIG in m.group(1):
                group = m.group(2)
    if group is None:
        print(f"no {CONFIG} group in {PROJ}")
        return 2
    cl = re.search(r"<ClCompile>(.*?)</ClCompile>", group, re.DOTALL).group(1)
    ln = re.search(r"<Link>(.*?)</Link>", group, re.DOTALL).group(1)
    defs = [
        d
        for d in tag(cl, "PreprocessorDefinitions").split(";")
        if d and not d.startswith("%(") and d != "S2X_FR"
    ]
    incs = [
        i
        for i in tag(cl, "AdditionalIncludeDirectories").split(";")
        if i and not i.startswith("%(")
    ]
    opts = tag(cl, "AdditionalOptions").replace("%(AdditionalOptions)", "").strip()
    os.makedirs(OUT, exist_ok=True)
    rsp = []
    for d in defs:
        rsp.append(
            '/D"{}"'.format(d.replace('\\"', '"').replace('"', '\\"'))
            if '"' in d
            else f"/D{d}"
        )
    for i in incs:
        rsp.append('/I"{}"'.format(i.rstrip(chr(92) + ".")))
    rsp += [
        "/I" + chr(34) + x + chr(34)
        for x in re.findall(r"/external:I\s+\"([^\"]+)\"", opts)
    ]
    rsp.append(re.sub(r"/external:I\s+\"[^\"]+\"", "", opts))
    rsp += [
        "/utf-8",
        "/std:c++latest",
        "/EHsc",
        "/MD",
        "/O1",
        "/bigobj",
        "/W1",
        "/nologo",
        "/wd4005",
        "/wd4251",
        "/wd4068",
        "/wd4201",
        "/wd4244",
        "/wd4267",
        "/wd4996",
    ]
    with open(os.path.join(OUT, "cl.rsp"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(rsp) + "\n")
    libdir = os.path.join(REPO, "cppbuild", "Output", CONFIG, "lib")
    libs = []
    for dep in tag(ln, "AdditionalDependencies").split(";"):
        dep = dep.strip()
        if not dep or dep.startswith("%("):
            continue
        base = os.path.basename(dep.replace("\\", "/"))
        if dep.lower().startswith("..\\"):
            libs.append(os.path.join(libdir, base))
        else:
            libs.append(base)
    seen = []
    for l in libs:
        if l not in seen:
            seen.append(l)
    with open(os.path.join(OUT, "link.rsp"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(f'"{l}"' if os.sep in l else l for l in seen) + "\n")
    print(f"rsp ok: {len(defs)} defines, {len(incs)} includes, {len(seen)} libs")
    return 0


if __name__ == "__main__":
    sys.exit(main())
