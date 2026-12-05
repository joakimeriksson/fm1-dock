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
