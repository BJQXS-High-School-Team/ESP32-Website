"""Extract a page's inline script out of its C++ source and syntax-check it.

Usage: python tools/check_page_js.py ai|agent|config|accounts|skills|monitor

Two page styles exist in this repo:
  * one R"HTML(...)HTML" (or R"PAGE(...)PAGE") literal holding the whole page —
    the script is its last <script> block without src=;
  * a `const char kScript[] = "..." "..." ;` made of adjacent string literals —
    those are concatenated and C-unescaped here.

Either way the result is run through `node --check`, so a broken page fails a
command instead of showing a blank screen on the board.
"""
import io, os, re, subprocess, sys

RAW = {
    'ai': ('src/AiPage.cpp', 'HTML'),
    'config': ('src/ConfigPage.cpp', 'HTML'),
    'accounts': ('src/AccountsPage.cpp', 'PAGE'),
    'skills': ('src/SkillsPage.cpp', 'PAGE'),
    'studio': ('src/StudioPage.cpp', 'PAGE'),
    'workflows': ('src/WorkflowsPage.cpp', 'PAGE'),
    'apps': ('src/AppsPage.cpp', 'PAGE'),
    'backup': ('src/BackupPage.cpp', 'PAGE'),
    'monitor': ('src/MonitorPage.cpp', 'HTML'),
    'agent': ('src/AgentPage.cpp', None),
}

C_ESCAPES = {'n': '\n', 't': '\t', 'r': '\r', '"': '"', '\\': '\\', "'": "'", '0': '\0'}


def c_unescape(text):
    out = []
    i = 0
    while i < len(text):
        ch = text[i]
        if ch != '\\' or i + 1 >= len(text):
            out.append(ch)
            i += 1
            continue
        nxt = text[i + 1]
        out.append(C_ESCAPES.get(nxt, nxt))
        i += 2
    return ''.join(out)


def extract_raw(path, tag):
    text = io.open(path, encoding='utf-8').read()
    m = re.search(r'R"' + tag + r'\((.*?)\)' + tag + r'"', text, re.S)
    if not m:
        sys.exit('no raw literal in ' + path)
    return m.group(1)


def extract_literals(path):
    """Concatenate the string literals of a `const char kScript[] = ...` block.

    A regex up to the first `;` is wrong here: the script's own text contains
    `;` at line ends (a line such as `"...prompt.trim();"` ends the match in the
    middle of a literal, and the result is a truncated script that only fails
    when node parses it). So the block is walked line by line: a line is part of
    it while it starts with a quote or a comment, and it ends just after the
    first literal line that closes with `";`.
    """
    lines = io.open(path, encoding='utf-8').read().split('\n')
    start = None
    for i, line in enumerate(lines):
        if 'kScript[]' in line and '=' in line:
            start = i
            break
    if start is None:
        sys.exit('no kScript block in ' + path)
    body = []
    for line in lines[start + 1:]:
        stripped = line.strip()
        if stripped.startswith('"') or stripped.startswith('//') or not stripped:
            body.append(line)
            if stripped.endswith('";') and not stripped.startswith('//'):
                break
            continue
        break
    text = '\n'.join(body)
    text = re.sub(r'//[^\n]*', '', text)
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', text)
    if not parts:
        sys.exit('no string literals in kScript of ' + path)
    return c_unescape(''.join(parts))


def scripts(html):
    found = []
    for m in re.finditer(r'<script([^>]*)>(.*?)</script>', html, re.S):
        if 'src=' in m.group(1):
            continue
        found.append(m.group(2))
    return found


def main():
    which = sys.argv[1] if len(sys.argv) > 1 else 'ai'
    path, tag = RAW[which]
    if tag is None:
        html = extract_literals(path)
        # kScript here is only the SCRIPT part: it opens with the shared
        # <script src="/ui.js"> tag and the page shell adds </body></script>
        # later, so the wrappers are peeled off instead of parsed.
        js = re.sub(r'^\s*<script[^>]*src=[^>]*>\s*</script>', '', html)
        js = re.sub(r'^\s*<script[^>]*>', '', js)
        # kScript here ends with `</script></body></html>`, which is markup the
        # page appends around it; only the code before the closing tag is JS.
        cut = js.rfind('</script>')
        if cut >= 0:
            js = js[:cut]
        blocks = [js]
    else:
        html = extract_raw(path, tag)
        blocks = scripts(html)
    if not blocks:
        sys.exit('no inline script in ' + path)
    js = blocks[-1]
    tmp = os.path.join('tools', '_page_%s.js' % which)
    io.open(tmp, 'w', encoding='utf-8', newline='\n').write(js)
    rc = subprocess.call(['node', '--check', tmp])
    print('%s: %d B, %d script block(s), js %d B, node --check rc=%d'
          % (which, len(html.encode('utf-8')), len(blocks), len(js.encode('utf-8')), rc))
    if rc != 0:
        sys.exit(rc)


main()
