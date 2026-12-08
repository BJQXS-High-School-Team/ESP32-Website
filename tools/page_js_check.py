"""Check the inline JavaScript of a page .cpp without flashing the board.

Two things this catches, both of which have shipped here before:

  * a syntax error in the hand-written page script - the page loads, then does
    nothing, and only a browser says so (`node --check` sees it in a second);
  * a handle that is fetched but does not exist in the HTML - cheap half of the
    December /backup bug, whose expensive half (a handle never fetched at all)
    still needs a real browser.

Usage:
    python -X utf8 tools/page_js_check.py src/SkillsPage.cpp [more .cpp ...]
    python -X utf8 tools/page_js_check.py --all

Exit code 0 when every page parses and every fetched id exists.
"""

import glob
import io
import os
import re
import subprocess
import sys
import tempfile

MARK_OPEN = 'R"PAGE('
MARK_CLOSE = ')PAGE"'


LITERAL = re.compile(r'"(?:[^"\\]|\\.)*"')


def literals_joined(src):
    """Roughly what the browser gets when a page is built from adjacent literals.

    Some pages spell their markup as a run of ordinary "..." literals (with F()
    around them), so joining the literals between the "<script" and "</script>"
    in file order reproduces the script text closely enough for a syntax check.
    Only that window is used: a whole-file join splices unrelated log strings
    into the middle of the script and reports errors that do not exist.
    """
    matches = list(LITERAL.finditer(src))
    # Some pages load /ui.js first ("<script src=...></script>"); that tag is not
    # what we want to check, so start at the first bare "<script>".
    start = -1
    probe = 0
    while True:
        probe = src.find("<script", probe)
        if probe < 0:
            return ""
        if not src[probe:probe + 40].startswith('<script src'):
            start = probe
            break
        probe += 1

    first = next((k for k, m in enumerate(matches) if m.start() <= start < m.end()), None)
    if first is None:
        return ""

    last = len(matches) - 1
    end = src.find("</script>", start)
    if end >= 0:
        end += len("</script>")
        found = next((k for k, m in enumerate(matches) if m.start() < end <= m.end()), None)
        if found is not None:
            last = found

    parts = []
    previous_end = None
    for match in matches[first:last + 1]:
        if previous_end is not None and match.start() - previous_end > 120:
            # Something other than a string sits between the fragments (a call,
            # an expression). Joining across it would invent JavaScript that is
            # not there, so this page is reported as not checkable instead of
            # failing on text nobody wrote.
            return ""
        previous_end = match.end()
        body = match.group(0)[1:-1]
        body = body.replace('\\"', '"').replace("\\n", "\n").replace("\\t", "\t")
        body = body.replace("\\\\", "\\")
        parts.append(body)
    return "".join(parts)


def check(path):
    src = io.open(path, encoding="utf-8").read()

    # Pages here carry their markup either in a R"PAGE( ... )PAGE" literal or in
    # some other raw string (R"HTML( ... )HTML" and friends), and a few build it
    # from ordinary literals. Try raw strings first, fall back to literals.
    bodies = [body for _, body in re.findall(r'R"([A-Za-z_]*)\((.*?)\)\1"', src, re.S)]
    page = "\n".join(bodies) if bodies else ""
    if "<script" not in page:
        page = literals_joined(src)
    if not bodies and "<script" not in page:
        return None

    # The served text has @@PLACEHOLDER@@ tokens the C++ side substitutes -
    # `var META = @@META@@;` is correct there and invalid JS, so they become
    # `null` before the syntax check.
    page = re.sub(r"@@[A-Z_0-9]+@@", "null", page)
    if "<script" not in page:
        return None

    used = set(re.findall(r"getElementById\(['\"]([\w-]+)['\"]\)", src))
    have = set(re.findall(r"""id=["']?([\w-]+)["']?""", src))
    missing = sorted(used - have)

    problems = []
    if missing:
        problems.append("ids fetched but not in the html: " + ", ".join(missing))

    scripts = re.findall(r"<script>(.*?)</script>", page, re.S)
    if not scripts:
        problems.append("no inline <script>")

    for index, js in enumerate(scripts):
        handle = tempfile.NamedTemporaryFile("w", suffix=".js", delete=False, encoding="utf-8")
        handle.write(js)
        handle.close()
        try:
            done = subprocess.run(["node", "--check", handle.name], capture_output=True, text=True)
        finally:
            os.unlink(handle.name)
        if done.returncode != 0:
            first = done.stderr.strip().splitlines()[:3]
            problems.append("script %d does not parse: %s" % (index, " / ".join(first)))

    return len(page), len(used), len(scripts), problems


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__.strip())
        return 0
    paths = sorted(glob.glob(os.path.join("src", "*Page.cpp"))) if argv[0] == "--all" else argv

    bad = 0
    for path in paths:
        got = check(path)
        if got is None:
            print("%-28s skipped (no script text it can reconstruct)" % os.path.basename(path))
            continue
        size, ids, scripts, problems = got
        if problems:
            bad += 1
            print("%-28s FAIL" % os.path.basename(path))
            for line in problems:
                print("    " + line)
        else:
            print("%-28s ok  %d B, %d script(s), %d id(s)" %
                  (os.path.basename(path), size, scripts, ids))

    print("PAGE JS %s (%d page(s))" % ("OK" if bad == 0 else "FAILED", len(paths)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
