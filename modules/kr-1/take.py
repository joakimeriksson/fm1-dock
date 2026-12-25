#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/kr-1/ from KR-1's own tree (github.com/cmatsuoka/fm1-dock-module-kr-1) and the libkrypton it pins
(github.com/cmatsuoka/libkrypton, MIT): KR-1's module (its kr-1/ folder: the module, its display, settings, fonts,
icons and their generators) unchanged, and libkrypton's include/, src/ and LICENSE into krypton/, as KR-1's own
scripts/vendor-krypton.sh copies them. module.cfg is KR-1's with its paths into ../vendor/krypton pointed at krypton/.
Run it again on a new KR-1 (the libkrypton commit is the one KR-1's scripts/vendor-krypton.sh pins):
    modules/kr-1/take.py ~/src/fm1-dock-module-kr-1 ~/src/libkrypton      (KR-1 v2 72d767f, libkrypton 0.4.3 25c03f8)"""
import re
import shutil
import subprocess
import sys
from pathlib import Path

src, kry = Path(sys.argv[1]), Path(sys.argv[2])
here = Path(__file__).resolve().parent
pin = re.search(r'KRYPTON_COMMIT:-([0-9a-f]{40})', (src / "scripts/vendor-krypton.sh").read_text()).group(1)
head = subprocess.run(["git", "-C", str(kry), "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
assert head == pin, f"libkrypton is at {head}, KR-1 pins {pin}"
kr1 = subprocess.run(["git", "-C", str(src), "rev-parse", "--short=7", "HEAD"], capture_output=True, text=True,
                     check=True).stdout.strip()

for d in ["include", "tools", "assets"]:
    shutil.rmtree(here / d, ignore_errors=True)
for f in (src / "kr-1").iterdir():
    if f.name == "module.cfg":
        continue
    (shutil.copytree if f.is_dir() else shutil.copy)(f, here / f.name)
shutil.copy(src / "LICENSE", here / "LICENSE")
shutil.rmtree(here / "krypton", ignore_errors=True)
for d in ["include", "src"]:
    shutil.copytree(kry / d, here / "krypton" / d)
shutil.copy(kry / "LICENSE", here / "krypton/LICENSE")

cfg = (src / "kr-1/module.cfg").read_text()
assert cfg.count("../vendor/krypton/") >= 10, "module.cfg's paths into ../vendor/krypton changed"
cfg = cfg.replace("../vendor/krypton/", "krypton/")
first = (f"# KR-1: cmatsuoka/fm1-dock-module-kr-1 ({kr1}, v2), Claudio Matsuoka's KR-55-inspired rhythm machine (take.py)\n"
         f"# its engine: libkrypton (cmatsuoka/libkrypton {pin}, MIT) in krypton/, the commit KR-1 pins\n")
(here / "module.cfg").write_text(first + cfg)
print("kr-1/: taken from", src, kr1, "and libkrypton", pin[:7])
