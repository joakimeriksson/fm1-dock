#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Which modules are behind the firmware they come from, and can they be taken again by themselves.

  tools/modules_check.py                  a table: each module, its source, the version it was taken from, the newest
  tools/modules_check.py --try b3 fimba   take those again from their source's newest release (their take.py) and
                                          build them (tools/hbmod.py); a module that fails is put back as it was
  tools/modules_check.py --try-all        the same for every module that is behind

A module made from another firmware says where it came from on module.cfg's first line ("# B3 ORGAN: R-Jeb/setBfree-fm1
(v0.2, 7014954), ..."): its GitHub repository right after the name, and a version and / or a commit (a commit followed by
"(branch)" was taken from that branch). The newest is the highest version tag of that repository (git ls-remote, no
account needed), else its default branch's head. A module is behind when the newest tag is a higher version, or (only a
commit known) when its commit is neither the one under the newest tag nor the head. --try leaves alone a module with
uncommitted changes in its folder, and one whose take.py needs more than the source checkout. --try runs the module's take.py on a checkout of
the newest and builds it: "taken" (it built: review `git diff modules/<dir>`), or where it stopped (an edit of take.py
that no longer matches the new source, a build error), which a person then fixes in take.py.
"""
import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MODULES = ROOT / "modules"
# a GitHub owner/repo right after the module's name: "# NAME: owner/repo ..." (nothing else counts, e.g. a path)
REPO = re.compile(r"^#[^:]*:\s*([A-Za-z0-9-]+/[A-Za-z0-9_.-]+)(?=[\s,(]|$)")
BRANCH = re.compile(r"^\s*\(([A-Za-z][\w.-]*)\)")
VER = re.compile(r"\bv?(\d+(?:\.\d+){1,3})\b")
SHA = re.compile(r"\b([0-9a-f]{7,40})\b")


def vkey(v):
    return tuple(int(x) for x in re.findall(r"\d+", v))


def git(*args, cwd=None):
    return subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=True, timeout=300)


def source(mod):
    """(repo, version or None, commit or None, branch or None) from module.cfg's first line, or None (a module of
    fm1-dock's own, or one whose first line names no GitHub repository)"""
    cfg = mod / "module.cfg"
    if not cfg.exists() or not ((mod / "take.py").exists() or (mod / "take.mjs").exists()):
        return None
    line = cfg.read_text().splitlines()[0]
    m = REPO.match(line)
    if not m:
        return None
    rest = line[m.end():]
    v = VER.search(rest)
    sha = SHA.search(rest)
    br = BRANCH.match(rest[sha.end():]) if sha else None  # "e9b07b4 (next)": taken from that branch's head
    return m.group(1), (v.group(1) if v else None), (sha.group(1) if sha else None), (br.group(1) if br else None)


def newest(repo, branch=None):
    """(tag or None, version or None, the commit under that tag or None, the head commit or None): the repository's
    newest release, and the head of its default branch (or of the branch named)"""
    url = f"https://github.com/{repo}"
    commit = {}  # tag -> the commit it points at (an annotated tag's own line is the tag object; its ^{} line the commit)
    for l in git("ls-remote", "--tags", url).stdout.splitlines():
        sha, ref = l.split("\t")
        tag = ref[len("refs/tags/"):]
        if tag.endswith("^{}"):
            commit[tag[:-3]] = sha
        else:
            commit.setdefault(tag, sha)
    best = None
    for tag in commit:
        m = VER.fullmatch(tag.rsplit("/", 1)[-1]) or VER.search(tag)
        if m and (best is None or vkey(m.group(1)) > vkey(best[1])):
            best = (tag, m.group(1))
    head = git("ls-remote", url, f"refs/heads/{branch}" if branch else "HEAD").stdout.split()
    head = head[0] if head else None
    if best:
        return best[0], best[1], commit[best[0]], head
    return None, None, None, head


def status(mod):
    src = source(mod)
    if not src:
        return None
    repo, have_v, have_sha, branch = src
    tag, new_v, tag_sha, head = newest(repo, branch)
    if branch:  # taken from a branch's head: behind when that head has moved on
        tag = new_v = tag_sha = None
    if new_v and have_v:
        behind = vkey(new_v) > vkey(have_v)
    elif have_sha and (tag_sha or head):
        # only a commit recorded: up to date when it is the commit under the newest tag, or (no tags, or taken from a
        # branch) the head
        now = tag_sha or head
        behind = not now.startswith(have_sha) and not (head or "").startswith(have_sha)
    else:
        behind = None
    have = have_v or have_sha or "no version recorded"
    return {"dir": mod.name, "repo": repo, "have": have, "newest": new_v or (tag_sha or head or "?")[:7],
            "tag": tag, "branch": branch, "behind": behind}


def try_take(st):
    mod = MODULES / st["dir"]
    take = mod / "take.py"
    if not take.exists():
        return "no take.py (take.mjs: by hand)"
    if "sys.argv[2]" in take.read_text():
        return "skipped: its take.py needs more than the source checkout (see its docstring), so take it by hand"
    rel = str(mod.relative_to(ROOT))
    if git("status", "--porcelain", "--", rel, cwd=ROOT).stdout.strip():
        return f"skipped: {rel} has uncommitted changes; commit or stash them first (a failed take would put the folder back)"
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "src"
        args = ["clone", "-q", "--depth", "1", "--recurse-submodules", "--shallow-submodules"]
        if st["tag"]:
            args += ["--branch", st["tag"]]
        elif st.get("branch"):  # taken from a branch's head: clone that branch, not the default one
            args += ["--branch", st["branch"]]
        if git(*args, f"https://github.com/{st['repo']}", str(src)).returncode:
            return "its source couldn't be fetched"
        p = subprocess.run([sys.executable, str(take), str(src)], cwd=ROOT, capture_output=True, text=True)
        if p.returncode:
            err = [l for l in (p.stderr or p.stdout).strip().splitlines() if l.strip()]
            put_back(mod)
            return "take.py stopped: " + (err[-1][:200] if err else f"exit {p.returncode}")
        b = subprocess.run([sys.executable, "tools/hbmod.py", f"modules/{st['dir']}"], cwd=ROOT, capture_output=True, text=True)
        if b.returncode:
            err = [l for l in (b.stderr + b.stdout).splitlines() if "error" in l.lower()][:3]
            put_back(mod)
            return "taken, but it doesn't build: " + (" | ".join(err)[:300] or f"exit {b.returncode}")
    return "taken and built: review git diff modules/" + st["dir"]


def put_back(mod):
    git("checkout", "--", str(mod.relative_to(ROOT)), cwd=ROOT)
    git("clean", "-qfd", "--", str(mod.relative_to(ROOT)), cwd=ROOT)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--try", dest="try_", nargs="+", metavar="DIR", help="take these again from their newest")
    ap.add_argument("--try-all", action="store_true", help="take every module that is behind again")
    a = ap.parse_args()
    rows = [s for s in (status(m) for m in sorted(p for p in MODULES.iterdir() if p.is_dir())) if s]
    print(f"{'module':<12} {'source':<34} {'taken from':<20} {'newest':<12} behind")
    for s in rows:
        b = {True: "YES", False: "no", None: "?"}[s["behind"]]
        print(f"{s['dir']:<12} {s['repo']:<34} {s['have']:<20} {s['newest']:<12} {b}")
    want = set(a.try_ or [])
    if a.try_all:
        want |= {s["dir"] for s in rows if s["behind"]}
    for s in rows:
        if s["dir"] in want:
            print(f"\n{s['dir']}: {try_take(s)}", flush=True)


if __name__ == "__main__":
    main()
