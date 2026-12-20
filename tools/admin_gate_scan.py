"""权限门的两份名单对不对得上。

管理员门只有一处：src/HttpPortal.cpp 的 adminOnlyPath()（相等与前缀两种，没有通配）。
它是手写的名单，和"实际被服务的路径"是两份东西——漏一条就是普通账号能改管理员才该
改的东西，写成死条目则会让下一个人以为某处被守住了。这个脚本把两份名单对起来：

1. 抽出 adminOnlyPath() 守住的路径；
2. 抽出 PortalRoutes.cpp / TlsPortal.cpp / HttpPortal.cpp 里被比较的路径字面量；
3. 对每条不给管理员门、但分支里看得见写方法（POST/PUT/DELETE）的路由，
   必须在 PUBLIC_WRITES 或 INLINE_ADMIN 里写明为什么——否则报错；
4. 反向：`/api/` 下守着但没有任何路由匹配的条目，列出来（可能是改名后忘了改）。

退出码 0 = 都有交代；1 = 有没交代的路由。
"""
import io
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

ROUTE_FILES = ['src/PortalRoutes.cpp', 'src/TlsPortal.cpp', 'src/HttpPortal.cpp']

# 普通账号（登录后）就能写的路由。每条都要有理由：这不是豁免名单，是记录
# "这里为什么可以不给管理员门"。
PUBLIC_WRITES = {
    '/api/music/cache': '热点共享单曲槽，仅接受已验证账号刚解析的曲目 ID，下载地址由板端确定，只写 PSRAM',
    '/api/logout': '删掉/标记自己的会话；没有别人的会话可以碰',
    '/api/chat': '共享聊天室：POST 追加一条 {name,text}，按账号扣配额；清屏见 /api/chat/clear',
    '/api/chat/clear': '共享聊天室的清屏。它不改 flash、不碰别人的账号数据，'
                       '而聊天内容本来就公开在 /chat 页面上（谁都能看到，也就谁都能清）',
    '/api/sessions': '自己的对话存档：每个调用都带登录用户，写的是自己那一份（分支内 401 兜底）',
    '/api/appdata': '应用自己的数据接口：沙箱里的页面没有会话，凭每个项目的 appToken 认证',
    '/api/image': '对话页的图片槽位：POST 上传一张（限 IMAGE_MAX_BYTES）、DELETE 按 id 删一张或清空。'
                  '槽位是全机共享的一小块 PSRAM，页面只按 img1..img4 操作，删到的顶多是别人没发出去的临时图',
    '/api/duel/state': '联机小游戏的房间状态：设计上就是登录后人人可写（同一房间里轮流走子）',
    '/api/duel/blob': '同上，牌桌/棋盘那份整体状态；revision 检查防的是"没看到的一步被撤掉"',
    '/api/apps': '共享应用工作台：登录成员都能创建、发布和管理应用；管理页不再只对管理员开放',
    '/api/apps/errors': '成员可以查看应用错误；只有 /api/apps/error 留给应用令牌专用，不能混为一谈',
}

# 靠分支内的检查拦住管理员的路由。共享应用工作台开放后，这里已经没有条目。
INLINE_ADMIN = {}

# 被服务的路径：`path == "/x"`、`path.startsWith("/x")`，TlsPortal 用 `route`。
EXPR = re.compile(
    r'\b(path|route)\s*(?:\n\s*)?(\.startsWith|\.endsWith|==)\s*(?:\(\s*)?"([^"\\]{1,80})"')
EXPR_R = re.compile(r'"([^"\\]{1,80})"\s*==\s*\b(path|route)\b')

# "会不会改东西"：分支里看得见写方法就算。`if (!post) { …读…; return; }` 也算，
# 因为后面接着的就是写（/api/chat 那种一条路由两种方法）。
WRITE_POSITIVE = re.compile(
    r'put_or_delete|post\s*\|\||if\s*\(\s*post\b|if\s*\(\s*!\s*post\b|'
    r'equalsIgnoreCase\("(?:POST|PUT|DELETE)"\)|method\s*==\s*"(?:POST|PUT|DELETE)"|'
    r'"DELETE"\s*\)')


