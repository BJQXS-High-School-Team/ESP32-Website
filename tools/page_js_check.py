"""Check the inline JavaScript of a page .cpp without flashing the board.

Two things this catches, both of which have shipped here before:

  * a syntax error in the hand-written page script - the page loads, then does
    nothing, and only a browser says so (`node --check` sees it in a second);
  * a handle that is fetched but does not exist in the HTML - cheap half of the
    December /backup bug, whose expensive half (a handle never fetched at all)
    still needs a real browser.

Three page shapes exist in this repo, and all three are handled here:

  * one raw string (`R"PAGE(...)PAGE"`, `R"HTML(...)HTML"`) holding the markup;
  * a run of adjacent `"..."` literals appended to a `String` (src/OtaPage.cpp);
  * a `const char kScript[] = "..." "..."` block (src/AgentPage.cpp), whose
    literals are C-unescaped before the check.

This used to be two tools (check_page_js.py for the kScript shape, this one for
the rest); they were merged on 2026-12-09 so `--all` really covers every page.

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

C_ESCAPES = {"n": "\n", "t": "\t", "r": "\r", '"': '"', "\\": "\\", "'": "'", "0": "\0"}


def without_comments(gap):
    """The gap between two literals as the compiler sees it.

    A page that documents a step between two fragments used to be reported as
    "cannot reconstruct": the raw distance included a paragraph of // comments,
    which the C++ compiler drops and the browser never saw. Removing them
    before measuring keeps the rule (code between fragments is not joined into
    invented JavaScript) without punishing a comment.
    """
    text = re.sub(r"/\*.*?\*/", "", gap, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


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
        if previous_end is not None and len(without_comments(src[previous_end:match.start()]).strip()) > 120:
            # Something other than a comment sits between the fragments (a call,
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


def c_unescape(text):
    out = []
    i = 0
    while i < len(text):
        ch = text[i]
        if ch != "\\" or i + 1 >= len(text):
            out.append(ch)
            i += 1
            continue
        nxt = text[i + 1]
        out.append(C_ESCAPES.get(nxt, nxt))
        i += 2
    return "".join(out)


def k_script(src):
    """The `const char kScript[] = "..." "..."` page style (src/AgentPage.cpp).

    A regex up to the first `;` is wrong here: the script's own text has `;` at
    the end of its lines, which ends the match in the middle of a literal and
    leaves a truncated script that only fails when node parses it. So the block
    is walked line by line: a line belongs to it while it starts with a quote or
    a comment or is blank, and it ends just after the first literal line that
    closes with `";`.
    """
    lines = src.split("\n")
    start = None
    for i, line in enumerate(lines):
        if "kScript[]" in line and "=" in line:
            start = i
            break
    if start is None:
        return ""
    body = []
    for line in lines[start + 1:]:
        stripped = line.strip()
        if stripped.startswith('"') or stripped.startswith("//") or not stripped:
            body.append(line)
            if stripped.endswith('";') and not stripped.startswith("//"):
                break
            continue
        break
    text = re.sub(r"//[^\n]*", "", "\n".join(body))
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', text)
    if not parts:
        return ""
    joined = c_unescape("".join(parts))
    # The block holds whole <script> elements: this page keeps the shared
    # `<script src="/ui.js"></script>` loader and then opens its own. Take the
    # inner text of the last element that is not a loader, so the leading
    # `</script><script>` pair and the closing tag never reach node.
    blocks = [body for attrs, body in re.findall(r"<script([^>]*)>(.*?)</script>", joined, re.S)
              if "src=" not in attrs]
    if blocks:
        return blocks[-1]
    joined = re.sub(r"^\s*<script[^>]*src=[^>]*>\s*</script>", "", joined)
    joined = re.sub(r"^\s*<script[^>]*>", "", joined)
    cut = joined.rfind("</script>")
    if cut >= 0:
        joined = joined[:cut]
    return joined


def check(path):
    src = io.open(path, encoding="utf-8").read()

    # Pages here carry their markup either in a raw string (R"PAGE( ... )PAGE"
    # and friends) or in ordinary literals; a few build it from a kScript block.
    bodies = [body for _, body in re.findall(r'R"([A-Za-z_]*)\((.*?)\)\1"', src, re.S)]
    page = "\n".join(bodies) if bodies else ""

    scripts = []
    if "<script" in page:
        # The served text has @@PLACEHOLDER@@ tokens the C++ side substitutes -
        # `var META = @@META@@;` is correct there and invalid JS, so they become
        # `null` before the syntax check.
        page = re.sub(r"@@[A-Z_0-9]+@@", "null", page)
        scripts = re.findall(r"<script>(.*?)</script>", page, re.S)

    if not scripts and "kScript" in src:
        js = k_script(src)
        if js:
            page = js
            scripts = [js]

    if not scripts:
        page = literals_joined(src)
        if "<script" not in page:
            return None
        page = re.sub(r"@@[A-Z_0-9]+@@", "null", page)
        scripts = re.findall(r"<script>(.*?)</script>", page, re.S)

    used = set(re.findall(r"getElementById\(['\"]([\w-]+)['\"]\)", src))
    have = set(re.findall(r"""id=["']?([\w-]+)["']?""", src))
    missing = sorted(used - have)

    problems = []
    if missing:
        problems.append("ids fetched but not in the html: " + ", ".join(missing))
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
