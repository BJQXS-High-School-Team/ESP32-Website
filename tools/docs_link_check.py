"""Checks that every file:line citation in the new docs points at something real.

A doc full of confident numbers is worth less than no doc if the references do not
resolve: the next person follows one, finds nothing, and stops trusting the rest.
This walks the six new documents, extracts every `path:line` reference and fails
loudly on three things:

  1. the file does not exist;
  2. the line number is past the end of the file;
  3. the file exists *here* but git ignores it, so a fresh clone does not have it
     (that is how FLASH-AND-OTA.md came to cite the generated, gitignored
     `sdkconfig.esp32-s3-napt` - true on the author's disk, dangling for everyone
     else).
"""

import io
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
DOCS = [
    "docs/SDIO-PROTOCOL.md",
    "docs/UI-SCHEMA.md",
    "docs/AGENT-TOOLS.md",
    "docs/PROVIDERS.md",
    "docs/FLASH-AND-OTA.md",
    "docs/PERFORMANCE.md",
    # 参考性文档：它们讲"现在的代码长什么样"，引用烂了就是错的说明书。
    # CHANGELOG.md 与 ROADMAP.md 不在这里：那是历史记录，引的是"当时那一行"。
    "ARCHITECTURE.md",
    "docs/ROUTES.md",
    "docs/README.md",
]

REF = re.compile(r"([A-Za-z0-9_./\-]+\.(?:c|h|cpp|py|csv|md|ini|js)|(?:[A-Za-z0-9_./\-]*/)?sdkconfig[A-Za-z0-9_.\-]*):(\d+)")

# These live outside the repository (Arduino core in the PlatformIO package
# directory). Each one is spelled out once in the doc that uses it, so a reader
# can find it; the checker cannot resolve them and says so instead of failing.
EXTERNAL = {"Updater.cpp"}

# Same idea for the SDK trees PlatformIO downloads: cited with a full path so a
# reader can open them after a build, but git ignored by design.
SDK_PREFIX = ".pio/"

bad = 0
total = 0
external = set()
resolved = {}  # repo-relative path -> first (doc, line) that cited it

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
            continue
        rel = found.relative_to(ROOT).as_posix()
        resolved.setdefault(rel, (doc, line))

# One batch call answers "is git ignoring any of these?".
ignored = set()
if resolved:
    try:
        # Bytes, not text: with text=True Python rewrites the '\n' separators to
        # os.linesep, so git sees "some/path\r" and answers about a path that does
        # not exist.
        out = subprocess.run(
            ["git", "check-ignore", "--stdin"],
            input="\n".join(sorted(resolved)).encode("utf-8"),
            capture_output=True,
            cwd=str(ROOT),
        )
        ignored = {ln.decode("utf-8", "replace").strip() for ln in out.stdout.splitlines() if ln.strip()}
    except OSError:
        ignored = set()
for rel in sorted(ignored):
    doc, line = resolved[rel]
    if rel.startswith(SDK_PREFIX):
        external.add(rel)
        continue
    print("%s:%d: %s exists on this machine but git ignores it (a fresh clone has no such file)"
          % (doc, line, rel))
    bad += 1

print("%d citation(s) checked, %d problem(s)" % (total, bad))
if external:
    print("outside the repo, spelled out in the text: " + ", ".join(sorted(external)))
sys.exit(1 if bad else 0)
