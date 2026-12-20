"""Compile and run explicit host suites; never count a skipped suite as passing."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
ALIASES = dict(codec="proto_codec", stream="proto_stream", parse="parse", link="c5link_core",
    data="proto_data", storage="storage_core", sched="sched_core", events="eventbus_core",
    stats="http_stats_core", mon="monitor_core", auth="auth_core", prov="provider_core",
    harn="harness_core", skill="skills_core", ui="ui_core", ws="workspace_core", ad="appdata_core",
    kb="kb_core", sync="sync_core", sy="sync_core", wf="workflow_core", ap="appmgr_core",
    bk="backup_core", sess="session_core", cl="cloudlink_core", usg="usage_core", http="http_core",
    grd="guard_sweep", fz="parse_fuzz", md="mode_core", url="url_core")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", nargs="*")
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--sanitize", action="store_true", help="enable address and undefined-behavior sanitizers")
    args = parser.parse_args()
    suites = json.loads((ROOT / "tests/host/suites.json").read_text(encoding="utf-8"))
    if args.list:
        print("\n".join(s["name"] for s in suites)); return 0
    selected = {ALIASES.get(s, s) for s in args.suite}
    unknown = selected - {s["name"] for s in suites}
    if unknown:
        parser.error("unknown suites: " + ", ".join(sorted(unknown)))
    suites = [s for s in suites if not selected or s["name"] in selected]
    compiler = shutil.which(os.environ.get("CXX", "g++"))
    if not compiler:
        parser.error("g++ or CXX compiler not found")
    major = int(subprocess.check_output([compiler, "-dumpversion"], text=True).split(".")[0])
    if major < 10:
        if os.name == "nt" and not os.environ.get("CXX") and shutil.which("wsl"):
            linux_script = subprocess.check_output(["wsl", "--exec", "wslpath", "-u", str(Path(__file__).resolve())], text=True).strip()
            print("Using WSL host compiler (Windows g++ is too old for C++20)", flush=True)
            return subprocess.call(["wsl", "--exec", "python3", linux_script, *sys.argv[1:]])
        parser.error("host tests require GCC 10+ (C++20)")
    failures = []
    with tempfile.TemporaryDirectory(prefix="esp-native-host-") as directory:
        for suite in suites:
            print("\n== " + suite["name"] + " ==", flush=True)
            if suite.get("parse"):
                subprocess.run([sys.executable, "tests/host/hello_gen.py"], cwd=ROOT, check=True)
            target = str(Path(directory) / (suite["name"] + (".exe" if os.name == "nt" else "")))
            cmd = [compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-finput-charset=UTF-8",
                   "-Iprotocol", "-Iinclude", "-Itests/host", "-Ifirmware/s3/main", *suite["sources"], "-o", target]
            if suite.get("language") == "c":
                cmd[1] = "-std=c11"
                cmd[1:1] = ["-x", "c"]
            cmd[1:1] = ["-I" + directory for directory in suite.get("include_dirs", [])]
            for define in suite.get("defines", []):
                cmd.insert(1, "-D" + define)
            if args.sanitize:
                cmd[1:1] = ["-g", "-fno-omit-frame-pointer", "-fsanitize=address,undefined"]
            result = subprocess.run(cmd, cwd=ROOT)
            if result.returncode:
                failures.append(suite["name"] + ": compile"); continue
            result = subprocess.run([target], cwd=ROOT, timeout=60)
            if result.returncode:
                failures.append(suite["name"] + ": run")
    print("\n%d/%d suites passed" % (len(suites)-len(failures), len(suites)), flush=True)
    for failure in failures:
        print("FAIL " + failure, flush=True)
    return int(bool(failures))

if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    raise SystemExit(main())
