"""Produce a route-literal checklist. Presence is not a runtime parity assertion."""
import argparse
import hashlib
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
EXPR = re.compile(r'\b(?:path|route)\s*(==|\.startsWith|\.equalsIgnoreCase)\s*\(?\s*"(/[^"\\]{0,100})"')

def inventory(root, sources):
    routes, files = {}, {}
    for name in sources:
        path = root / name
        if not path.exists(): continue
        text = path.read_text(encoding="utf-8")
        files[name] = hashlib.sha256(path.read_bytes()).hexdigest()
        for match in EXPR.finditer(text):
            mode, route = match.groups()
            if "://" in route: continue
            route = route.rstrip("/") or "/"
            if mode == ".startsWith": route += "*"
            routes.setdefault(route, []).append({"file": name, "line": text.count("\n", 0, match.start()) + 1})
    return routes, files

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--original", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    old, old_files = inventory(args.original, ["src/PortalRoutes.cpp", "src/HttpPortal.cpp", "src/TlsPortal.cpp"])
    new, new_files = inventory(ROOT, ["src/PortalRoutes.cpp", "firmware/s3/main/main.cpp",
        "firmware/s3/main/device_routes.cpp", "firmware/s3/main/native_stream.cpp"])
    old_exact = {p for p in old if not p.endswith("*")}
    new_exact = {p for p in new if not p.endswith("*")}
    result = {"kind": "static_route_checklist", "runtime_parity_proven": False,
        "original_exact_routes": len(old_exact), "native_exact_routes": len(new_exact),
        "original_only": {p: old[p] for p in sorted(old_exact - new_exact)},
        "native_only": {p: new[p] for p in sorted(new_exact - old_exact)},
        "shared_exact_routes": len(old_exact & new_exact),
        "prefix_differences": {"original_only": sorted(p for p in old.keys() - new.keys() if p.endswith("*")),
            "native_only": sorted(p for p in new.keys() - old.keys() if p.endswith("*"))},
        "sources_sha256": {"original": old_files, "native": new_files},
        "limits": ["Literal presence does not establish method, authorization, payload or behavior parity.",
            "Inactive legacy source files are excluded from the native side.",
            "Factory OTA remains USB-only; signed A/B upload uses a separate partition layout.",
            "Local certificate download serves only the provisioned portal public certificate.",
            "DNS interception, third-party TLS impersonation and management-policy bypass are not enabled."]}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({k: result[k] for k in ("original_exact_routes", "native_exact_routes", "shared_exact_routes")}))
    print("original_only:", ", ".join(result["original_only"]) or "none")
    return 0

if __name__ == "__main__": raise SystemExit(main())
