# -*- coding: utf-8 -*-
"""Verify the workspace/app tools' HTTP twins without an LLM in the loop.

Creates a project, writes a file with Chinese text, snapshots, publishes,
reads the page, unpublishes, reads again. Prints one line per step so the
result can be pasted into a report.
"""
import http.cookiejar
import json
import sys
import urllib.error
import urllib.parse
import urllib.request

BASE = "http://192.168.1.63"
PROJECT = "probe43"
FILE = "index.html"
TEXT = ("<!doctype html><meta charset=utf-8><title>验收</title>\n"
        "<h1>板子上行验收</h1><p>NAPT 通了，中文也要原样回来：板子、上行、云备份。</p>\n")


def main():
    jar = http.cookiejar.CookieJar()
    opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
    body = json.dumps({"user": "admin", "pass": "iflytek2026"}).encode()
    opener.open(BASE + "/api/login", body, timeout=20).read()

    def call(path, payload=None, method=None):
        data = json.dumps(payload).encode() if payload is not None else None
        req = urllib.request.Request(BASE + path, data=data, method=method)
        if data:
            req.add_header("Content-Type", "application/json")
        try:
            with opener.open(req, timeout=25) as r:
                return r.status, r.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode("utf-8", "replace")

    def show(label, got, want=None, keys=()):
        code, text = got
        note = ""
        for k in keys:
            v = find(text, k)
            if v is not None:
                note += " %s=%s" % (k, v)
        ok = (want is None or code == want)
        print("%-26s %s %s%s" % (label, "ok  " if ok else "FAIL", code, note))
        return code, text

    # 项目已经在磁盘上（上一轮留下的）不是缺陷：create 会回 400，接着往下验。
    code, text = call("/api/workspace", {"name": PROJECT, "title": "验收用"}, "POST")
    if code == 200:
        show("create project", (code, text), 200, ("ok",))
    elif code == 400 and ("已存在" in text or "已经存在" in text):
        print("%-26s %s %s (kept)" % ("create project", "ok  ", code))
    else:
        show("create project", (code, text), 200, ("ok",))
    show("write chinese file", call("/api/workspace/file",
                                    {"project": PROJECT, "path": FILE, "text": TEXT},
                                    "PUT"), 200, ("ok", "bytes"))
    code, text = show("read back", call("/api/workspace/file?" + urllib.parse.urlencode(
        {"project": PROJECT, "path": FILE})), 200, ("bytes",))
    same = "板子" in text and "云备份" in text
    print("%-26s %s" % ("chinese round-trip", "ok  " if same else "FAIL"))

    code, text = call("/api/workspace/snapshot", {"name": PROJECT, "label": "v1"}, "POST")
    vid = find(text, "id")
    print("%-26s %s %s id=%s" % ("snapshot", "ok  " if code == 200 and vid else "FAIL", code, vid))

    show("publish", call("/api/workspace/publish", {"name": PROJECT, "version": vid}, "POST"),
         200, ("ok",))

    anon = urllib.request.build_opener()
    for label, path in (("page before unpublish", "/a/%s/" % PROJECT),):
        try:
            with anon.open(BASE + path, timeout=25) as r:
                html = r.read().decode("utf-8", "replace")
            print("%-26s %s %s bytes=%d chinese=%s" % (
                label, "ok  " if r.status == 200 else "FAIL", r.status, len(html),
                "板子上行验收" in html))
        except urllib.error.HTTPError as e:
            print("%-26s FAIL %s" % (label, e.code))

    show("unpublish", call("/api/workspace/publish", {"name": PROJECT}, "DELETE"), 200, ("ok",))
    try:
        with anon.open(BASE + "/a/%s/" % PROJECT, timeout=25) as r:
            print("%-26s FAIL %s (still served)" % ("page after unpublish", r.status))
    except urllib.error.HTTPError as e:
        print("%-26s %s %s" % ("page after unpublish", "ok  " if e.code == 404 else "FAIL", e.code))
    code, text = call("/api/workspace/files?" + urllib.parse.urlencode({"project": PROJECT}))
    kept = FILE in text
    print("%-26s %s %s files-kept=%s" % ("files survive unpublish",
                                         "ok  " if code == 200 and kept else "FAIL", code, kept))

    code, text = call("/api/users")
    print("users (char budget)      %s %s" % (code, text[:200]))


def find(text, key):
    """First scalar value for a JSON key, without pulling in a parser."""
    marker = '"%s"' % key
    i = text.find(marker)
    if i < 0:
        return None
    j = text.find(":", i + len(marker))
    if j < 0:
        return None
    rest = text[j + 1:].lstrip()
    if rest[:1] == '"':
        end = rest.find('"', 1)
        return rest[1:end]
    out = ""
    for ch in rest:
        if ch in ",}]\n":
            break
        out += ch
    return out.strip()


if __name__ == "__main__":
    sys.exit(main())
