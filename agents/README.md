# The module factory's agents

Four roles, each a headless Claude Code run (`claude -p`) started by `tools/factory.py` on a maintainer's Mac. The
role's prompt is its file here; `CLAUDE.md` at the root holds the rules every role works under.

| Role | Starts when | Gets | Gives back | May |
| --- | --- | --- | --- | --- |
| [triage](triage.md) | an issue labelled `module-request` has no spec | the issue (as data) | a draft spec, as a comment | read the tree |
| [builder](builder.md) | the maintainer labels an issue `agent-ready` | the approved spec | commits on `agent/<module>` | edit its worktree, run the checks, commit |
| [fixer](fixer.md) | CI is red on an `agent/*` pull request (twice at most) | the failing report | commits on the same branch | the same as the builder |
| [reviewer](reviewer.md) | CI is green on a module pull request, at a commit not yet reviewed | the diff, the spec, `docs/RULES.md` | a review, as a comment | read the tree and the diff |

No agent talks to GitHub. `tools/factory.py` reads the issues and pull requests, passes them in, and does what
comes out: it posts the comment, pushes the branch (only ever `agent/*`), opens the draft pull request, sets the
labels. An agent that an issue's text talks into something can at worst draft a bad comment or a bad commit, which
CI and the maintainer then see. The two decisions stay with the maintainer: `agent-ready` on a spec, and the merge.

Labels: `module-request`, `triaged`, `agent-ready`, `agent-building`, `fix-1`, `fix-2`, `needs-human`
(`tools/factory.py labels` creates them). Every run is a line in `~/.fm1-factory/ledger.jsonl` (role, item, cost,
turns, outcome).

## Running it

On the Mac that runs the agents (signed in to `gh` and to Claude Code, Docker running, the JieLi toolchain and
fm1-live in place, as for `tools/check_module.py`):

```sh
tools/factory.py labels                         # once: the labels on the repository
tools/factory.py plan                           # what a tick would do now; runs nothing
tools/factory.py run triage 160 --dry-run       # one agent on one item; prints instead of posting or pushing
tools/factory.py run builder 0 --spec tests/factory/specs/pebble.md --base main --dry-run   # a builder trial
tools/factory.py tick                           # one round for real
tools/factory.py ledger                         # what the runs cost
```

Every ten minutes: `agents/se.fm1.factory.plist` (launchd; edit its paths, then load it). A tick takes a lock, so a
long builder run is never started twice. To stop the factory: unload the plist, or remove `agent-ready` from issues.
