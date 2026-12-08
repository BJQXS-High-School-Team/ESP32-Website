"""找出"声明了、定义了、没人调"的类方法。

与 `dead_export_scan.py`（protocol 导出函数）、`config_knob_scan.py`（没人读的宏）同一类：
写了一半的接口比没写的更危险，因为 docstring 与 README 会把它当成已有的能力。
返回的是**候选**，要人看一眼——有两种正当情况：注册成回调（按函数指针交出去）和
Arduino 风格的重写（框架调用，仓库里没有调用点）。

`include/BuiltinGamesData.h` 这种把整段 JavaScript 装进 raw string 的头文件会让正则
把 JS 里的 `ctx.arcTo(` 当成方法声明，所以扫描前先把 raw string 整体剥掉。

用法：`python -X utf8 tools/dead_method_scan.py`
"""
import io
import os
import re
import sys

DECL = re.compile(
    r'^\s*(?:static\s+|virtual\s+|inline\s+)*[A-Za-z_][\w:<>,\.\* &]*?\b([a-z_][A-Za-z0-9_]*)'
    r'\s*\([^;{)]*\)\s*(?:const)?\s*(?:override)?\s*;\s*$')
RAW = re.compile(r'R"([A-Za-z_]*)\((?:.|\n)*?\)\1"')
SKIP_NAMES = {'if', 'for', 'while', 'switch', 'return', 'sizeof', 'typedef', 'delete', 'new'}


def read_all(root, exts):
    out = {}
    for dirpath, _dirs, files in os.walk(root):
        if '.pio' in dirpath or '__pycache__' in dirpath:
            continue
        for f in files:
            if f.endswith(exts):
                p = os.path.join(dirpath, f)
                try:
                    out[p] = io.open(p, encoding='utf-8', errors='replace').read()
                except OSError:
                    pass
    return out


def main():
    headers = read_all('include', ('.h', '.hpp'))
    body = read_all('src', ('.cpp',))
    tests = read_all('tests/host', ('.cpp',))

    declared = {}
    for p, text in headers.items():
        for line in RAW.sub('', text).splitlines():
            m = DECL.match(line)
            if not m:
                continue
            name = m.group(1)
            if name in SKIP_NAMES or name.startswith('~'):
                continue
            declared.setdefault(name, set()).add(os.path.basename(p))

    src_text = '\n'.join(body.values())
    test_text = '\n'.join(tests.values())
    names = sorted(declared)
    # 一次交替正则（339 个名字逐个扫要 23 s）。
    alt = re.compile(r'\b(' + '|'.join(re.escape(n) for n in names) + r')\s*\(')
    src_hits = set(alt.findall(src_text))
    test_hits = set(alt.findall(test_text))
    rows = []
    for name in names:
        if name in src_hits:
            continue
        rows.append((name, ','.join(sorted(declared[name])), 1 if name in test_hits else 0))

    print('%d method name(s) declared in include/' % len(declared))
    if not rows:
        print('DEAD METHODS OK (0 uncalled)')
        return 0
    print('%d with no call site in src/ (review each: callbacks and overrides look the same):'
          % len(rows))
    for name, homes, tested in rows:
        print('  %-30s %-30s (host tests: %d)' % (name, homes[:30], tested))
    return 0


if __name__ == '__main__':
    sys.exit(main())
