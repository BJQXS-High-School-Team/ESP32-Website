#!/usr/bin/env python3
"""Renders a preview of the device configuration page that lives in
src/ConfigPage.cpp.

The HTML is extracted straight out of the C++ raw string literal, the @@SSID@@ /
@@IP@@ placeholders are substituted with demo values (the link origin becomes
http://www.iflytek.com, matching include/Config.h), and a tiny fetch() stub
feeds the page fixture JSON so it can be screenshotted without a board attached.

    python tools/preview_page.py [outdir]
"""

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
SRC = ROOT / "src" / "ConfigPage.cpp"

STATUS_FIXTURE = """{
  "firmware": "IFLYTEK TRACE 1.0",
  "uptime": 754,
  "ap": {"ssid": "IFLYTEK-DEMO", "ip": "192.168.4.1", "clients": 2},
  "sta": {"state": "connected", "connected": true, "ssid": "HOME-WIFI-2G",
          "ip": "192.168.1.42", "rssi": -57, "saved": "HOME-WIFI-2G"},
  "heap": {"free": 214328, "min": 198640},
  "captures": {"dns": 42, "tls": 18, "http": 9, "dot": 0, "bytes": 18422},
  "ai": {"model": "deepseek/deepseek-v4.1-flash", "key": "****aB3d", "ready": true},
  "c5link": {"started": true, "state": "ready", "ready": true, "degraded": false,
             "resets": 1, "rtt_us": 4200, "peer_version": 1, "version_ok": true,
             "tx_frames": 1841, "rx_frames": 2093, "tx_bytes": 264118,
             "rx_bytes": 903842, "tx_dropped": 2, "rx_dropped": 0,
             "crc_errors": 0, "downlink_dropped": 3},
  "storage": {"available": true, "mounted": true,
              "total": 7340032, "used": 118784, "free": 7221248},
  "http": {"conns": 18, "requests": 64, "reused": 46, "errors": 0, "window": 64,
           "p50": 12, "p95": 41, "max": 903}
}"""

SCAN_FIXTURE = """[
  {"ssid": "HOME-WIFI-2G", "rssi": -57, "secure": true},
  {"ssid": "ChinaNet-Home", "rssi": -68, "secure": true},
  {"ssid": "IFLYTEK-DEMO-lab", "rssi": -74, "secure": true},
  {"ssid": "Free-Guest", "rssi": -83, "secure": false}
]"""

STUB = """<script>
var FIXTURE_STATUS = %s;
var FIXTURE_SCAN = %s;
window.fetch = function (url) {
  var body = String(url).indexOf('/api/scan') >= 0 ? FIXTURE_SCAN : FIXTURE_STATUS;
  return Promise.resolve({
    ok: true,
    status: 200,
    json: function () { return Promise.resolve(JSON.parse(body)); }
  });
};
</script>
""" % (json.dumps(STATUS_FIXTURE), json.dumps(SCAN_FIXTURE))


def extract_literal(path: pathlib.Path, name: str) -> str:
    text = path.read_text(encoding="utf-8")
    match = re.search(name + r'\[\]\s*=\s*R"(\w*)\((.*?)\)\1"', text, re.S)
    if match is None:
        raise SystemExit(f"literal {name} not found in {path}")
    return match.group(2)


def main() -> None:
    outdir = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "docs"
    outdir.mkdir(parents=True, exist_ok=True)

    page = extract_literal(SRC, "kTemplate")
    page = page.replace("@@SSID@@", "IFLYTEK-DEMO")
    page = page.replace("@@IP@@", "192.168.4.1")
    page = page.replace("@@SITE@@", "http://www.iflytek.com")
    # The C5 panel and its two 设备 rows are spliced in by ConfigPage::html()
    # behind #if C5LINK_ENABLED; the preview mirrors the enabled build.
    page = page.replace("@@C5_PANEL@@", extract_literal(SRC, "kC5Panel"))
    page = page.replace("@@C5_ROWS@@", extract_literal(SRC, "kC5Rows"))
    page = page.replace("@@WEB_CARD@@", "")

    marker = page.find("<script>")
    if marker < 0:
        raise SystemExit("no <script> block found in the template")
    page = page[:marker] + STUB + page[marker:]

    icons = re.search(r'const char kIcon\[\]\s*=\s*R"(\w*)\((.*?)\)\1"',
                      SRC.read_text(encoding="utf-8"), re.S)

    (outdir / "config-page.html").write_text(page, encoding="utf-8")
    if icons is not None:
        (outdir / "config-icon.svg").write_text(icons.group(2), encoding="utf-8")
    print(f"wrote {outdir/'config-page.html'} ({len(page)} bytes)")


if __name__ == "__main__":
    main()
