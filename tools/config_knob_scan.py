"""找出 `include/Config.h` 里没人读的宏。

一个没人读的 `#define` 比缺一个更糟：`README.md` 的配置表会把它写成"改了有用"。
2026-12-09 这一遍扫出 11 个，其中 `AI_AGENT_STEP_TIMEOUT_MS` 被写成"单步上限 60 s"，
而代码里根本没有单步超时；`CLOUD_NAME_MAX`、`WEB_PROXY_CACHE_MS` 同理。

统计范围：`src/`、`protocol/`、`firmware/`、`tools/`、`include/`（Config.h 自己除外），
外加 `tests/` 单独计数——只在测试里出现的宏在固件里也是死的。

用法：`python -X utf8 tools/config_knob_scan.py`
有死宏时退出码 1。
"""
import io
import os
import re
import sys

ROOTS = ['src', 'protocol', 'firmware', 'tools', 'include']
TESTS = 'tests'
EXTS = ('.c', '.cpp', '.h', '.hpp', '.py', '.js', '.html', '.md')

DEFINE = re.compile(r'^#define\s+([A-Z][A-Z0-9_]*)\s+(.+)$', re.M)


def read_all(roots):
    out = {}
    for root in roots:
        for dirpath, _dirs, files in os.walk(root):
            if '.pio' in dirpath or '__pycache__' in dirpath:
                continue
            for f in files:
                if not f.endswith(EXTS):
                    continue
                p = os.path.join(dirpath, f)
                try:
                    out[p] = io.open(p, encoding='utf-8', errors='replace').read()
                except OSError:
                    pass
    return out


def main():
    sources = read_all(ROOTS)
    tests = read_all([TESTS])
    cfg = io.open('include/Config.h', encoding='utf-8', errors='replace').read()
    defines = DEFINE.findall(cfg)

    # 一次交替正则数完所有宏（143 个宏逐个扫要 26 s，这样 0.2 s）。
    # Config.h 自己那份要从文本里去掉，否则每个宏都会数到自己。
    fw_text = '\n'.join(t for p, t in sources.items() if not p.endswith('Config.h'))
    test_text = '\n'.join(tests.values())
    names = [name for name, _value in defines]
    alt = re.compile(r'\b(' + '|'.join(re.escape(n) for n in names) + r')\b')
    fw_hits = set(alt.findall(fw_text))
    test_hits = set(alt.findall(test_text))

    dead = []
    for name, value in defines:
        if name not in fw_hits:
            dead.append((name, value.strip()[:48], 1 if name in test_hits else 0))

    print('%d #define(s) in include/Config.h' % len(defines))
    if not dead:
        print('CONFIG KNOBS OK (0 unread)')
        return 0
    print('%d read nowhere outside Config.h:' % len(dead))
    for name, value, tested in dead:
        print('  %-36s %-48s (tests: %d)' % (name, value, tested))
    return 1


if __name__ == '__main__':
    sys.exit(main())
