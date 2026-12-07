"""Float the S3's reset line, then flash the freshly built C5 app over COM9."""

import http.cookiejar
import json
import os
import subprocess
import time
import urllib.request

BASE = 'http://192.168.1.53'
BUILD = r'D:\Github\ESP32-Website\firmware\c5\build'

jar = http.cookiejar.CookieJar()
op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))


def call(path, body=None):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(BASE + path, data=data, headers={'Content-Type': 'application/json'})
    with op.open(req, timeout=40) as r:
        return r.read().decode()


for _ in range(12):
    try:
        print('login ->', call('/api/login', {'user': 'admin', 'pass': 'iflytek2026'})[:40])
        break
    except Exception as exc:  # noqa: BLE001
        print('login retry:', exc)
        time.sleep(2)

print('float ->', call('/api/c5/probe?mode=float&wait=200')[:160])
time.sleep(0.5)

env_py = os.path.expandvars(r'%USERPROFILE%\.espressif\python_env\idf5.5_py3.13_env\Scripts\python.exe')
cmd = [env_py, '-m', 'esptool', '--chip', 'esp32c5', '-p', 'COM9', '-b', '460800',
       '--before', 'default_reset', '--after', 'hard_reset', '--connect-attempts', '8',
       'write_flash', '--flash_mode', 'dio', '--flash_freq', '80m', '--flash_size', '4MB',
       '0x2000', BUILD + r'\bootloader\bootloader.bin',
       '0x8000', BUILD + r'\partition_table\partition-table.bin',
       '0x10000', BUILD + r'\esp32c5_coproc.bin']
print('esptool write_flash')
res = subprocess.run(cmd, cwd=BUILD)
print('  exit =', res.returncode)
