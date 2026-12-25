"""Run with python tests/workspace_touch.py (C++20, Playwright, Chromium).

Build the actual firmware page generators with a fake session. App bodies
are placeholders: this exercises the workspace, not hardware or services.
"""
from pathlib import Path
import gzip
import os
import subprocess
import tempfile
from urllib.parse import parse_qs, urlsplit, unquote
import zlib

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
MAIN = r"""
#include "DesktopPage.h"
#include "UiKit.h"
#include "HtmlLibrary.h"
#include <fstream>
int main() {
    std::ofstream("user") << DesktopPage::html(false).c_str();
    std::ofstream("admin") << DesktopPage::html(true).c_str();
    std::ofstream("shell.js") << UiKit::script();
    std::ofstream("apps") << "<!doctype html><html><head><meta charset='utf-8'>"
        << UiKit::head().c_str() << "</head><body>" << htmlLibrary << "</body></html>";
    std::ofstream("ui.css") << UiKit::css();
    std::ofstream("shell") << "<!doctype html><html><head><meta charset='utf-8'>"
        << UiKit::head().c_str() << "</head><body>"
        << UiKit::shell("/ai", "对话", "").c_str()
        << "</main></div></div><script src='/shell.js'></script></body></html>";
}
"""


def build(tmp):
    (tmp / "main.cpp").write_text(MAIN, encoding="utf8")
    (tmp / "UserService.h").write_text("""
constexpr int AUTH_ROLE_ADMIN = 1;
namespace UserService { int currentUser(){return 1;} int role(int){return 1;} }
""")
    subprocess.run([
        os.getenv("CXX", "g++"), "-std=c++20", "-DNATIVE_TEXT_HOST_TEST",
        "-I.", "-I", ROOT / "include", ROOT / "src/DesktopPage.cpp",
        ROOT / "src/UiKit.cpp", "main.cpp", "-o", "render"
    ], cwd=tmp, check=True)
    subprocess.run([tmp / "render"], cwd=tmp, check=True)


