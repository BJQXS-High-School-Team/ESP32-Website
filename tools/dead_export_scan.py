"""找出 `protocol/*.h` 里导出了、却没有任何固件代码调用的函数。

2026 年 12 月两次最有价值的发现都是同一个形状：「声明了、实现了、没人调」——
`SystemMonitor::noteAiCache()`（缓存命中率永远不显示）和 `ota_status`/`ota_pull`
（模型看不到、权限检查还被 `index < 0` 跳过）。这个脚本就是那个检查的常驻版本。

调用点统计范围：`src/`、`protocol/`、`firmware/`（宿主测试单独计数——只被测试调用的
函数在固件里仍然是死的）。声明本身的头文件不算调用。

用法：`python -X utf8 tools/dead_export_scan.py`
有死函数时退出码 1，方便挂在别的检查后面。
"""
import io
import os
import re
import sys

ROOTS = ['src', 'protocol', 'firmware']
TEST_ROOT = 'tests/host'

DECL = re.compile(
    r'^(?:extern\s+)?"?[A-Za-z_][\w \*]*?\b([a-z_][a-z0-9_]*)\s*\([^;{]*\)\s*;\s*$')
SKIP = {'if', 'for', 'while', 'switch', 'return', 'sizeof', 'typedef'}


def read_sources(roots):
    out = {}
    for root in roots:
        for dirpath, _dirs, files in os.walk(root):
            if '.pio' in dirpath or '__pycache__' in dirpath:
                continue
            for f in files:
                if not f.endswith(('.c', '.cpp', '.h', '.hpp')):
                    continue
                p = os.path.join(dirpath, f)
                try:
                    out[p] = io.open(p, encoding='utf-8', errors='replace').read()
                except OSError:
                    pass
    return out


def main():
    sources = read_sources(ROOTS + [TEST_ROOT])

    declared = {}
    for p, text in sources.items():
        if not (p.startswith('protocol') and p.endswith('.h')):
            continue
        for line in text.splitlines():
            line = line.strip()
            if not line.endswith(';') or '(' not in line:
                continue
            m = DECL.match(line)
            if not m:
                continue
            name = m.group(1)
            if name in SKIP or name.isupper():
                continue
            declared.setdefault(name, p)

    # 一次交替正则数完所有名字（逐个各扫一遍全仓库要 25 s，这样 0.3 s）。
    # "调用点"= src/ firmware/ 的正文，或者另一份 protocol 头文件里的引用；
    # 声明它自己的那份头文件当然会出现这个名字，不能算。
    names = sorted(declared)
    alt = re.compile(r'\b(' + '|'.join(re.escape(n) for n in names) + r')\b')
    body_text = '\n'.join(t for p, t in sources.items()
                           if not p.startswith(TEST_ROOT) and not p.endswith('.h'))
    header_hits = {p: set(alt.findall(t)) for p, t in sources.items()
                   if p.startswith('protocol') and p.endswith('.h')}
    test_text = '\n'.join(t for p, t in sources.items() if p.startswith(TEST_ROOT))

    called = set(alt.findall(body_text))
    for p, hits in header_hits.items():
        for name in hits:
            if declared.get(name) != p:
                called.add(name)
    test_hits = set(alt.findall(test_text))

    dead = []
    for name in names:
        if name in called:
            continue
        dead.append((name, declared[name], 1 if name in test_hits else 0))

    print('%d exported function(s) in protocol/*.h' % len(declared))
    if not dead:
        print('DEAD EXPORTS OK (0 uncalled)')
        return 0
    print('%d never called from firmware:' % len(dead))
    for name, home, tested in dead:
        print('  %-34s declared %-28s (host test call sites: %d)' % (name, home, tested))
    return 1


if __name__ == '__main__':
    sys.exit(main())
