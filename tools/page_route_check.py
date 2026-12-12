"""Checks that every /api/ path a page calls is actually served by the firmware.

A page that fetches a path nobody serves fails only in a browser, at the moment
somebody clicks the button: the fetch gets the 404 page, `JSON.parse` throws, and
the button looks dead. tools/page_js_check.py catches the other half of that
mistake (a handle that does not exist); this is the route half.

The page side is a regex over the string literals in each `src/*Page.cpp` — those
files hold page markup and inline script and nothing else, so any `/api/...`
literal in them is a call the page makes. Paths assembled at runtime from a
variable are reported as "unknown" rather than guessed. The firmware side reuses
the route extraction in tools/routes_doc_check.py, so a route counts as served
whether it is written as `path == "/x"`, `path.startsWith("/x")` or in the
reversed form.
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

# `if (path.startsWith("/api/"))` at src/PortalRoutes.cpp:3346 is the "every API
# path needs a login" gate, not a route: it would make every /api/... look served
# - the planted `/api/zz_probe_missing` passed until this was excluded.
NOT_A_ROUTE = {"/api", "/api/"}

# A quoted /api/ literal. Stops at the quote; the tail may be `?x=` or `'+v`.
API_LIT = re.compile(r"""["'](/api/[^"'\n]*)["']""")
# Method hints, searched in the 160 characters before the literal.
METHOD_HINT = re.compile(r"""(?:method\s*:\s*['"](\w+)['"]|api\(\s*['"](\w+)['"])""")


def static_prefix(path):
    """The part of a page's /api literal that is known before it runs.

    `/api/users?id=`+v names a route and hangs a query on it, so the route is
    checkable; `/api/`+kind does not.
    """
    head = path.split("?")[0]
    if "+" in head:
        return None
    return head


def calls(rel):
    text = io.open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace").read()
    out = []
    for m in API_LIT.finditer(text):
        # Pages built with `out += "..."` arrive with C escaping: the literal
        # ends as `/api/logout\` because the closing quote was escaped.
        path = m.group(1).rstrip("\\")
        if "://" in path:
            continue
        # `/api/` on its own is a *prefix test* in a page (`pathname.indexOf('/api/')`),
        # not a call: same exemption the firmware side already has.
        if path in NOT_A_ROUTE:
            continue
        before = text[max(0, m.start() - 160):m.start()]
        hint = list(METHOD_HINT.finditer(before))
        method = "GET"
        if hint:
            method = (hint[-1].group(1) or hint[-1].group(2) or "GET").upper()
        line = text.count("\n", 0, m.start()) + 1
        out.append((method, path, line))
    # The same literal shows up several times per page; one report per path is
    # enough, but keep every method seen for it.
    merged = {}
    for method, path, line in out:
        key = path
        merged.setdefault(key, {"methods": set(), "lines": []})
        merged[key]["methods"].add(method)
        merged[key]["lines"].append(line)
    return merged


def main():
    served = {lit: where for lit, where in served_literals(SOURCES).items()
              if lit not in NOT_A_ROUTE}
    pages = sorted(
        "src/" + n for n in os.listdir(os.path.join(ROOT, "src")) if n.endswith("Page.cpp")
    )
    checked = unknown = 0
    missing = []
    for rel in pages:
        for path, info in sorted(calls(rel).items()):
            head = static_prefix(path)
            if head is None:
                unknown += 1
                print("  built at runtime: %-34s %s:%d" % (path, rel, info["lines"][0]))
                continue
            checked += 1
            if not any(matches(lit, head) for lit in served):
                missing.append((rel, head, sorted(info["methods"]), info["lines"][0]))

    print("%d page(s), %d fixed /api path(s), %d built at runtime"
          % (len(pages), checked, unknown))
    if missing:
        print("\nNO ROUTE SERVES THESE (%d):" % len(missing))
        for rel, head, methods, line in missing:
            print("  %-34s %-12s %s:%d" % (head, "/".join(methods), rel, line))
        return 1
    print("PAGE ROUTES OK (%d path(s) reach a served route)" % checked)
    return 0


if __name__ == "__main__":
    sys.exit(main())
