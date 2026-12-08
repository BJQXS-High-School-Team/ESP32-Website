"""Checks that every file:line citation in the new docs points at something real.

A doc full of confident numbers is worth less than no doc if the references do not
resolve: the next person follows one, finds nothing, and stops trusting the rest.
This walks the six new documents, extracts every `path:line` reference and fails
loudly on a missing file or a line past the end.
"""

import io
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
DOCS = [
    "docs/SDIO-PROTOCOL.md",
    "docs/UI-SCHEMA.md",
    "docs/AGENT-TOOLS.md",
    "docs/PROVIDERS.md",
    "docs/FLASH-AND-OTA.md",
    "docs/PERFORMANCE.md",
]

REF = re.compile(r"([A-Za-z0-9_./\-]+\.(?:c|h|cpp|py|csv|md|ini|js)):(\d+)")

# These live outside the repository (Arduino core in the PlatformIO package
# directory). Each one is spelled out once in the doc that uses it, so a reader
# can find it; the checker cannot resolve them and says so instead of failing.
EXTERNAL = {"Updater.cpp"}

bad = 0
total = 0
external = set()
for doc in DOCS:
    path = ROOT / doc
    if not path.exists():
        print("MISSING DOC %s" % doc)
        bad += 1
        continue
    text = io.open(path, encoding="utf-8").read()
    seen = set()
    for match in REF.finditer(text):
        target, line = match.group(1), int(match.group(2))
        if (target, line) in seen:
            continue
        seen.add((target, line))
        total += 1
        if pathlib.Path(target).name in EXTERNAL:
            external.add(target)
            continue
        # Citations are written relative to the repository root, and a few use a
        # bare filename for a file that sits in the root.
        candidates = [ROOT / target, ROOT / "docs" / target, ROOT / "tests" / "host" / target]
        found = next((c for c in candidates if c.exists()), None)
        if found is None:
            print("%s: no such file %s" % (doc, target))
            bad += 1
            continue
        try:
            count = sum(1 for _ in io.open(found, encoding="utf-8", errors="replace"))
        except OSError:
            count = 0
        if line > count:
            print("%s: %s:%d is past the end (%d lines)" % (doc, target, line, count))
            bad += 1

print("%d citation(s) checked, %d problem(s)" % (total, bad))
if external:
    print("outside the repo, spelled out in the text: " + ", ".join(sorted(external)))
sys.exit(1 if bad else 0)
