"""PlatformIO pre-build hook: generate the demo CA/cert if they are missing.

`include/PortalCerts.h` and `certs/` are gitignored (they contain private keys),
so a fresh clone must create them before the first compile. Running the existing
tools/gen_certs.py here keeps the generated CA stable across rebuilds: it only
fires when the header or the CA files are absent.
"""

import subprocess
import sys
from pathlib import Path

Import("env")  # noqa: F821 - injected by PlatformIO

PROJECT = Path(env["PROJECT_DIR"])  # noqa: F821
HEADER = PROJECT / "include" / "PortalCerts.h"
CA_CRT = PROJECT / "certs" / "ca.crt"
SCRIPT = PROJECT / "tools" / "gen_certs.py"


def main() -> None:
    if HEADER.exists() and CA_CRT.exists():
        return
    if not SCRIPT.exists():
        sys.exit("[certs] tools/gen_certs.py missing - cannot build the TLS portal")
    print("[certs] generating the demo CA + server certificate ...")
    proc = subprocess.run([sys.executable, str(SCRIPT)], cwd=str(PROJECT))
    if proc.returncode != 0:
        sys.exit("[certs] generation failed; run: python tools/gen_certs.py")


main()
