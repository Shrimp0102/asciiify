#!/usr/bin/env python3
"""Regression: default-path outputs of the working tree must be
byte-identical to the pre-protocol build (HEAD). New modes/protocols
are additive; nothing in the existing pipeline may shift."""
import subprocess
import sys
import os

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIX = os.path.join(REPO, "test", "bench", "fixtures")
NEW = os.path.join(REPO, "asciiify")
OLD = sys.argv[1] if len(sys.argv) > 1 else "/tmp/asciiify_head"

CASES = [
    [], ["-m", "256"], ["-m", "halfblock"], ["-m", "luma"], ["--plain"],
    ["-e", "20"], ["-dfs"], ["-dbayer"], ["-dblue"], ["--sharpen", "0.8"],
    ["-i"], ["--gamma", "1.6"], ["--perceptual"], ["-r", "blocks"],
    ["-r", "dots"], ["--preset", "small"], ["--color-extractor", "median"],
    ["-w", "40", "-e", "0", "--sharpen", "1.2", "-dblue"],
]
# NOTE: -d takes an ATTACHED optional arg (-dfs/-dbayer/-dblue); bare
# "-d fs" is invalid usage (fs would become a second image argument).

IMAGES = ["photo.png", "lineart.png", "gradient.png", "icon.png"]

fails = 0
runs = 0
for img in IMAGES:
    for extra in CASES:
        cmd_new = [NEW] + extra + ["-w", "60", os.path.join(FIX, img)]
        cmd_old = [OLD] + extra + ["-w", "60", os.path.join(FIX, img)]
        a = subprocess.run(cmd_old, capture_output=True)
        b = subprocess.run(cmd_new, capture_output=True)
        runs += 1
        if a.stdout != b.stdout or a.returncode != b.returncode:
            print(f"DIFF: {img} {extra}")
            fails += 1
        if a.returncode != 0:
            print(f"  (old binary failed too: {a.stderr.decode()[:80]})")

print(f"{runs - fails}/{runs} identical" + ("" if not fails else f", {fails} DIFF"))
sys.exit(1 if fails else 0)