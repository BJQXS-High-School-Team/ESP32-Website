# -*- coding: utf-8 -*-
"""把仓库里的 `cloud/` 装到服务器上（幂等）。

服务器是 root@ser8-home，密码不在仓库里，从环境变量读：

    $env:CLOUD_DEPLOY_PASS = '…'      # 或者命令行第一个参数
    python tools/cloud_deploy.py [password] [--check]

做的事就三步：打一个 tar.gz（只含 `cloud/`）→ scp 到 /tmp → 远端跑
`cloud/deploy/install.sh`。install.sh 自己会建用户、换代码树、`systemctl restart`、
在 loopback 上打一次 /api/v1/healthz。`--check` 只跑健康检查，不装。

Windows 上的密码登录靠 askpass（`SSH_ASKPASS` + `SSH_ASKPASS_REQUIRE=force` +
`DISPLAY`），因为 ssh 不接受把密码当参数传。
"""
import io
import os
import subprocess
import sys
import tarfile
import tempfile

HOST = 'root@ser8-home'
REMOTE_TGZ = '/tmp/cloud.tgz'
REMOTE_SRC = '/tmp/cloud-src'


def askpass_dir():
    d = os.path.join(tempfile.gettempdir(), 'sshser8')
    os.makedirs(d, exist_ok=True)
    return d


def ssh_env(password):
    d = askpass_dir()
    ask = os.path.join(d, 'askpass.cmd')
    with io.open(ask, 'w', newline='\n') as f:
        f.write('@echo %s\n' % password)
    env = dict(os.environ)
    env['SSH_ASKPASS'] = ask
    env['SSH_ASKPASS_REQUIRE'] = 'force'
    env['DISPLAY'] = 'localhost:0'
    return env


SSH_OPTS = ['-o', 'StrictHostKeyChecking=accept-new',
            '-o', 'PreferredAuthentications=password',
            '-o', 'PubkeyAuthentication=no',
            '-o', 'NumberOfPasswordPrompts=1']


def run(cmd, env):
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True,
                          encoding='utf-8', errors='replace')
    return proc.returncode, (proc.stdout or '') + (proc.stderr or '')


def pack():
    out = os.path.join(tempfile.gettempdir(), 'cloud.tgz')
    with tarfile.open(out, 'w:gz') as tar:
        tar.add('cloud', arcname='cloud')
    return out


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    check_only = '--check' in sys.argv
    password = args[0] if args else os.environ.get('CLOUD_DEPLOY_PASS', '')
    if not password:
        raise SystemExit('no password: pass it as argv[1] or set CLOUD_DEPLOY_PASS')
    env = ssh_env(password)

    if not check_only:
        tgz = pack()
        print('packed %s (%d bytes)' % (tgz, os.path.getsize(tgz)))
        rc, out = run(['scp'] + SSH_OPTS + [tgz, HOST + ':' + REMOTE_TGZ], env)
        if rc != 0:
            raise SystemExit('scp failed:\n' + out)
        print('uploaded')
        remote = ('rm -rf %s && mkdir -p %s && tar -xzf %s -C %s && '
                  'sh %s/cloud/deploy/install.sh' % (REMOTE_SRC, REMOTE_SRC,
                                                     REMOTE_TGZ, REMOTE_SRC, REMOTE_SRC))
        rc, out = run(['ssh'] + SSH_OPTS + [HOST, remote], env)
        print(out[-1600:])
        if rc != 0:
            raise SystemExit('install failed (exit %d)' % rc)

    rc, out = run(['ssh'] + SSH_OPTS + [
        HOST,
        'systemctl is-active esp32-cloud; '
        'curl -s -m 10 http://127.0.0.1:8094/api/v1/healthz; echo; '
        'systemctl show -p NRestarts esp32-cloud'], env)
    print(out.strip())
    return 0 if rc == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