def read(rel):
    with io.open(os.path.join(ROOT, rel), encoding='utf-8', errors='replace') as f:
        return f.read()


def admin_rules(src):
    start = src.index('bool adminOnlyPath(')
    end = src.index('\n}\n', start)
    body = src[start:end]
    return (set(re.findall(r'path == "([^"]+)"', body)),
            set(re.findall(r'path\.startsWith\("([^"]+)"\)', body)))


def is_admin(path, eq, pre):
    if path in eq:
        return True
    for p in pre:
        if not path.startswith(p):
            continue
        # 唯一一条带否定的规则：/api/apps 前缀里给应用令牌留了 /api/apps/error，
        # 而 /api/apps/errors（复数、管理员看别人的错误）是精确的另一个路径，
        # 不该因为它以 "/api/apps/error" 开头就一起被放出来。
        if p == '/api/apps' and path.startswith('/api/apps/error') and path != '/api/apps/error':
            return path in INLINE_ADMIN
        return True
    return False


def literals(src):
    out = []
    for m in EXPR.finditer(src):
        lit = m.group(3)
        if '://' in lit:
            continue  # `path.startsWith("http://")` 是代理判断，不是路由
        out.append((m.start(), lit))
    for m in EXPR_R.finditer(src):
        lit = m.group(1)
        if '://' in lit:
            continue
        out.append((m.start(), lit))
    return [(pos, p) for pos, p in out if p.startswith('/') and not p.startswith('//')]


def main():
    hp = read('src/HttpPortal.cpp')
    eq, pre = admin_rules(hp)

    seen_public = set()
    seen_inline = set()
    unclassified = []
    all_paths = set()

    for rel in ROUTE_FILES:
        src = read(rel)
        rs = sorted(literals(src))
        for i, (pos, path) in enumerate(rs):
            all_paths.add(path)
            # 分支最多看到下一条路由或 1.5 KB 为止（/play/ 之后隔着 23 KB 才出现
            # 下一个路径字面量，不封顶会把十几条别的路由算进它的分支）。
            end = min(rs[i + 1][0] if i + 1 < len(rs) else len(src), pos + 1500)
            window = src[pos:end]
            if not WRITE_POSITIVE.search(window):
                continue
            if is_admin(path, eq, pre):
                continue
            if path in INLINE_ADMIN:
                seen_inline.add(path)
                continue
            if path in PUBLIC_WRITES:
                seen_public.add(path)
                continue
            where = '%s:%d' % (rel, src.count('\n', 0, pos) + 1)
            if not any(p == path for p, _w in unclassified):
                unclassified.append((path, where))

    # 反向：守着 /api/ 却没有路由匹配的规则。页面路径（/config 等）走的是页面表，
    # 这里不判，只判 API。
    dead_rules = []
    for p in sorted(eq | pre):
        if not p.startswith('/api'):
            continue
        if any(q == p or q.startswith(p) for q in all_paths):
            continue
        dead_rules.append(p)

    stale_public = sorted(set(PUBLIC_WRITES) - seen_public - seen_inline)
    print('admin_only_path(): %d equality + %d prefix rule(s); %d served literal(s)'
          % (len(eq), len(pre), len(all_paths)))
    print('write routes without an admin gate: %d public + %d inline-admin'
          % (len(seen_public), len(seen_inline)))
    if dead_rules:
        print('  guards nothing (no served route matches): %s' % ', '.join(dead_rules))
    if stale_public:
        print('  listed but never matched (route renamed?): %s' % ', '.join(stale_public))
    if unclassified:
        for path, where in unclassified:
            print('  UNCLASSIFIED %-24s %s' % (path, where))
        print('\nEither add it to adminOnlyPath(), or list it in PUBLIC_WRITES/INLINE_ADMIN'
              '\nwith the reason it is safe.')
        return 1
    print('ADMIN GATE OK (every write route is either admin-only or explained)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
