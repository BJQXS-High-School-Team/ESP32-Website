import io

p = 'ROADMAP.md'
s = io.open(p, encoding='utf-8', newline='').read()

# --- 1.8: the measured table ---
old18 = '| 1.8 | \u6027\u80fd\u57fa\u51c6 | SDIO 4-bit \u591a\u4e2a\u65f6\u949f\u6863\u4f4d\u4e0b\u7684\u5410\u5410/\u5ef6\u8fdf\u8868\uff08\u771f\u5b9e\u6570\u5b57\uff09 | 1.4 |'
new18 = (
    '| 1.8 | \u6027\u80fd\u57fa\u51c6 | **\u6709\u771f\u5b9e\u6570\u5b57\u4e86\uff082026-12-08\uff0c\u4f46\u53ea\u6709 1-bit 20 MHz \u8fd9\u4e00\u4e2a\u6863\u4f4d\uff09**\uff1a'
    '\u65b0\u589e `GET /api/net/bench?url=\u2026&egress=c5|default&bytes=N`\uff08\u548c `/api/c5/fetch` \u540c\u4e00\u6761\u8def\uff0c'
    '\u533a\u522b\u53ea\u5728\u4e8e\u4e0d\u63d0\u524d\u505c\u5728\u54cd\u5e94\u5934\uff0c\u4e00\u76f4\u8bfb\u5230 N \u5b57\u8282\uff09\u4e0e '
    '`tools/throughput_check.py`\uff08\u672c\u673a\u8d77\u4e00\u4e2a `/<n>` \u7684\u5bf9\u7aef\uff0c\u8bfb\u5b8c\u62a5 bytes/ms/kB/s\uff0c'
    '\u5e76\u7528\u5bf9\u7aef\u65e5\u5fd7\u6838\u5bf9\u771f\u6b63\u7684\u6e90\u5730\u5740\uff09\u3002**\u5b9e\u6d4b**\uff0864 KiB \u6b63\u6587\uff0c'
    '\u540c\u4e00\u6761 LAN\uff09\uff1a`default` **243 ms / 269.6 kB/s**\uff08\u5bf9\u7aef\u770b\u5230 `192.168.1.53`\uff09\u3001'
    '`c5`\uff08\u7ecf C5 \u4e2d\u7ee7\uff09**524 ms / 125.0 kB/s**\uff08\u5bf9\u7aef\u770b\u5230 `192.168.1.63`\uff09\uff0c'
    '\u5c0f\u8bf7\u6c42\u5ef6\u8fdf\u4e2d\u4f4d\u6570 `default` 27 ms / `c5` 97 ms\u3002\u4e2d\u7ee7\u7684 `select()` \u6539\u5199\u628a C5 \u8def\u5f84'
    '\u4ece **5.0 kB/s \u63d0\u5230 125 kB/s\uff0825 \u500d\uff09**\u2014\u2014\u65e7\u5faa\u73af\u6bcf\u8f6e\u90fd\u8981\u5728\u7a7a\u7684\u90a3\u4e00\u4fa7'
    '\u7b49\u6ee1 200 ms \u8d85\u65f6\u3002**\u754c\u9650**\uff1a\u4e24\u6761\u8def\u90fd\u8fdc\u4f4e\u4e8e\u7ebf\u901f\uff081-bit 20 MHz \u7684\u7406\u8bba'
    '\u503c\u7ea6 2.5 MB/s\uff09\uff0c\u74f6\u9888\u5728\u5e27\u957f\u4e0e\u7ec4\u5305\uff081 KB \u4e00\u5e27\uff09\u800c\u4e0d\u5728\u7ebf\uff1b'
    '4-bit \u6863\u4f4d\u7684\u5410\u5410\u8868\u7b49 PCB \u6362\u771f\u5b9e\u4e0a\u62c9\u540e\u8dd1 `mode=climb4` \u518d\u8865 | 1.4 |'
)
if old18 in s:
    s = s.replace(old18, new18, 1)
    print('roadmap: 1.8 row filled in')
elif '269.6 kB/s' in s:
    print('roadmap: 1.8 already filled')
else:
    raise SystemExit('roadmap: 1.8 row not found')

