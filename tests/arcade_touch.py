"""Offline tablet checks. Run with python tests/arcade_touch.py and Playwright Chromium."""
import os
from pathlib import Path
import re
import runpy
from urllib.parse import urlsplit

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
ORIGIN = "http://arcade.test"
START = {
    "block-fall": "#startBtn", "crypt-run": "#go", "duel-c4": "#joinBtn",
    "duel-memory": "#join", "duel-pool": "#go", "duel-tug": "#join",
    "gravity-well": ".cta", "lantern-run": "#go", "neon-break": "#ov .cta",
    "neon-drift": "#start", "orbital-siege": "#start", "pipe-works": "#start",
    "pulse-grid": "#startBtn", "stack-tower": "#start",
}


def fixtures():
    gen = runpy.run_path(str(ROOT / "tools/gen_builtin_games.py"))
    wrapper = (ROOT / "src/PlayPage.cpp").read_text(encoding="utf8")
    css = re.search(r'kFrameCss\[\] = R"CSS\((.*?)\)CSS"', wrapper, re.S).group(1)
    pages = {}
    for name in START:
        path = ROOT / "games" / (name + ".html")
        assert path.stat().st_size <= gen["MAX_PAGE_BYTES"], path
        pages["/" + name] = (
            '<meta name="viewport" content="width=device-width,initial-scale=1">'
            '<style>body{margin:0}' + css + '</style>'
            '<a class="play-exit" href="/play">返回街机厅</a>'
            '<div class="play-stage"><iframe src="/' + name + '/raw"></iframe></div>')
        pages["/" + name + "/raw"] = gen["tablet_game"](name, path.read_text(encoding="utf-8-sig"))
    return pages


def exercise(page, game, name):
    if name == "duel-memory":
        cards = game.locator("#board .card")
        assert cards.count() == 16
        game.wait_for_selector("#board:not(.deal)")
        assert cards.evaluate_all("""cards => cards.every(c => {
          const r = c.getBoundingClientRect();
          return r.width >= 42 && Math.abs(r.width - r.height) < 1 &&
              c.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2));
        })""")
        cards.first.tap()
        game.wait_for_selector("#board .card.open")
    elif name == "duel-tug":
        game.locator("#tapBtn").tap()
        game.wait_for_function("document.querySelector('#myTaps').textContent === '1'")
    elif name == "duel-c4":
        game.locator("#soloBtn").tap()
        game.wait_for_selector("#intro", state="hidden")
        game.locator("#board").tap()
        game.wait_for_function("document.querySelector('#turnTxt').textContent.includes('P2')")
    elif name == "duel-pool":
        game.wait_for_function("window.__duel.G().offline")
        # Drag left from the displayed cue ball. In table coordinates it moves up.
        x, y = game.evaluate("""() => {
          const b=__duel.B(), c=__duel.ball(0);
          return [b.x+b.w/2+b.y+b.h/2-c.y, b.y+b.h/2+c.x-b.x-b.w/2];
        }""")
        if page.viewport_size["width"] == 834:
            # No touchMove at all on the short tablet.
            page.touchscreen.tap(x-90, y)
        else:
            cdp = page.context.new_cdp_session(page)
            for event, points in (("touchStart", [{"x": x, "y": y}]),
                                  ("touchMove", [{"x": x-90, "y": y}]), ("touchEnd", [])):
                cdp.send("Input.dispatchTouchEvent", {"type": event, "touchPoints": points})
            cdp.detach()
        game.wait_for_function("Math.abs(__duel.ball(0).vx)<5 && __duel.ball(0).vy<0")
    elif name == "pulse-grid":
        game.wait_for_selector("#start", state="hidden")
        canvas = game.locator("#cv").bounding_box()
        track = min(canvas["width"] * .72, 600)
        for lane in range(4):
            x = canvas["width"]/2 + (lane - 1.5) * track/4
            page.touchscreen.tap(x, canvas["height"] - 42)
    elif name == "neon-break":
        game.wait_for_selector("#ov", state="hidden")
    elif name == "pipe-works":
        # On a random first board the inlet always has a tile in the top row.
        box = game.locator("#cv").bounding_box()
        w, h = box["width"], box["height"]
        size = min(0.58*w - 24, h - 92)
        for col in range(5):
            page.touchscreen.tap(box["x"] + w*.29 + (col-2)*size/5,
                                 box["y"] + h/2 - size*.4)
            if game.locator("#mv").text_content() == "1":
                break
        else:
            raise AssertionError("No first-row pipe rotated")
    elif name == "block-fall":
        game.locator('[data-act="drop"]').tap()
        game.locator("#pauseBtn").tap()
        game.locator("#resumeBtn").tap()
    elif name == "gravity-well":
        for direction in ("-1", "1"):
            button = game.locator('.steer[data-dir="' + direction + '"]')
            box = button.bounding_box()
            page.mouse.move(box["x"]+box["width"]/2, box["y"]+box["height"]/2)
            page.mouse.down()
            assert button.get_attribute("aria-pressed") == "true"
            page.mouse.up()
            assert button.get_attribute("aria-pressed") == "false"
        game.locator("#flip").tap()
    elif name == "orbital-siege":
        for selector in ("#orbL", "#orbR"):
            game.locator(selector).tap()


def main():
    pages = fixtures()

    def serve(route):
        url = urlsplit(route.request.url)
        if url.hostname == "arcade.test" and url.path in pages:
            route.fulfill(content_type="text/html; charset=utf-8", body=pages[url.path])
        else:
            route.fulfill(status=404, json={})  # Exercise local practice modes.

    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=os.getenv("CHROMIUM"))
        for width, height, scale in ((834, 360, 1), (960, 600, 2)):
            for name, selector in START.items():
                page = browser.new_page(viewport={"width": width, "height": height},
                                        is_mobile=True, has_touch=True, device_scale_factor=scale)
                page.set_default_timeout(5000)
                page.route("**/*", serve)
                errors = []
                page.on("pageerror", lambda error: errors.append(str(error)))
                print(width, name, flush=True)
                page.goto(ORIGIN + "/" + name)
                game = page.frames[-1]
                assert game.evaluate("innerWidth") == width - 44
                start = game.locator(selector)
                start.wait_for()
                page.wait_for_timeout(400)  # Title transitions and the offline room probe
                box = start.bounding_box()
                assert box["y"] >= 0 and box["y"] + box["height"] <= height + 1, box
                # Animated buttons never settle sufficiently for Locator.tap().
                assert start.evaluate("""e => {
                  const r = e.getBoundingClientRect();
                  return e.contains(document.elementFromPoint(r.x+r.width/2, r.y+r.height/2));
                }"""), name
                if name == "neon-break":
                    page.touchscreen.tap(box["x"] + box["width"]/2, box["y"] + box["height"]/2)
                else:
                    start.tap()
                exercise(page, game, name)
                assert not errors, errors
                page.close()
        browser.close()


if __name__ == "__main__":
    main()
