"""备份端到端：导出 -> 改一处 -> 预演 -> 恢复 -> 校验回来了。

用一个工作区项目当"改动点"：workspace 的正文按内容寻址（wsb<hash>），
恢复之后 /api/workspace/file 必须读回旧正文，这是唯一说得清的验收标准。

一条连接一个请求：门户对每个响应都 Connection: close，复用连接会撞上
RemoteDisconnected，看起来像板子死了。
"""
import http.client
import json
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.53"
USER = "admin"
PASS = "iflytek2026"
LOG = []
PROJECT = "bkprobe"
FILE = "index.html"


def say(msg):
    LOG.append(str(msg))
    print(str(msg))


def call(method, path, body=None, cookie=None, headers=None, want_raw=False):
    last = None
    for attempt in range(4):
        try:
            conn = http.client.HTTPConnection(HOST, 80, timeout=25)
            h = dict(headers or {})
            if cookie:
                h["Cookie"] = cookie
            data = body
            if isinstance(data, str):
                data = data.encode("utf-8")
            conn.request(method, path, body=data, headers=h)
            resp = conn.getresponse()
            payload = resp.read()
            st, hdrs = resp.status, dict(resp.getheaders())
            conn.close()
            if want_raw:
                return st, hdrs, payload
            try:
                return st, hdrs, json.loads(payload.decode("utf-8")) if payload else None
            except Exception:
                return st, hdrs, payload.decode("utf-8", "replace")
        except Exception as exc:  # noqa: BLE001
            last = exc
            time.sleep(1.0 + attempt)
    raise RuntimeError("no answer for %s %s: %s" % (method, path, last))


def login():
    st, hdrs, body = call("POST", "/api/login", json.dumps({"user": USER, "pass": PASS}),
                          headers={"Content-Type": "application/json"})
    cookie = hdrs.get("Set-Cookie", "").split(";")[0]
    say("login %s cookie=%s body=%s" % (st, bool(cookie), body))
    return cookie


def read_file(cookie):
    st, _, got = call("GET", "/api/workspace/file?name=%s&path=%s" % (PROJECT, FILE), cookie=cookie)
    text = got if isinstance(got, str) else json.dumps(got, ensure_ascii=False)
    return st, text


def main():
    cookie = login()
    st, _, status = call("GET", "/api/backup", cookie=cookie)
    say("status %s %s" % (st, status))

    # 0) 清场并建一个项目，正文写成 v1
    call("DELETE", "/api/workspace?name=" + PROJECT, cookie=cookie)
    st, _, made = call("POST", "/api/workspace",
                       json.dumps({"name": PROJECT, "title": "备份探针", "root": FILE}),
                       cookie=cookie, headers={"Content-Type": "application/json"})
    say("create %s %s" % (st, made))
    st, _, wr = call("PUT", "/api/workspace/file",
                     json.dumps({"project": PROJECT, "path": FILE, "text": "<h1>v1-before-backup</h1>"}),
                     cookie=cookie, headers={"Content-Type": "application/json"})
    say("write v1 %s %s" % (st, wr))
    say("read v1: %s" % (read_file(cookie)[1][:120],))

    # 1) 导出
    st, hdrs, blob = call("GET", "/api/backup/export", cookie=cookie, want_raw=True)
    say("export %s bytes=%d entries=%s left=%s" % (st, len(blob), hdrs.get("X-Backup-Entries"),
                                                   hdrs.get("X-Backup-Left-Out")))
    if st != 200 or len(blob) < 100:
        say("!! export failed: %r" % blob[:200])
        return 1
    head = blob.split(b"\n")[:5]
    say("head=%r" % (head,))

    # 2) 改动：同一个文件写成 v2（新正文 = 新 blob，旧 blob 会被回收）
    st, _, wr = call("PUT", "/api/workspace/file",
                     json.dumps({"project": PROJECT, "path": FILE, "text": "<h1>v2-after-backup</h1>"}),
                     cookie=cookie, headers={"Content-Type": "application/json"})
    say("write v2 %s %s" % (st, wr))
    say("read v2: %s" % (read_file(cookie)[1][:120],))

    # 3) 分段上传
    chunk = 48 * 1024
    ofs = 0
    while ofs < len(blob):
        part = blob[ofs:ofs + chunk]
        st, _, up = call("PUT", "/api/backup/upload?ofs=%d" % ofs, part, cookie=cookie,
                         headers={"Content-Type": "application/octet-stream"})
        say("upload ofs=%d len=%d -> %s %s" % (ofs, len(part), st, up))
        if st != 200:
            return 1
        ofs += len(part)

    # 4) 预演 -> 恢复
    st, _, dry = call("POST", "/api/backup/apply?dry=1", "", cookie=cookie)
    say("dry %s %s" % (st, dry))
    st, _, done = call("POST", "/api/backup/apply", "", cookie=cookie)
    say("apply %s %s" % (st, done))

    # 5) 验收：文件正文回到 v1
    st2, text = read_file(cookie)
    say("read after restore: %s" % (text[:160],))
    ok = "v1-before-backup" in text
    say("restore brought v1 back: %s" % ok)

    call("DELETE", "/api/workspace?name=" + PROJECT, cookie=cookie)
    return 0 if ok else 1


if __name__ == "__main__":
    rc = 1
    try:
        rc = main()
    finally:
        open("tools/backup_check.log", "w", encoding="utf-8").write("\n".join(LOG) + "\n")
    sys.exit(rc)
