"""README 的配置表与 `include/Config.h` 对不对得上。

配置表是"改了会怎样"的说明书，最容易烂的方式是宏改了值、表没跟上（上一次是
槽大小从 3 MB 改成 4 MiB，五处说错）。这里只比**能机器判的那部分**：表里第二
列写着纯整数或纯字符串的，必须与 `#define` 的值一致；表里写了、`Config.h` 里
没有的宏也要报（改名或删掉之后留下的幽灵）。第二列是中文说明的（比如"由
`CONFIG_LWIP_*` 推出"）不判——那是给人看的，机器判不了。

只读。退出码 0 = 对得上，1 = 有出入。
"""
import io
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

ROW = re.compile(r'^\|\s*`?([A-Z][A-Z0-9_]{2,})`?\s*\|\s*([^|]+?)\s*\|')
DEFINE = re.compile(r'^\s*#define\s+([A-Z][A-Z0-9_]{2,})\s+(.*?)\s*$')


def read(rel):
    with io.open(os.path.join(ROOT, rel), encoding='utf-8') as f:
        return f.read()


def numeric(text):
    """'2500' / '1' / '-3' → int；带引号或带汉字的 → None。"""
    s = text.strip().strip('`').strip()
    if re.fullmatch(r'-?\d+', s):
        return int(s)
    return None


def quoted(text):
    s = text.strip().strip('`').strip()
    m = re.fullmatch(r'"([^"]*)"', s)
    return m.group(1) if m else None


def main():
    cfg = read('include/Config.h')
    defines = {}
    for line in cfg.splitlines():
        m = DEFINE.match(line)
        if not m:
            continue
        name, value = m.group(1), m.group(2)
        # 去掉行尾注释：`#define X 24000   // chars` 的值是 24000。
        value = re.split(r'/\*|//', value, maxsplit=1)[0].strip()
        if value.startswith('(') or value == '':
            continue  # 表达式（比如 (4 * 1024 * 1024)）留给下一次，别猜
        defines[name] = value

    errors = []
    seen_rows = {}
    numeric_rows = 0
    string_rows = 0
    skipped = 0
    unknown = []
    for lineno, line in enumerate(read('README.md').splitlines(), 1):
        m = ROW.match(line)
        if not m:
            continue
        name, cell = m.group(1), m.group(2)
        want_int = numeric(cell)
        want_str = quoted(cell)
        if want_int is None and want_str is None:
            skipped += 1
            continue
        if name in seen_rows:
            errors.append('%d: %s 在表里出现了第二次（第一次在 %d 行）——同一页两个说法，'
                          '读的人不知道信哪个' % (lineno, name, seen_rows[name]))
        seen_rows[name] = lineno
        if name not in defines:
            unknown.append((lineno, name))
            continue
        have = defines[name]
        if want_int is not None:
            numeric_rows += 1
            have_int = numeric(have)
            if have_int is None:
                errors.append('%d: %s 表里写 %d，Config.h 里是 `%s`（不是纯整数）'
                              % (lineno, name, want_int, have))
            elif have_int != want_int:
                errors.append('%d: %s 表里写 %d，Config.h 里是 %d'
                              % (lineno, name, want_int, have_int))
        else:
            string_rows += 1
            have_str = quoted(have)
            if have_str is None:
                errors.append('%d: %s 表里写 "%s"，Config.h 里是 `%s`' % (lineno, name, want_str, have))
            elif have_str != want_str:
                errors.append('%d: %s 表里写 "%s"，Config.h 里是 "%s"'
                              % (lineno, name, want_str, have_str))

    print('README 配置表：%d 行整数、%d 行字符串（%d 行是人话，不判）'
          % (numeric_rows, string_rows, skipped))
    if unknown:
        for lineno, name in unknown:
            print('  README.md:%d 有 `%s`，include/Config.h 里没有这个宏' % (lineno, name))
    for e in errors:
        print('  README.md:%s' % e)
    if errors or unknown:
        print('\n改代码里的值时顺手改表；宏改名/删掉时把表里那行也处理掉。')
        return 1
    print('CONFIG DOC OK (table and Config.h agree on every value that can be checked)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
