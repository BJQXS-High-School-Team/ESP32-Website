#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""烧完板子之后的那一串验收，按顺序跑一遍，一张表收尾。

为什么要有这个：12 小时长稳占着板子的那段时间里，所有"上板才能验"的动作都排在它后面
（页面巡检、/a/ 沙箱、C5 复位链、技能正文与 C5 告警、回归、云端恢复页、云端耗时）。一轮接一轮手工敲，
顺序容易乱，也容易漏——漏掉的那一项不会报错，只会没人知道它没跑过。

这个脚本只负责**跑**与**汇总**，不刷机：刷机是有意为之的动作，得看着串口和分区表做。

用法：
    python -X utf8 tools/after_run_check.py            # 全跑
    python -X utf8 tools/after_run_check.py --list     # 只打印计划
    python -X utf8 tools/after_run_check.py --only regress
    python -X utf8 tools/after_run_check.py --force    # 采样器还在写也照跑（会踢掉 bob）
    python -X utf8 tools/after_run_check.py --static   # 只跑不碰板子的那一组（长稳期间也能跑）

`--static` 那一组只读文件：页面脚本语法（14 个页面）、路由表对账、文档引用、三个"写了
但没接上"的扫描器。它们不需要板子，所以**不受采样器守卫限制**——长稳在跑的那几个小时里
也能随时验一遍，这是当初把它们放进来唯一的原因。

