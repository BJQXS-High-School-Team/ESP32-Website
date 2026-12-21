#!/usr/bin/env bash
# Source ESP-IDF 5.5 export.sh first. Build only, no serial or partition writes.
set -eu
cd "$(dirname "$0")/.."
: "${IDF_PATH:?source ESP-IDF export.sh first}"
if [ ! -f include/PortalCerts.h ]; then
  if [ -d certs ]; then
    echo 'Restore the matching local PortalCerts.h. Existing certificates left untouched.' >&2
    exit 1
  fi
  python tools/gen_certs.py
fi
python tools/gen_builtin_games.py
( cd firmware/s3 && idf.py build )
python tools/check_radio.py firmware/s3/build
if [ -f ../Blackmi-os/workspace/build.py ]; then
  python ../Blackmi-os/workspace/build.py
  python - <<'PY'
import gzip,pathlib
src=pathlib.Path('../Blackmi-os/client/Blackmi_ESP_Workspace_2.html')
dst=pathlib.Path('firmware/s3/build')/(src.name+'.gz')
dst.write_bytes(gzip.compress(src.read_bytes(),mtime=0))
assert gzip.decompress(dst.read_bytes())==src.read_bytes()
PY
fi
