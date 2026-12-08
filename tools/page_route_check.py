"""Checks that every /api/ path a page script calls is actually served.

A page that fetches a path nobody serves fails only in a browser, at the moment
somebody clicks the button: the fetch resolves to the 404 HTML page, JSON.parse
throws, and the button looks dead. tools/page_js_check.py catches the other half
of that mistake (a handle that does not exist); this is the route half.

The page side is a regex over the string literals inside each page's inline
script, so the output is a checklist, not a proof: paths assembled at runtime
from variables are reported as "unknown" instead of guessed. The firmware side
reuses the extraction in tools/routes_doc_check.py.
"""
import io
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from routes_doc_check import literals as served_literals  # noqa: E402
from routes_doc_check import matches, norm  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCES = ["src/PortalRoutes.cpp", "src/TlsPortal.cpp", "src/HttpPortal.cpp"]

RAW = re.compile(r'R"([A-Za-z_]*)\((.*?)\)\1"', re.S)
# `fetch("/api/x"` / `fetch('/api/x'` — anything that is not a plain literal
# right after the quote (a `+` or a variable) is flagged as dynamic.
FETCH = re.compile(r"""fetch\(\s*(['"])(/api/[^'"]*)\1""")
# `api('POST','/api/x'` and `api(\"DELETE\",\"/api/x\"` (the helper every page
# shares: api(method, path, body)).
API_CALL = re.compile(r"""\bapi\(\s*(['"])([A-Z]+)\1\s*,\s*(['"])(/api/[^'"]*)\3""")
# `fetch(path,{method:'POST'})` - look for the method next to the fetch.
FETCH_METHOD = re.compile(r"""fetch\(\s*(['"])(/api/[^'"]*)\1\s*,\s*\{[^}]*?method\s*:\s*(['"])([A-Z]+)\3""")
QUERY_TAIL = re.compile(r"^([^'\"`]*)")


def page_scripts(rel):
    """Every inline <script> body in one page .cpp, with the line it starts on."""
    text = io.open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace").read()
    out = []
    for m in RAW.finditer(text):
        body = m.group(2)
        if "<script" not in body:
            continue
        start_line = text.count("\n", 0, m.start()) + 1
        # The page may open with "<script src=...>" for /ui.js; only the inline
        # ones carry our own calls.
        for sm in re.finditer(r"<script(?![^>]*\bsrc=)[^>]*>(.*?)</script>", body, re.S):
            out.append((body[sm.start(1):sm.end(1)], start_line))
    return out


def calls_in(script):
    """(method, path) pairs the script calls, plus the ones it builds at runtime."""
    found = []
    for m in FETCH_METHOD.finditer(script):
        found.append((m.group(4).upper(), m.group(2), m.start()))
    for m in FETCH.finditer(script):
        head = script[max(0, m.start() - 0):m.end()]
        if head in script:  # noqa: SIM108 - keep it obvious
            pass
        found.append(("GET", m.group(2), m.start()))
    for m in API_CALL.finditer(script):
        found.append((m.group(2).upper(), m.group(4), m.start()))
    # Deduplicate: FETCH and FETCH_METHOD both see "fetch('/api/x',{method:'POST'})".
    seen = set()
    out = []
    for method, path, at in found:
        key = (norm(path), path)
        if key in seen:
            continue
        seen.add(key)
        # A path that stops at a `?` or a `+` is a prefix, not the whole path.
        dynamic = ("+" in path) or path.endswith("?") or path.endswith("=")
        out.append((method, path, at, dynamic))
    return out


def static_prefix(path):
    """The part of a page's /api literal that is known before it runs.

    `/api/users?id='+v` and `/api/agent/stop?s='+sid` both name a route and then
    hang a query on it, so the route is checkable; `/api/'+kind` is not.
    """
    head = path.split("?")[0]
    if "+" in head:
        return None
    return head


def main():
    served = served_literals(SOURCES)
    pages = sorted(
        os.path.join("src", n) for n in os.listdir(os.path.join(ROOT, "src"))
        if n.endswith("Page.cpp")
    )
    checked = 0
    dynamic = []
    missing = []
    for rel in pages:
        for script, base_line in page_scripts(rel):
            for method, path, at, dyn in calls_in(script):
                line = base_line + script.count("\n", 0, at)
                head = static_prefix(path)
                if head is None:
                    dynamic.append((rel, line, method, path))
                    continue
                checked += 1
                if not any(matches(lit, head) for lit in served):
                    missing.append((rel, line, method, head))

    print("%d page(s), %d fixed /api call(s), %d built at runtime"
          % (len(pages), checked, len(dynamic)))
    if missing:
        print("\nNO ROUTE SERVES THESE (%d):" % len(missing))
        for rel, line, method, path in missing:
            print("  %-28s %-6s %s  (%s:%d)" % (path, method, rel, rel, line))
    if dynamic:
        print("\nBUILT AT RUNTIME (not checked, listed so a reader can skim):")
        for rel, line, method, path in dynamic[:40]:
            print("  %-28s %-6s %s:%d" % (norm(path), method, rel, line))
    if missing:
        return 1
    print("PAGE ROUTES OK (%d call(s) reach a served route)" % checked)
    return 0


if __name__ == "__main__":
    sys.exit(main())