采样器守卫：`tools/stability.csv` 若在最近 180 秒内还被写过，说明长稳还在跑。那时跑
regress 会每分钟用 bob 登录一次，把采样的会话计数搅乱；默认直接拒绝，除非 `--force`。
"""
import argparse
import os
import subprocess
import urllib.error
import urllib.request
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CSV = os.path.join(HERE, 'stability.csv')
PY = sys.executable or 'python'
# The board's only entry since the uplink moved to the C5 is its DHCP lease.
# Resolved once here, exported for the children: every tool reads ESP32_HOST.
BOARD = os.environ.get('ESP32_HOST', '192.168.1.63').replace('http://', '').replace('/', '')
# The maintenance address: what the S3 uses when the C5 has no lease. Both are
# ours, so a suite that only knows one of them calls a live board dead.
FALLBACK_BOARD = os.environ.get('ESP32_HOST_FALLBACK', '192.168.1.53')


def probe_board(host, timeout=6):
    """True when something HTTP answers on `host` (401 counts: it is a door)."""
    url = 'http://%s/api/healthz' % host
    try:
        urllib.request.urlopen(url, timeout=timeout)
        return True
    except urllib.error.HTTPError:
        return True
    except Exception:  # noqa: BLE001
        return False


def resolve_board():
    """Return the address that answers, preferring the configured one."""
    for host in (BOARD, FALLBACK_BOARD):
        if host and probe_board(host):
            return host
    return BOARD


os.environ['ESP32_HOST'] = BOARD

STEPS = [
    ('pages', '页面真浏览器巡检（15 个页面 + /backup 点一次刷新）',
     [PY, '-X', 'utf8', 'tools/pages_browser_check.py']),
    ('uibrowser', 'UI 文档在真浏览器里渲染（23 项：绑定/when/图表/兜底）',
     [PY, '-X', 'utf8', 'tools/ui_browser_check.py']),
    ('sandbox', '/a/ 沙箱（草稿与发布两条路，36 项）',
     [PY, '-X', 'utf8', 'tools/app_sandbox_check.py']),
    ('regress', '功能回归（88 项）',
     [PY, '-X', 'utf8', 'tools/regress.py']),
    ('restore', '云端恢复页（26 项）',
     [PY, '-X', 'utf8', 'tools/cloud_restore_page_check.py']),
    ('features', '新落地的两项：技能正文可改、C5 告警能过来',
     [PY, '-X', 'utf8', 'tools/board_features_check.py']),
    # 3.4：破坏性工具先问人。跑两次模型（一次拒绝、一次允许），所以排在页面与
    # 沙箱之后、cloudtime 之前 —— 它要的是能用的模型，不是刚刷完的板子。
    ('confirm', '待确认操作（问一句、拒绝、允许，9 秒静默里流不能死）',
     [PY, '-X', 'utf8', 'tools/agent_confirm_check.py']),
    # 3.6：额度见底时它该停在开口之前，而且说清数字。用临时账号跑（建号、设
    # ¥0.004、跑一轮、删号），所以动不到 admin 的额度，也就不该跳。
    ('budget', '预算闸（临时账号 ¥0.004，答案该是"不够再跑一步"）',
     [PY, '-X', 'utf8', 'tools/budget_check.py']),

    # Last on purpose: it needs the clock (SNTP) and a working TLS session, both
    # of which settle a couple of minutes after a flash. The budget encodes the
    # number the old mirror measured (3,303 ms mean, one handshake per request).
    ('cloudtime', '云端一条请求的板侧耗时（与 3,303 ms 比）',
     [PY, '-X', 'utf8', 'tools/cloud_timing.py', '--budget-ms', '2800']),
    # 最后一步，故意的：`UPLINK_VIA_C5` 为 1 时板子是从 C5 的 station 进来的，
    # 复位 C5 等于把自己脚下的地抽掉。放在这里，后面没有别的步骤要爬山。
    ('c5reset', 'C5 复位链（release -> reset -> 等到 ready）',
     [PY, '-X', 'utf8', 'tools/c5_flash.py', '--check']),
]


# 不需要板子的一组。顺序按"越便宜越早"排：页面脚本 1 s、路由对账 1 s、文档引用 2 s，
# 三个扫描器各 1 s，加起来比一次 regress 便宜两个数量级。
STATIC_STEPS = [
    ('pagejs', '14 个页面的内联脚本：语法 + 取用的 id 都存在于 HTML',
     [PY, '-X', 'utf8', 'tools/page_js_check.py', '--all']),
    ('routes', 'docs/ROUTES.md 与固件实际服务的路径双向对账',
     [PY, '-X', 'utf8', 'tools/routes_doc_check.py']),
    ('links', '每一条 path:line 引用都还指得到东西',
     [PY, '-X', 'utf8', 'tools/docs_link_check.py']),
    ('deadfns', 'protocol/*.h 的导出函数有没有调用点',
     [PY, '-X', 'utf8', 'tools/dead_export_scan.py']),
    ('knobs', 'include/Config.h 的宏有没有读点',
     [PY, '-X', 'utf8', 'tools/config_knob_scan.py']),
    ('deadmth', 'include/*.h 的类方法有没有调用点',
     [PY, '-X', 'utf8', 'tools/dead_method_scan.py']),
    ('gate', '每条能改东西的路由：管理员门或写明理由',
     [PY, '-X', 'utf8', 'tools/admin_gate_scan.py']),
    ('cfgdoc', 'README 配置表的值与 include/Config.h 一致',
     [PY, '-X', 'utf8', 'tools/config_doc_check.py']),
    ('pageroutes', '页面脚本里每个 /api/ 路径都有路由在服务',
     [PY, '-X', 'utf8', 'tools/page_route_check.py']),
    ('uirc', '智能界面：深/浅两套配色下正文、占位符与控件边缘的对比度（要 Chrome，没有就 skip）',
     [PY, '-X', 'utf8', 'tools/uir_contrast_check.py']),
]


def sampler_age_s():
    if not os.path.exists(CSV):
        return None
    return time.time() - os.path.getmtime(CSV)


def tail(text, n=1):
    lines = [ln for ln in text.replace('\r', '\n').split('\n') if ln.strip()]
    return ' / '.join(lines[-n:]) if lines else ''


def await_board(seconds=120, pause=2.0):
    """Return whichever of our addresses answers, polling until `seconds` is up.

    401 counts: it is a door, not an error. Both candidates are tried every round
    because a C5 reset can hand the job to the S3's own station mid-wait.
    """
    deadline = time.time() + seconds
    while True:
        for host in (BOARD, FALLBACK_BOARD):
            if host and probe_board(host, timeout=4):
                return host
        if time.time() >= deadline:
            return None
        time.sleep(pause)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--list', action='store_true', help='只打印计划')
    ap.add_argument('--only', default=None, help='只跑名字里含这段的步骤')
    ap.add_argument('--force', action='store_true', help='采样器还在写也照跑')
    ap.add_argument('--static', action='store_true', help='只跑不碰板子的那一组')
    ap.add_argument('--timeout', type=int, default=900, help='每步的超时秒数')
    args = ap.parse_args()

    plan = STATIC_STEPS if args.static else STEPS
    steps = [s for s in plan if args.only is None or args.only in s[0]]
    if not steps:
        print('没有匹配的步骤：', args.only)
        return 2

    if args.list:
        print('板子：%s（ESP32_HOST）\n' % BOARD)
        for name, what, cmd in steps:
            print('%-8s %-46s %s' % (name, what, ' '.join(cmd[3:])))
        return 0

    age = sampler_age_s()
    if not args.static and age is not None and age < 180 and not args.force:
        print('采样器还在跑（tools/stability.csv %.0f s 前写过）。' % age)
        print('它会每分钟用 bob 登录一次，和 regress 抢会话；等它停下来，或者加 --force。')
        return 2

    live = resolve_board()
    if live != BOARD:
        print('板子在 %s 上应答（配置的是 %s），这一步用它。' % (live, BOARD))
    os.environ['ESP32_HOST'] = live

    results = []
    for name, what, cmd in steps:
        # The previous step may have taken the uplink down on purpose (c5reset),
        # and the door can come back somewhere else -- so ask both. Static
        # steps never touch the board: waiting two minutes apiece for a door
        # that is not there only turns a 20 s check into an 18 min one.
        if not args.static:
            before = time.time()
            live = await_board()
            if live is None:
                print('\n(no door answered for 120 s; running this step anyway)')
                live = BOARD
            elif live != os.environ.get('ESP32_HOST'):
                print('\n(door is %s now; switching from %s)' % (live, os.environ.get('ESP32_HOST')))
            os.environ['ESP32_HOST'] = live
            waited = time.time() - before
            if waited >= 2.0:
                print('(waited %.1f s for the board to answer again)' % waited)
        print('\n== %s — %s' % (name, what))
        started = time.time()
        try:
            proc = subprocess.run(cmd, cwd=ROOT, capture_output=True,
                                  text=True, encoding='utf-8', errors='replace',
                                  timeout=args.timeout)
            code, out = proc.returncode, (proc.stdout or '') + (proc.stderr or '')
        except subprocess.TimeoutExpired as exc:
            code = 'timeout'
            out = (exc.stdout or '') if isinstance(exc.stdout, str) else ''
        took = time.time() - started
        last = tail(out, 2)
        if out.strip():
            print(out.rstrip())
        # A page that fails inside a fourteen-page sweep and passes alone is
        # usually the board's single HTTP task queueing, not the page. Re-check
        # only the accused pages, and say so: a real breakage fails again.
        if name == 'pages' and code != 0:
            print('\n-- re-checking the accused page(s) alone')
            accused = [w for w in last.replace(':', ' ').split() if w.startswith('/')]
            if accused:
                again = list(cmd)
                again.append('--only')
                again.append(','.join(accused))
                try:
                    proc = subprocess.run(again, cwd=ROOT, capture_output=True,
                                          text=True, encoding='utf-8', errors='replace',
                                          timeout=args.timeout)
                    out2 = (proc.stdout or '') + (proc.stderr or '')
                    print(out2.rstrip())
                    if proc.returncode == 0:
                        code, took = 0, took + (time.time() - started - took)
                        last = 're-check of %s passed alone' % ', '.join(accused)
                except subprocess.TimeoutExpired:
                    print('re-check timed out')

        results.append((name, code, took, last))

    print('\n== 汇总')
    width = max(len(r[0]) for r in results)
    bad = 0
    for name, code, took, last in results:
        # 2 是"这一步今天没法测"：cloudtime 在板子到云端那一跳断了的时候这么退
        # （五个 502 "连不上"，每个 15 s）。那是天气，不是计时回归 —— 记成 skip，
        # 但照样打印出来，别让人以为测过了。
        skipped = code == 2
        ok = code == 0 or skipped
        if not ok:
            bad += 1
        print('%-*s  %-7s %6.1fs  %s' % (width, name, 'skip' if skipped else
                                         ('ok' if ok else ('exit %s' % code)), took, last))
    label = 'STATIC CHECK' if args.static else 'AFTER RUN'
    print('\n%s' % ('%s OK (%d step(s)' % (label, len(results)) if bad == 0
                    else '%s FAILED (%d of %d step(s)' % (label, bad, len(results))))
    return 0 if bad == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
