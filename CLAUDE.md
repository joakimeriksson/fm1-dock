# fm1-dock: notes for agents

fm1-dock is a host firmware for the M-VAVE FM-1 (and the SMK-37) that loads synth modules from flash. Most work an
agent is asked to do here is a **module**: a directory under `modules/` that builds into a `.dock` file. This file
says what a module must be, the one command that says whether it is ready, and what an agent never does.

## The one command

```sh
tools/check_module.py NAME            # modules/NAME: build, sizes, boot in fm1-emu, notes sound
tools/check_module.py --changed origin/main
```

Run it before every push. It writes `build/check/NAME/report.json` and, for a synth, `build/check/NAME/emu/`
(`audio.wav`, `log.txt` with the host's CPU figures, the screen at the end). Exit 0 is "ready for a person to
listen to", nothing more. CI (`.github/workflows/module-check.yml`) runs the same command on every pull request that
touches a module, and on every module when `firmware/dock/`, `modules/lib/` or the build tools change.

What it checks today (Phases 0 and 1 of the module factory):

1. **Builds and fits.** `tools/hbmod.py` builds the `.dock` and fails on RAM, `.ram_text`, relocation and ROM-address
   errors; the file must be under 272 KiB.
2. **Runs safely, on this computer.** `sdk/host/hb_host_sim.c` runs the synth's own sources under ASan and UBSan on
   `sdk/scripts/behaviour.txt`. It fails on a memory error, a NaN reaching an int, any other undefined behaviour that
   changes the sound, a sample beyond 4x full scale, or `render()` writing past its 256 frames.
3. **Behaves.** On the same run: a note sounds and is quiet (-60 dBFS) 4 s after its note off; a note held by CC64
   stops when the pedal comes up; an eight-note chord sounds; sixteen notes steal voices and all stop. Ignoring CC64
   or CC123 (the host leaves both to the module), signed overflow and shifts in fixed point, and headroom over full
   scale before MASTER are warnings: reported, not failed.
4. **Runs in fm1-emu.** A synth is packed alone into the host (`tools/build.py --no-package --only --modules NAME`;
   no SDK), booted in fm1-live, picked, played with a panel key, a MIDI note and a MIDI chord. Each must sound; the
   host must load it, strike nothing and see no late block; the worst block must stay under **50 % in fm1-emu**.

Effects, BLUETOOTH, BIG SCREEN, stages and packs are built and sized only for now.

`tools/hbsim.py modules/NAME [SCRIPT]` runs level 2-3 alone (seconds; Docker on a Mac, as modules use ELF sections):
`build/hbsim/NAME/sim.wav`, `sim.json` (per phase: peak, over full scale, wild samples, guard) and `sanitizer.txt`.
Write your own script in its format (`sdk/host/hb_host_sim.c` lists the commands) to test a feature while you work.
`tests/factory/broken/` holds three modules broken on purpose; `tests/factory/broken/expect.py` checks that each
still fails for its own reason. Never "fix" them.

A module that does not play notes the usual way (a rhythm machine) gets its own session in
`tests/factory/sessions.json`. A module in the tree that was over the CPU gate before the factory is listed in
`tests/factory/cpu_baseline.json`: it may not get worse.

Needs: `JIELI_TOOLCHAIN` (default `~/.jieli/toolchain`, from `tools/get_toolchain.sh`; on macOS the build runs it in
Docker), `FM1_LIVE` (default `~/work/fm1-emu/target/release/fm1-live`), and gcc with ASan (Linux) or Docker (`gcc:14`).

## A module

- **Interface:** `hb_module_t` in `firmware/dock/hb_module.h` (HB_ABI 2): `init`, `release`, `note`, `cc`, `render`,
  `ui`, `draw`, `params`, `flags`, `midi` (0: `note` / `cc` only) and `data` (with `HB_F_DATA`). The host gives `hb_host_t`, a table of functions;
  check `HB_HOST_HAS()` before a call newer than ABI 2. A module links against nothing of the host's.
- **Audio:** `render(int32_t *out, n)` runs in the audio interrupt and **adds** 256 stereo Q15 frames into a zeroed
  buffer at 24 MHz / 544 = 44 117.6 Hz. It calls nothing of the host's, allocates nothing, never waits.
- **Budgets:** one block is 139 296 ticks (5.8 ms); 64 late blocks in a row and the host stops the module as
  TOO SLOW. 272 KiB module RAM, 16 KiB `.ram_text`, 272 KiB a deploy file. The real FM-1 costs 1.5-2x what fm1-emu
  counts, and that ratio is not measured yet: hence the 50 % gate.
- **The chip's rules:** [docs/RULES.md](docs/RULES.md). No `double`; no 64-bit division; `float` only with
  `-mcpu=r3 -mfprev1 -ffp-contract=off` in the module's `cflags`; hardware registers only through `hal/`; per-frame
  work only where it has to be per frame.
- **The pattern to copy:** `modules/eminent`: the engine (`em_engine.c`, plain C, no host calls) apart from the
  wrapper (`em_module.c`: `hb_module_t`, the panel, the screen), so the engine also builds on this computer
  (`tests/eminent_check.py`). `modules/sine` is the smallest module that works.
- **`module.cfg`:** `name`, `version`, `cflags`, `sources`, `includes`, `kind` (module, effect, ble, mirror, stage,
  probe); `tools/hbmod.py`'s docstring has every key.
- **Licence:** every source file starts with `SPDX-License-Identifier: GPL-3.0-only` (or the licence of the code it
  ports, if that one allows it; say so in the file).

## Never

- Never widen a tolerance, a budget or a gate to make a check pass, and never add a module to
  `tests/factory/cpu_baseline.json` or a session to `tests/factory/sessions.json` to get a failing module through.
  Fix the module, or say in the pull request that it fails and why.
- Never put a manufacturer's ROM, factory bank, sample set or anything dumped from one into the tree, and no data that
  looks like one. Write the algorithm; take the numbers from published measurements, and cite them.
- Never deploy to a real FM-1, tag a release, publish the catalog (`docs/modules/`), or change `release.yml`,
  `pages.yml` or the shared `zvenson/fm1-build` workflow.
- Never commit `build/`, a `.fwsc`, or a `.dock` outside `docs/modules/`.
- Never push to `main`. Work on a branch (`agent/<module>` for an agent's own work) and open a draft pull request.

## Claims

Say which kind each claim in a pull request or a commit message is: **measured** (by a command anyone can run again;
name it), **estimated** (and from what), or **hardware-unverified**. A module that passes every check here has still
never played on an FM-1: it enters `docs/modules/modules.json` with `"untested": true` until a person has played it
on one.

## Other tests

`tests/` has more, run by hand: `tests/emu_test.py` (the host, end to end, in fm1-live), `tests/golden.py check`
(every synth's audio against its recorded hash), `tests/level_test.py`, `tests/fx_dsp_test.py` (the effects on this
computer), the engine checks (`tests/eminent_check.py`, `tests/arp_check.py`, `tests/minipops_check.py`). Run the
ones that touch what you changed. A change to `firmware/` also runs `./build.sh` (needs the AC79 SDK).

## The factory's plan

`check_module.py` grows phase by phase: the host harness (Phase 1, here now; preset save and load still to come), measured CPU,
flash and RAM figures and the device ratio (Phase 2), measurements against a module's `spec.toml` and a reference
(Phase 3), then agents for triage, building, fixing and review (Phase 4). Until a phase lands, its checks are not
there: do not claim them.
