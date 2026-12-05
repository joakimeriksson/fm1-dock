#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The module factory's dispatcher: finds work on GitHub, runs the agent for it (headless Claude Code on this Mac),
and does what comes out. The agents never talk to GitHub: this script reads the issues and pull requests, posts the
comments, pushes branches (only ever agent/*), opens draft pull requests and sets the labels (agents/README.md).

  tools/factory.py plan                      what a tick would do now, and why; runs nothing
  tools/factory.py tick [--dry-run]          one round: at most one item per role (launchd runs this)
  tools/factory.py run ROLE N [--dry-run]    one role on issue / pull request N now (triage, builder, fixer, reviewer)
  tools/factory.py run builder 0 --spec F --dry-run    the builder on a local spec, never pushed (a trial)
  tools/factory.py labels                    create the factory's labels on the repository
  tools/factory.py ledger                    the runs so far, and what they cost
  --base BRANCH   what the agents' worktrees start from (default main)
  --dry-run       run the agent, then print what would be posted or pushed instead of doing it

State is on GitHub (labels, marked comments): any Mac with this script and `gh` signed in can pick work up. Local
state is ~/.fm1-factory: the factory's own clone (repo/), one worktree per job (wt/), the ledger (ledger.jsonl), a lock.

Limits: one builder at a time and at most MAX_OPEN agent pull requests; FIX_TRIES fixer runs per pull request,
then needs-human; each run capped at its role's BUDGET_USD. The builder starts only when the maintainer (the
signed-in gh user, or FACTORY_MAINTAINER) added agent-ready: the label's event is checked, not just its presence."""
import argparse
import datetime
import fcntl
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
HOME = Path(os.environ.get("FACTORY_HOME", Path.home() / ".fm1-factory"))
REPO = os.environ.get("FACTORY_REPO", "joakimeriksson/fm1-dock")
MAX_OPEN = 2
FIX_TRIES = 2
BUDGET_USD = {"triage": 2.0, "reviewer": 3.0, "builder": 25.0, "fixer": 8.0}
MODEL = os.environ.get("FACTORY_MODEL", "")             # empty: Claude Code's default
SPEC_MARK = "<!-- factory:spec -->"
REVIEW_MARK = "<!-- factory:review sha={} -->"
LABELS = {
    "module-request": ("1d76db", "a request for a new module: the triage agent drafts its spec"),
    "triaged": ("c5def5", "the triage agent posted a draft spec"),
    "agent-ready": ("0e8a16", "the maintainer approved the spec: the builder agent may start"),
    "agent-building": ("fbca04", "the builder agent has a pull request open for it"),
    "fix-1": ("f9d0c4", "the fixer agent ran once"),
    "fix-2": ("f9d0c4", "the fixer agent ran twice"),
    "needs-human": ("b60205", "the agents stopped: the maintainer decides"),
}

READ = ["Read", "Grep", "Glob"]
BUILD = READ + ["Edit", "Write", "Bash(tools/check_module.py:*)", "Bash(python3 tools/check_module.py:*)",
                "Bash(tools/hbsim.py:*)", "Bash(python3 tools/hbsim.py:*)", "Bash(python3 tools/hbmod.py:*)",
                "Bash(git add:*)", "Bash(git commit:*)", "Bash(git status:*)", "Bash(git diff:*)", "Bash(git log:*)",
                "Bash(ls:*)", "Bash(tail:*)", "Bash(head:*)", "Bash(wc:*)"]
TOOLS = {"triage": READ, "reviewer": READ, "builder": BUILD, "fixer": BUILD}


# ---- GitHub and git

def sh(*cmd, cwd=None, check=True, env=None):
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, capture_output=True, text=True, env=env)
    if check and r.returncode:
        raise SystemExit(f"factory: {' '.join(map(str, cmd))[:200]}: {(r.stderr or r.stdout).strip()[-500:]}")
    return r.stdout


def gh(*args, check=True):
    return sh("gh", *args, check=check)


def ghj(*args):
    out = gh(*args)
    return json.loads(out) if out.strip() else None


def maintainer():
    return os.environ.get("FACTORY_MAINTAINER") or gh("api", "user", "-q", ".login").strip()


def clone():
    """the factory's own clone, fetched"""
    repo = HOME / "repo"
    if not (repo / ".git").exists():
        HOME.mkdir(parents=True, exist_ok=True)
        sh("git", "clone", "-q", f"https://github.com/{REPO}.git", repo)
    sh("git", "fetch", "-q", "--prune", "origin", cwd=repo)
    return repo


def worktree(name, start, branch=None, new_branch=False):
    """a fresh worktree wt/NAME at origin/START (new_branch: on a new local branch BRANCH)"""
    repo = clone()
    wt = HOME / "wt" / name
    if wt.exists():
        sh("git", "worktree", "remove", "--force", wt, cwd=repo, check=False)
        shutil.rmtree(wt, ignore_errors=True)
    sh("git", "worktree", "prune", cwd=repo)
    wt.parent.mkdir(parents=True, exist_ok=True)
    if new_branch:
        sh("git", "worktree", "add", "-q", "-B", branch, wt, f"origin/{start}", cwd=repo)
    else:
        sh("git", "worktree", "add", "-q", "--detach", wt, f"origin/{start}", cwd=repo)
        if branch:
            sh("git", "checkout", "-q", "-B", branch, cwd=wt)
    return wt


def issue(n):
    return ghj("issue", "view", str(n), "-R", REPO, "--json", "number,title,body,labels,comments,state,author")


def pr(n):
    return ghj("pr", "view", str(n), "-R", REPO, "--json",
               "number,title,body,labels,headRefName,headRefOid,files,comments,isDraft,state,author")


def labels_of(item):
    return {l["name"] for l in item.get("labels", [])}


def label(kind, n, add=(), remove=(), dry=False):
    args = [kind, "edit", str(n), "-R", REPO, *[x for a in add for x in ("--add-label", a)],
            *[x for r in remove for x in ("--remove-label", r)]]
    if dry:
        print(f"  (dry run) gh {' '.join(args)}")
    else:
        gh(*args)


def comment(kind, n, body, dry=False):
    if dry:
        print(f"  (dry run) comment on {kind} #{n}:\n" + "\n".join("    | " + ln for ln in body.splitlines()))
    else:
        gh(kind, "comment", str(n), "-R", REPO, "--body", body)


def labelled_by(n, name):
    """who added label `name` to issue n last"""
    ev = ghj("api", f"repos/{REPO}/issues/{n}/events", "--paginate") or []
    who = [e["actor"]["login"] for e in ev if e.get("event") == "labeled" and e.get("label", {}).get("name") == name]
    return who[-1] if who else None


def check_run(branch, sha=None):
    """the module-check run of branch (at sha): (status, conclusion, run id), or None"""
    runs = ghj("run", "list", "-R", REPO, "--branch", branch, "--workflow", "module-check.yml", "-L", "5",
               "--json", "databaseId,headSha,status,conclusion") or []
    runs = [r for r in runs if not sha or r["headSha"] == sha]
    return (runs[0]["status"], runs[0]["conclusion"], runs[0]["databaseId"]) if runs else None


def spec_of(item, who):
    """the latest spec comment (SPEC_MARK) by the maintainer, its text"""
    specs = [c["body"] for c in item.get("comments", []) if SPEC_MARK in c["body"] and c["author"]["login"] == who]
    return specs[-1] if specs else None


def spec_dir(spec):
    m = re.search(r'^\s*dir\s*=\s*"([a-z0-9_]+)"', spec or "", re.M)
    return m[1] if m else None


# ---- the agents

def ledger(entry):
    HOME.mkdir(parents=True, exist_ok=True)
    with open(HOME / "ledger.jsonl", "a") as f:
        f.write(json.dumps({"at": datetime.datetime.now().isoformat(timespec="seconds"), **entry}) + "\n")


def agent(role, data, cwd, item):
    """run role's agent in cwd with data appended to its prompt; its final text, and the ledger entry"""
    prompt = (SRC / "agents" / f"{role}.md").read_text() + "\n\n# Your input\n\n" + data
    cmd = ["claude", "-p", "--output-format", "json", "--permission-mode", "dontAsk", "--no-session-persistence",
           "--max-budget-usd", str(BUDGET_USD[role]), "--allowedTools", *TOOLS[role]]
    if MODEL:
        cmd += ["--model", MODEL]
    env = dict(os.environ, FM1_FACTORY_ROLE=role)
    print(f"  {role}: claude in {cwd} (budget ${BUDGET_USD[role]:.0f})")
    r = subprocess.run(cmd, input=prompt, cwd=cwd, capture_output=True, text=True, env=env)
    try:
        out = json.loads(r.stdout)
    except json.JSONDecodeError:
        out = {"result": "", "is_error": True, "subtype": f"exit {r.returncode}: {(r.stderr or r.stdout)[-300:]}"}
    entry = {"role": role, "item": item, "cost_usd": out.get("total_cost_usd"), "turns": out.get("num_turns"),
             "error": out.get("is_error", False), "subtype": out.get("subtype"), "secs": (out.get("duration_ms") or 0) / 1e3}
    log = HOME / "logs"
    log.mkdir(parents=True, exist_ok=True)
    (log / f"{datetime.datetime.now():%Y%m%d-%H%M%S}-{role}-{item}.json").write_text(r.stdout or r.stderr)
    return (out.get("result") or "").strip(), entry


def fence(tag, text):
    return f"<{tag}>\n{text}\n</{tag}>\n"


def verify(wt, d):
    """the dispatcher's own run of the check: never the agent's word for it"""
    r = subprocess.run([sys.executable, "tools/check_module.py", d], cwd=wt, capture_output=True, text=True)
    return r.returncode == 0, (r.stdout + r.stderr).strip()


# ---- the roles: each finds its work (find) and does one item (do)

def find_triage(state):
    items = ghj("issue", "list", "-R", REPO, "--state", "open", "--label", "module-request", "-L", "50",
                "--json", "number,labels") or []
    return [i["number"] for i in items if not {"triaged", "agent-ready", "needs-human"} & labels_of(i)]


def do_triage(n, a):
    it = issue(n)
    data = fence("issue", f"#{it['number']}: {it['title']}\n\n{it['body']}\n\n" + "\n\n".join(
        f"--- comment by {c['author']['login']}:\n{c['body']}" for c in it["comments"]))
    wt = worktree(f"triage-{n}", a.base)
    text, entry = agent("triage", data, wt, f"issue-{n}")
    if entry["error"] or "## Draft spec" not in text:
        entry["outcome"] = "no spec"
        print(f"  triage #{n}: no spec came back ({entry['subtype']})")
    else:
        comment("issue", n, f"{SPEC_MARK}\n{text}\n\n---\n*Drafted by the triage agent (tools/factory.py). Add "
                "`agent-ready` to approve it as it stands, or edit this comment first: the builder works from the "
                "latest of these comments by the maintainer.*", a.dry_run)
        label("issue", n, add=["triaged"], dry=a.dry_run)
        entry["outcome"] = "spec posted"
    ledger(entry)


def find_builder(state):
    if state["open_agent_prs"] >= MAX_OPEN:
        return []
    items = ghj("issue", "list", "-R", REPO, "--state", "open", "--label", "agent-ready", "-L", "20",
                "--json", "number,labels") or []
    return [i["number"] for i in items if not {"agent-building", "needs-human"} & labels_of(i)][:1]


def do_builder(n, a):
    who = maintainer()
    if a.spec:                                  # a local trial: the spec from a file, no issue, never pushed
        if not a.dry_run:
            raise SystemExit("factory: --spec only with --dry-run (a spec the maintainer approved lives on an issue)")
        spec = Path(a.spec).read_text()
    else:
        by = labelled_by(n, "agent-ready")
        if by != who:
            print(f"  builder #{n}: agent-ready was added by {by}, not the maintainer ({who}): not starting")
            return
        spec = spec_of(issue(n), who)
    d = spec_dir(spec)
    if not spec or not d:
        print(f"  builder #{n}: no spec comment by {who} with a dir = \"...\": not starting")
        return
    branch = f"agent/{d}"
    wt = worktree(f"build-{d}", a.base, branch, new_branch=True)
    if (wt / "modules" / d).exists():
        print(f"  builder #{n}: modules/{d} exists on {a.base} already: not starting")
        label("issue", n, add=["needs-human"], dry=a.dry_run)
        return
    text, entry = agent("builder", fence("spec", spec) + f"\nIssue: #{n}\nBranch: {branch}\n", wt, f"issue-{n}")
    commits = sh("git", "log", "--oneline", f"origin/{a.base}..HEAD", cwd=wt).strip()
    ok, report = verify(wt, d) if commits else (False, "no commits")
    entry.update(outcome="pass" if ok else "fail", commits=len(commits.splitlines()) if commits else 0)
    ledger(entry)
    print(f"  builder #{n}: {entry['commits']} commits; check_module {'passes' if ok else 'fails'}")
    if not commits:
        comment("issue", n, f"The builder agent stopped without a commit.\n\n{text[:3000]}", a.dry_run)
        label("issue", n, add=["needs-human"], dry=a.dry_run)
        return
    body = (text or f"Closes #{n}.") + f"\n\n---\n*Built by the builder agent (tools/factory.py); this Mac's " \
        f"tools/check_module.py {'passes' if ok else '**fails**'}. CI decides.*"
    if a.dry_run:
        print(f"  (dry run) git push origin {branch}; gh pr create --draft --head {branch}\n" +
              "\n".join("    | " + ln for ln in body.splitlines()))
        return
    sh("git", "push", "-q", "-f", "origin", f"HEAD:refs/heads/{branch}", cwd=wt)
    gh("pr", "create", "-R", REPO, "--draft", "--base", a.base, "--head", branch,
       "--title", f"{d.upper()}: new module (agent)", "--body", body)
    label("issue", n, add=["agent-building"], dry=a.dry_run)


def agent_prs():
    return [p for p in ghj("pr", "list", "-R", REPO, "--state", "open", "-L", "50",
                           "--json", "number,headRefName,headRefOid,labels") or []
            if p["headRefName"].startswith("agent/")]


def find_fixer(state):
    out = []
    for p in state["agent_prs"]:
        lb = labels_of(p)
        run = check_run(p["headRefName"], p["headRefOid"])
        if "needs-human" in lb or not run or run[0] != "completed" or run[1] != "failure":
            continue
        out.append(p["number"])
    return out[:1]


def do_fixer(n, a):
    p = pr(n)
    lb = labels_of(p)
    tries = sum(f"fix-{i}" in lb for i in range(1, FIX_TRIES + 1))
    if tries >= FIX_TRIES:
        comment("pr", n, f"CI is still red after {FIX_TRIES} fixer runs: over to the maintainer.", a.dry_run)
        label("pr", n, add=["needs-human"], dry=a.dry_run)
        return
    branch = p["headRefName"]
    d = branch.split("/", 1)[1]
    run = check_run(branch, p["headRefOid"])
    failed = gh("run", "view", str(run[2]), "-R", REPO, "--log-failed", check=False)
    report = "\n".join(ln.split("\t", 2)[-1] for ln in failed.splitlines() if "FAIL" in ln or "ready" in ln)[-6000:]
    wt = worktree(f"fix-{d}", branch, branch)
    spec = (wt / "modules" / d / "spec.toml").read_text() if (wt / "modules" / d / "spec.toml").exists() else ""
    who = maintainer()
    comments = "\n\n".join(f"--- {c['author']['login']}{' (maintainer)' if c['author']['login'] == who else ''}:\n"
                           f"{c['body']}" for c in p["comments"])
    before = sh("git", "rev-parse", "HEAD", cwd=wt).strip()
    text, entry = agent("fixer", fence("report", report or "(no FAIL lines in the CI log: run the check)")
                        + fence("spec", spec) + fence("comments", comments), wt, f"pr-{n}")
    changed = sh("git", "rev-parse", "HEAD", cwd=wt).strip() != before
    ok, _ = verify(wt, d) if changed else (False, "")
    entry.update(outcome="pass" if ok else "fail" if changed else "no change", attempt=tries + 1)
    ledger(entry)
    comment("pr", n, (text or "The fixer agent gave no account.") + f"\n\n---\n*Fixer run {tries + 1} of {FIX_TRIES} "
            f"(tools/factory.py); this Mac's check {'passes' if ok else 'fails' if changed else 'was not rerun: no commit'}.*",
            a.dry_run)
    if changed and not a.dry_run:
        sh("git", "push", "-q", "origin", f"HEAD:refs/heads/{branch}", cwd=wt)
    label("pr", n, add=[f"fix-{tries + 1}"] + ([] if changed else ["needs-human"]), dry=a.dry_run)


def find_reviewer(state):
    prs = ghj("pr", "list", "-R", REPO, "--state", "open", "-L", "30",
              "--json", "number,headRefName,headRefOid,files,comments") or []
    out = []
    for p in prs:
        if not any(f["path"].startswith("modules/") for f in p.get("files", [])):
            continue
        if any(REVIEW_MARK.format(p["headRefOid"]) in c["body"] for c in p.get("comments", [])):
            continue
        run = check_run(p["headRefName"], p["headRefOid"])
        if run and run[0] == "completed" and run[1] == "success":
            out.append(p["number"])
    return out[:1]


def do_reviewer(n, a):
    p = pr(n)
    diff = gh("pr", "diff", str(n), "-R", REPO)
    dirs = sorted({f["path"].split("/")[1] for f in p["files"] if f["path"].startswith("modules/")})
    wt = worktree(f"review-{n}", p["headRefName"]) if p["headRefName"] else None
    specs = "".join(fence("spec", (wt / "modules" / d / "spec.toml").read_text())
                    for d in dirs if wt and (wt / "modules" / d / "spec.toml").exists())
    if len(diff) > 150_000:
        diff = diff[:150_000] + "\n[... the diff goes on: read the files in the tree]"
    text, entry = agent("reviewer", fence("description", f"#{n}: {p['title']}\n\n{p['body']}") + fence("diff", diff)
                        + specs, wt, f"pr-{n}")
    entry["outcome"] = "review posted" if text.startswith("## Review") else "no review"
    ledger(entry)
    if entry["outcome"] == "review posted":
        comment("pr", n, f"{REVIEW_MARK.format(p['headRefOid'])}\n{text}\n\n---\n*The reviewer agent "
                f"(tools/factory.py), at {p['headRefOid'][:7]}: a second read, not a decision.*", a.dry_run)
    else:
        print(f"  reviewer #{n}: no review came back ({entry['subtype']})")


ROLES = {"triage": (find_triage, do_triage), "reviewer": (find_reviewer, do_reviewer),
         "fixer": (find_fixer, do_fixer), "builder": (find_builder, do_builder)}


def state():
    prs = agent_prs()
    return {"agent_prs": prs, "open_agent_prs": len(prs)}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("cmd", choices=("plan", "tick", "run", "labels", "ledger"))
    ap.add_argument("role", nargs="?", choices=tuple(ROLES))
    ap.add_argument("n", nargs="?", type=int)
    ap.add_argument("--base", default="main")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--spec", help="builder: a spec from this file instead of an issue (with --dry-run; N is 0)")
    ap.add_argument("--roles", default="triage,reviewer,fixer,builder", help="the roles a tick runs, in order")
    a = ap.parse_args()
    if a.cmd == "labels":
        for name, (color, desc) in LABELS.items():
            gh("label", "create", name, "-R", REPO, "--color", color, "--description", desc, "--force")
            print("label", name)
        return
    if a.cmd == "ledger":
        f = HOME / "ledger.jsonl"
        rows = [json.loads(x) for x in f.read_text().splitlines()] if f.exists() else []
        for r in rows:
            print(f"{r['at']}  {r['role']:<8} {r['item']:<10} ${r.get('cost_usd') or 0:6.2f}  {r.get('turns') or 0:>3} turns"
                  f"  {r.get('outcome', '')}")
        print(f"{len(rows)} runs, ${sum(r.get('cost_usd') or 0 for r in rows):.2f}")
        return
    HOME.mkdir(parents=True, exist_ok=True)
    lock = open(HOME / "lock", "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        print("factory: another tick is running")
        return
    if a.cmd == "run":
        if not a.role or (a.n is None):
            raise SystemExit("factory: run ROLE N")
        ROLES[a.role][1](a.n, a)
        return
    st = state()
    print(f"{REPO}: {st['open_agent_prs']} agent pull requests open (at most {MAX_OPEN}); maintainer {maintainer()}")
    for role in a.roles.split(","):
        find, do = ROLES[role]
        todo = find(st)
        print(f"{role}: {', '.join(f'#{n}' for n in todo) if todo else 'nothing to do'}")
        if a.cmd == "tick" and todo:
            do(todo[0], a)


if __name__ == "__main__":
    main()
