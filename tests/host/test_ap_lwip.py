"""Build the installed IDF's real lwIP core and exercise AP/C5 IPv4 forwarding.

Requires IDF_PATH (or the standard local esp-idf-v5.5 install) and GCC. Windows
uses WSL GCC. No board, root privileges or network traffic are involved.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--idf", type=Path)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    idf = args.idf or Path(os.environ.get("IDF_PATH", Path.home() / "esp/esp-idf-v5.5"))
    if os.name == "nt":
        def wslpath(p):
            return subprocess.check_output(["wsl", "--exec", "wslpath", "-u", str(p.resolve())], text=True).strip()
        return subprocess.call(["wsl", "--exec", "python3", wslpath(Path(__file__)), "--idf", wslpath(idf), *(["--sanitize"] if args.sanitize else [])])
    lwip = idf / "components/lwip/lwip/src"
    if not (lwip / "core/ipv4/ip4_napt.c").is_file():
        parser.error("IDF lwIP source not found; pass --idf or set IDF_PATH")
    sources = sorted((lwip / "core").glob("*.c")) + sorted((lwip / "core/ipv4").glob("*.c"))
    sources += [lwip / "netif/ethernet.c", ROOT / "tests/host/ap_lwip_test.c"]
    with tempfile.TemporaryDirectory(prefix="ap-lwip-") as temp:
        target = str(Path(temp) / "ap_lwip")
        cmd = ["gcc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-O1", "-g", "-Wall", "-Wextra", "-Wno-unused-parameter", "-I" + str(ROOT / "tests/host/ap_lwip"), "-I" + str(lwip / "include"), *map(str, sources), "-o", target]
        if args.sanitize:
            cmd[1:1] = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
        subprocess.run(cmd, check=True, cwd=ROOT)
        subprocess.run([target], check=True, timeout=15)
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
