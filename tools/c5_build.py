"""Build the C5 with ninja directly (idf.py cannot run here: export.ps1 fails)."""

import glob
import os
import subprocess
import sys

tools = os.path.expandvars(r'%USERPROFILE%\.espressif\tools')


def newest(pattern):
    hits = sorted(glob.glob(os.path.join(tools, pattern)))
    if not hits:
        raise SystemExit('missing tool: ' + pattern)
    return hits[-1]


ninja_dir = newest('ninja' + os.sep + '*')
cmake_dir = newest('cmake' + os.sep + '*')
riscv = newest(os.path.join('riscv32-esp-elf', 'esp-15*', 'riscv32-esp-elf', 'bin'))

paths = [ninja_dir, os.path.join(cmake_dir, 'bin'), riscv]
env = dict(os.environ)
env['PATH'] = ';'.join(paths) + ';' + env['PATH']
env['IDF_PATH'] = os.path.abspath(os.path.join('.pio', 'idf55', 'esp-idf'))
env['ESP_IDF_VERSION'] = '5.5'
env['IDF_PYTHON_ENV_PATH'] = os.path.expandvars(r'%USERPROFILE%\.espressif\python_env\idf5.5_py3.13_env')
# The build tree remembers which python configured it; keep that one first.
env['PATH'] = os.path.join(env['IDF_PYTHON_ENV_PATH'], 'Scripts') + ';' + env['PATH']

ninja = os.path.join(ninja_dir, 'ninja.exe')
cmd = [ninja, '-C', os.path.join('firmware', 'c5', 'build')] + sys.argv[1:]
print('ninja:', ninja)
res = subprocess.run(cmd, env=env)
sys.exit(res.returncode)
