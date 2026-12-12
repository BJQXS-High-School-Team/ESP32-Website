"""Compare the routes the firmware serves with the ones docs/ROUTES.md lists.

The route table is the file people trust when they call the API, and it is the
easiest one to let drift: a new `path == "/api/..."` branch in the code is
invisible until someone reads the whole function. This tool reads both sides and
reports the two directions:

  * served but not documented  - a route nobody can find out about
  * documented but not served  - a table row that outlived its code

Extraction is deliberately dull (regex over string literals next to `path`), so
the output is a checklist, not a proof. Exit code is 1 when either direction is
non-empty, which makes it usable as the last step before a commit.
"""
import io
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCES = [
    "src/PortalRoutes.cpp",
    "src/TlsPortal.cpp",
    "src/HttpPortal.cpp",
]
DOC = "docs/ROUTES.md"

# `path == "/x"`, `path.equalsIgnoreCase("/x")`, prefix/suffix tests, and the same
# written against `route` (the name TlsPortal uses).
EXPR = re.compile(
    r'\b(path|route)\s*(?:\n\s*)?(\.startsWith|\.endsWith|\.equalsIgnoreCase|==)\s*(?:\(\s*)?"([^"\\]{1,80})"')
# A literal in the other order: `"/x" == path`.
EXPR_R = re.compile(r'"([^"\\]{1,80})"\s*==\s*\b(path|route)\b')
# Table cells and code spans in the doc.
DOC_ROW = re.compile(r"^\|\s*`([^`]+)`")
DOC_SPAN = re.compile(r"`(/[^`\s]{1,80})`")


def literals(paths):
    found = {}
    for rel in paths:
        full = os.path.join(ROOT, rel)
        if not os.path.exists(full):
            continue
        text = io.open(full, encoding="utf-8", errors="replace").read()
        for m in EXPR.finditer(text):
            op, lit = m.group(2), m.group(3)
            if "://" in lit:
                continue  # `path.startsWith("http://")` is the proxy, not a route
            line = text.count("\n", 0, m.start()) + 1
            kind = "prefix" if op == ".startsWith" else ("suffix" if op == ".endsWith" else "exact")
            found.setdefault(lit, set()).add((rel, line, kind))
        for m in EXPR_R.finditer(text):
            if "://" in m.group(1):
                continue
            line = text.count("\n", 0, m.start()) + 1
            found.setdefault(m.group(1), set()).add((rel, line, "exact"))
    return found


def documented():
    full = os.path.join(ROOT, DOC)
    text = io.open(full, encoding="utf-8", errors="replace").read()
    rows, spans = set(), set()
    for line in text.splitlines():
        m = DOC_ROW.match(line.strip())
        if m:
            for token in m.group(1).split():
                if token.startswith("/"):
                    rows.add(token)
        for m in DOC_SPAN.finditer(line):
            spans.add(m.group(1))
    return rows, spans


def norm(p):
    """Compare like a router does: query string is not part of the path, and a
    trailing slash is the same route (`/chat/` is an alias of `/chat`)."""
    p = p.split("?")[0].split("#")[0]
    if len(p) > 1 and p.endswith("/"):
        p = p[:-1]
    return p


def matches(lit, cand):
    """Does a documented path `cand` correspond to a served literal `lit`?"""
    if "://" in lit or "://" in cand:
        return False
    a, b = norm(lit), norm(cand)
    if a == b:
        return True
    # A prefix route serves everything under it.
    if b.startswith(a + "/"):
        return True
    # A file route like "/a/" vs "/a/<project>/..." - the doc writes the shape.
    if "<" in b and b.split("<")[0].rstrip("/") == a.rstrip("/"):
        return True
    if "<" in b and a.startswith(b.split("<")[0].rstrip("/") + "/"):
        return True
    return False


def main():
    served = literals(SOURCES)
    rows, spans = documented()
    doc = rows | spans

    undocumented = []
    for lit, where in sorted(served.items()):
        if not any(matches(lit, cand) for cand in doc):
            undocumented.append((lit, where))

    unserved = []
    for cand in sorted(doc):
        if not any(matches(lit, cand) for lit in served):
            unserved.append(cand)

    print("served literals: %d | documented paths: %d" % (len(served), len(doc)))
    if undocumented:
        print("\nSERVED BUT NOT IN %s (%d):" % (DOC, len(undocumented)))
        for lit, where in undocumented:
            spots = ", ".join("%s:%d" % (rel, line) for rel, line, _ in sorted(where))
            print("  %-40s %s" % (lit, spots))
    if unserved:
        print("\nIN %s BUT NO CODE SERVES IT (%d):" % (DOC, len(unserved)))
        for cand in unserved:
            print("  %s" % cand)
    if not undocumented and not unserved:
        print("ROUTES DOC OK (%d served, %d documented)" % (len(served), len(doc)))
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