def check(tmp, playwright):
    browser = playwright.chromium.launch(executable_path=os.getenv("CHROMIUM"))
    page = browser.new_page(viewport={"width": 834, "height": 360},
                            is_mobile=True, has_touch=True,
                            user_agent="Mozilla/5.0 (Linux; Android 9; Tablet; wv) Chrome/80.0 Mobile")
    errors = []
    page.on("pageerror", lambda error: errors.append(str(error)))
    origin = "http://workspace.test/"

    packed = (ROOT / "vendor/blackmi/blackmi.html.gz").read_bytes()
    builtin = gzip.decompress(packed)
    uploads = {}

    def serve(route):
        path = route.request.url.split("?")[0].removeprefix(origin)
        if path == "api/html":
            args = parse_qs(urlsplit(route.request.url).query)
            if args.get("action") == ["list"]:
                route.fulfill(json=[[k, v["label"], v["icon"]] for k, v in uploads.items() if k != 0])
                return
            key = int(args["id"][0])
            if key == 0 and key not in uploads:
                assert route.request.method == "GET"
                if args.get("action") == ["info"]:
                    route.fulfill(json=dict(size=len(packed), crc=zlib.crc32(packed), builtin=True))
                else:
                    route.fulfill(body=builtin, content_type="text/plain")
                return
            if route.request.method == "PUT":
                data = route.request.post_data_buffer
                crc = zlib.crc32(data)
                assert int(args["crc"][0]) == crc and 1 <= key <= 7
                uploads[key] = dict(label=args["label"][0], icon=int(args["icon"][0]),
                                    size=len(data), crc=crc, data=data)
                route.fulfill(json={})
            elif args.get("action") == ["info"]:
                meta = dict(uploads.get(key, {"size": 0}))
                meta.pop("data", None)
                route.fulfill(json=dict(meta, admin=True))
            else:
                route.fulfill(body=uploads[key]["data"], content_type="text/plain")
        elif path == "play/archers":
            route.fulfill(content_type="text/html", body=(
                '<meta name="viewport" content="width=device-width,initial-scale=1">'
                '<iframe sandbox="allow-scripts" src="/play/archers/raw" '
                'style="position:fixed;top:0;left:0;width:calc(100% - 44px);height:100%;border:0"></iframe>'))
        elif path == "play/archers/raw":
            route.fulfill(path=ROOT / "games/embedded/archers.html", content_type="text/html")
        elif path == "api/status":
            route.fulfill(json={})
        elif path in ("user", "admin", "shell", "shell.js", "ui.css", "apps"):
            mime = {"shell.js": "text/javascript", "ui.css": "text/css"}
            route.fulfill(path=tmp / path, content_type=mime.get(path, "text/html"))
        else:
            route.fulfill(body="<p>App</p>", content_type="text/html")

    page.route("**/*", serve)
    cdp = page.context.new_cdp_session(page)

    def swipe(x, y, step=17):
        for index in range(9):
            cdp.send("Input.dispatchTouchEvent", {
                "type": "touchMove" if index else "touchStart",
                "touchPoints": [{"x": x, "y": y - step * index}]
            })
            page.wait_for_timeout(22)
        cdp.send("Input.dispatchTouchEvent", {"type": "touchEnd", "touchPoints": []})

    for role, count in (("user", 9), ("admin", 11)):
        page.goto(origin + role)
        assert page.locator(".desk-shortcuts a").count() == count
        assert page.evaluate("desktopContent.scrollHeight <= desktopContent.clientHeight")
    assert page.evaluate("scrollY > 0 && scrollY + innerHeight < document.documentElement.scrollHeight")
    page.tap("#deskStart")
    menu = page.locator(".desk-menu").bounding_box()
    swipe(menu["x"] + 80, menu["y"] + menu["height"] - 30)
    page.wait_for_function("deskLauncher.open && document.querySelector('.desk-menu').scrollTop > 0")
    page.tap("#deskStart")
    page.wait_for_selector(".desk-menu", state="hidden", timeout=2000)
    for _ in range(4):
        page.tap('.desk-shortcuts a[href="/ai"]')
        page.tap('.front [data-action="max"]')
        assert page.locator(".desk-window.front.max").count() == 1
        page.tap('.front [data-action="max"]')
        page.tap('.front [data-action="min"]')
        page.tap(".desk-task")
        assert page.locator(".front .win-caption").is_visible()
        page.tap("#homeLink")
        page.tap('.desk-shortcuts a[href="/monitor"]')
        page.tap('.front [data-action="close"]')
        page.wait_for_selector("body:not(.working)")
        assert page.evaluate("workspaceStats.frames") == 1
    page.evaluate("localStorage.setItem('ui-side','collapsed')")
    page.goto(origin + "shell")
    page.tap("#drawerBtn")
    page.wait_for_selector(".nav-t")
    page.wait_for_timeout(180)
    swipe(110, 300)
    page.wait_for_function("document.querySelector('.side-inner').scrollTop > 0")
    page.touchscreen.tap(420, 160)
    page.wait_for_selector(".drawer-backdrop", state="hidden", timeout=2000)
    page.tap("#drawerBtn")
    page.wait_for_selector(".drawer-backdrop")
    page.evaluate("window.dispatchEvent(new Event('pageshow'))")
    page.wait_for_selector(".drawer-backdrop", state="hidden")
    page.evaluate("document.querySelector('main').style.minHeight='1800px'")
    swipe(410, 280)
    page.wait_for_function("document.body.scrollTop > 40", timeout=2000)
    page.wait_for_timeout(500)
    before = page.evaluate("document.body.scrollTop")
    swipe(410, 90, -17)
    page.wait_for_function("prev => document.body.scrollTop < prev", arg=before, timeout=2000)
    assert page.evaluate("scrollY > 0 && scrollY + innerHeight < document.documentElement.scrollHeight")
    # Use the real upload form, a mock device endpoint and an exact 460 KiB payload.
    page.goto(origin + "admin")
    page.locator('.desk-menu a[href="/apps"]').evaluate("link => link.click()")
    editor = page.frame_locator(".desk-window.front iframe")
    editor.locator("#library summary").click()
    editor.locator("#htmlAdmin").wait_for()
    payload = '<!doctype html><p id="result">启动成功</p>'.encode().ljust(460 * 1024)
    editor.locator("#htmlFile").set_input_files(
        {"name": "sample.html", "mimeType": "text/html", "buffer": payload})
    editor.locator("#htmlLabel").fill("示例")
    page.once("dialog", lambda dialog: dialog.accept())
    editor.locator('[data-op="put"]').click()
    editor.locator("#htmlNote").get_by_text("471040 B").wait_for()
    assert uploads[1]["data"] == payload and unquote(uploads[1]["label"]) == "示例"
    page.tap("#homeLink")
    shortcut = page.locator('.desk-shortcuts a[href="/apps#run1"]')
    shortcut.wait_for()
    assert shortcut.inner_text().strip() == "示例"
    page.evaluate("window.dispatchEvent(new Event('workspace:catalog'))")
    page.wait_for_load_state("networkidle")
    assert shortcut.count() == 1
    assert page.evaluate("desktopContent.scrollHeight <= desktopContent.clientHeight")
    page.goto(origin + "user")
    shortcut.wait_for()
    assert page.locator(".desk-shortcuts a").count() == 10
    assert page.evaluate("desktopContent.scrollHeight <= desktopContent.clientHeight")
    shortcut.click()
    page.frame_locator("iframe").locator("#result").wait_for()
    assert page.locator("iframe").get_attribute("sandbox") == "allow-scripts"
    # Slot zero is a top-level shortcut. Test the bundled client and an override.
    page.goto(origin + "user")
    page.tap('.desk-shortcuts a[href="/apps#run0"]')
    page.frame_locator("iframe").get_by_text("热点联机", exact=True).first.wait_for(timeout=5000)
    assert page.locator("iframe").get_attribute("sandbox") == "allow-scripts"
    assert page.locator("#htmlAdmin").is_hidden()
    # Exercise paging without lateral motion, including pre-installed clients.
    demo = (b'<p id="custom">installed</p><div class="ghand" style="width:160px;overflow:auto">'
            b'<div style="width:500px;height:48px"></div></div>')
    uploads[0] = dict(data=demo, size=len(demo), crc=zlib.crc32(demo))
    page.goto(origin + "admin")
    page.tap('.desk-shortcuts a[href="/apps#run0"]')
    page.frame_locator("iframe").locator("#custom").wait_for(timeout=5000)
    page.get_by_role("button", name="向右翻页").tap()
    page.frames[-1].wait_for_function("document.querySelector('.ghand').scrollLeft>0")
    page.get_by_role("button", name="向左翻页").tap()
    page.frames[-1].wait_for_function("document.querySelector('.ghand').scrollLeft===0")
    # Verify the new shortcut, the short viewport and switching out of a partial draft.
    page.goto(origin + "user")
    page.tap('.desk-shortcuts a[href="/play/archers"]')
    game = page.frame_locator("iframe")
    game.locator('[data-tab="team"]').tap()
    start = game.locator("#startBtn")
    assert start.is_disabled() and game.locator("audio").count() == 0
    assert game.locator("#tmRoles [data-tm]").count() == 10
    for mode in ("pvp", "pve"):
        game.locator('[data-tab="' + mode + '"]').tap()
        assert start.is_enabled()
        assert game.locator("#menu .panel").evaluate("p => p.scrollHeight <= p.clientHeight + 1")
        start.tap()
        pad = game.locator("#aimPad")
        pad.wait_for(timeout=2500)
        game.locator('[aria-label="提高角度"]').tap()
        assert game.locator("#tapAngle").text_content() == "角度 43°"
        game.locator("#tapPower").tap()
        assert game.locator("#tapPower").text_content() != "力度 85%"
        game.locator("#tapFire").tap()
        pad.wait_for(state="hidden", timeout=1500)
        game.locator("#quitBtn").tap()
        assert pad.is_hidden()
        game.locator("#menu").wait_for()
    # File previewers may render the initial HTML without running scripts.
    static = browser.new_page(viewport={"width": 1024, "height": 560},
                              java_script_enabled=False)
    static.route("**/*", serve)
    static.goto(origin + "user")
    assert static.locator(".vista svg").first.is_visible()
    assert static.locator(".desk-shortcuts [data-art]").count() == 9
    assert static.locator("#deskStart").is_visible()
    static.close()
    assert not errors, errors
    browser.close()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory, sync_playwright() as pw:
        build(Path(directory))
        check(Path(directory), pw)
        print("Workspace touch checks passed")