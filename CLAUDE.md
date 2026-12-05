# fm1-dock: notes for agents

fm1-dock is a host firmware for the M-VAVE FM-1 (and the SMK-37) that loads synth modules from flash. New modules,
and ports of existing synths, are built in the module factory, **joakimeriksson/fm1-dock-mf**: its `CLAUDE.md` says
what a module must be and how it is checked, and its agents take requests from this repository's issues (label
`module-request`). Work on a module in this tree is checked the same way:

```sh
# in a checkout of fm1-dock-mf, with FM1_DOCK pointing at this tree
tools/check_module.py --dock NAME
```

CI (`.github/workflows/module-check.yml`) runs the factory's check on every pull request that touches a module,
`firmware/dock/` or the build tools. The module contract is `firmware/dock/hb_module.h`; the chip's rules are
`docs/RULES.md`.

- Modules built with `-DHB_SIM` run on a computer in the factory's harness: keep inline assembly and hardware
  access behind `#ifndef HB_SIM` (see `modules/fm106/fm106_platform.inc`).
- Never deploy to a real FM-1, tag a release or publish to the catalog from an agent; never push to `main`.
- A module that passes every check is still untested until a person has played it on an FM-1.