# --- 1.5: the "no traffic evidence" caveat is now out of date ---
old15 = '\u3001"\u7ecf C5 \u51fa\u53bb"\u7684\u5b9e\u9645\u6d41\u91cf\u8bc1\u636e\uff08\u8981\u7b49 1.6 \u7684\u51fa\u53e3\u9009\u62e9\uff0c\u56e0\u4e3a C5 \u4e0e S3 \u73b0\u5728\u540c\u4e00\u4e2a `/24`\uff0c\u8def\u7531\u8868\u5206\u4e0d\u51fa"\u54ea\u6761\u8def"\uff09'
new15 = ('\u3001RSSI/\u4fe1\u9053/\u4e22\u5305\u957f\u8bb0\u5f55\uff1b"\u7ecf C5 \u51fa\u53bb"\u7684\u6d41\u91cf\u8bc1\u636e**\u5df2\u5728 1.6 \u8865\u4e0a**'
         '\uff08\u5bf9\u7aef\u770b\u5230\u7684\u662f `192.168.1.63`\uff0c`tools/egress_check.py`\uff09')
if old15 in s:
    s = s.replace(old15, new15, 1)
    print('roadmap: 1.5 caveat updated')
else:
    print('roadmap: 1.5 caveat already updated or moved')

io.open(p, 'w', encoding='utf-8', newline='').write(s)

# --- CHANGELOG ---
p = 'CHANGELOG.md'
s = io.open(p, encoding='utf-8', newline='').read()
head = '## \u672a\u53d1\u5e03'
entry = '''## \u672a\u53d1\u5e03 \u2014 V2.0 Phase 1.8\uff08\u4e24\u6761\u8def\u5404\u81ea\u591a\u5feb\uff0c\u7ec8\u4e8e\u6709\u6570\u5b57\uff09

`GET /api/net/bench?url=\u2026&egress=c5|default&bytes=N`\uff1a\u548c `/api/c5/fetch` \u8d70\u540c\u4e00\u6761\u8fde\u63a5\u4e0e\u8bf7\u6c42'
'\u8def\u5f84\uff08\u5305\u62ec C5 \u4e2d\u7ee7\u7684 `CONNECT` \u63e1\u624b\uff09\uff0c\u53ea\u662f\u4e0d\u63d0\u524d\u505c\u5728\u54cd\u5e94\u5934\uff0c'
'\u4e00\u76f4\u8bfb\u5230 `bytes` \u5b57\u8282\u6216\u8fde\u63a5\u7ed3\u675f\uff1b\u56de `bytes`/`ms`/`kBps`\u3002`fetch()` \u4e0e `bench()` \u73b0\u5728'
'\u5171\u4eab\u4e00\u4e2a `transfer()`\uff0c\u53c2\u6570 `stop_at_headers` \u662f\u5b83\u4eec\u552f\u4e00\u7684\u533a\u522b\u3002\n\n'
'\u65b0\u5de5\u5177 `tools/throughput_check.py`\uff1a\u5728\u672c\u673a\u8d77\u4e00\u4e2a `/<n>` \u5bf9\u7aef\uff08\u81ea\u5e26 `Content-Length`\uff09\uff0c'
'\u8dd1\u56db\u7ec4\u6d4b\u91cf\u2014\u2014\u4e24\u6761\u8def\u7684\u5927\u5757\u541e\u5410\u4e0e\u5c0f\u8bf7\u6c42\u5ef6\u8fdf\u2014\u2014\u5e76\u62ff\u5bf9\u7aef\u65e5\u5fd7'
'\u6838\u5bf9\u6e90\u5730\u5740\uff0c\u6240\u4ee5"\u5feb" \u4e0d\u53ef\u80fd\u662f\u9519\u8def\u3002\n\n'
'\u5b9e\u6d4b\uff0864 KiB\uff0c\u540c\u4e00\u6761 LAN\uff09\uff1adefault 243 ms / **269.6 kB/s**\uff08\u5bf9\u7aef\u770b\u5230 '
'`192.168.1.53`\uff09\uff1bc5 524 ms / **125.0 kB/s**\uff08\u5bf9\u7aef\u770b\u5230 `192.168.1.63`\uff09\uff1b\u5c0f\u8bf7\u6c42\u4e2d\u4f4d'
'\u5ef6\u8fdf 27 ms vs 97 ms\u3002\n\n'
'**\u987a\u5e26\u4fee\u6389 C5 \u4e2d\u7ee7\u7684\u4e00\u4e2a\u6027\u80fd\u5751**\uff1a`tcp_relay.c` \u7684\u6cf5\u5faa\u73af\u539f\u6765\u4f9d\u6b21 '
'`recv()` \u4e24\u4fa7\uff0c\u7a7a\u7684\u90a3\u4e00\u4fa7\u6bcf\u8f6e\u90fd\u8981\u7b49\u6ee1 200 ms \u8d85\u65f6\u2014\u2014\u5b9e\u6d4b\u5c31\u662f '
'5.0 kB/s\u3002\u6539\u6210\u5148 `select()` \u770b\u8c01\u6709\u8bdd\u8bf4\u518d\u8bfb\uff0c\u540c\u4e00\u6761\u8def\u53d8 125 kB/s\uff0825 \u500d\uff09\u3002\n\n'
'\u754c\u9650\uff08\u5199\u8fdb ROADMAP\uff09\uff1a\u4e24\u6761\u8def\u90fd\u8fdc\u4f4e\u4e8e 1-bit 20 MHz \u7684\u7ebf\u901f\uff08\u7ea6 2.5 MB/s\uff09\uff0c'
'\u74f6\u9888\u5728 1 KB \u5e27\u957f\u4e0e\u7ec4\u5305\uff1b4-bit \u6863\u4f4d\u7684\u5410\u5410\u8868\u7b49 PCB \u6362\u771f\u5b9e\u4e0a\u62c9\u540e\u518d\u8865\u3002\n\n'
'''
if entry.split('\n')[0] in s:
    print('changelog: already there')
else:
    i = s.find(head)
    if i < 0:
        raise SystemExit('changelog: head missing')
    s = s[:i] + entry + s[i:]
    io.open(p, 'w', encoding='utf-8', newline='').write(s)
    print('changelog: entry added')

# --- docs/ROUTES.md ---
p = 'docs/ROUTES.md'
s = io.open(p, encoding='utf-8', newline='').read()
if '/api/net/bench' in s:
    print('routes: already listed')
elif '| `/api/c5/fetch`' in s:
    i = s.find('\n', s.find('| `/api/c5/fetch`'))
    row = ('| `/api/net/bench` | GET | \u540c\u4e00\u6761\u8def\u8bfb\u5230\u5e95\uff1a`url`\u3001`egress=c5|default`\u3001'
           '\u53ef\u9009 `bytes`\uff08\u9ed8\u8ba4 65536\uff0c\u4e0a\u9650 262144\uff09\uff0c\u56de `bytes`/`ms`/`kBps`\uff08\u7ba1\u7406\u5458\uff09 |\n')
    s = s[:i + 1] + row + s[i + 1:]
    io.open(p, 'w', encoding='utf-8', newline='').write(s)
    print('routes: row added')
else:
    print('routes: anchor missing, skipped')

# --- docs/README.md tool table ---
p = 'docs/README.md'
s = io.open(p, encoding='utf-8', newline='').read()
if 'throughput_check.py' in s:
    print('docs/README: already listed')
elif '`egress_check.py`' in s:
    i = s.find('\n', s.find('`egress_check.py`'))
    row = ('| `throughput_check.py` | \u4e24\u6761\u51fa\u53e3\u5404\u591a\u5feb\uff1a\u5927\u5757\u541e\u5410\uff08kB/s\uff09\u4e0e\u5c0f\u8bf7\u6c42\u5ef6\u8fdf'
           '\uff0c\u5e76\u7528\u5bf9\u7aef\u65e5\u5fd7\u6838\u5bf9\u6e90\u5730\u5740 |\n')
    s = s[:i + 1] + row + s[i + 1:]
    io.open(p, 'w', encoding='utf-8', newline='').write(s)
    print('docs/README: row added')
else:
    print('docs/README: anchor missing, skipped')
