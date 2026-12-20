"""Run the diagnostic firmware's fixed S3-to-C5 link benchmark over USB CDC.

The v2 summary is verified as a whole: accounting equalities, unique-reply
sampling, nearest-rank RTT bounds, and verified-byte throughput are checked
before any result is accepted. A legacy (v1) image is rejected because its
summary cannot prove byte-for-byte payload verification.
"""
import argparse
import statistics
import sys
import time

import serial


PAYLOADS = (64, 960, 1460)
PLANNED = 256
SAMPLE_TIMEOUT_US = 200000
DEADLINE_US = 6000000
V2_FIELDS = frozenset({
    "v", "tag", "planned", "bytes", "window", "attempts", "sent", "sent_ok",
    "send_err", "unique", "replies", "corrupt", "timeout", "inflight",
    "unsent", "duplicate", "late", "corrupt_late", "other", "recv_err",
    "rtt_n", "rtt_min_us", "rtt_us", "rtt_p50_us", "rtt_p95_us",
    "rtt_max_us", "rtt_total_us", "bytes_ok", "KiB_s", "us", "timeout_us",
    "deadline_hit", "cksum_us", "cksum_max_us", "verify_us", "verify_max_us",
    "tx_drop", "rx_drop", "reasm_timeout",
})


class SummaryError(ValueError):
    """A [sdtest] line that cannot prove a valid B2 measurement."""


def _require(condition, message):
    if not condition:
        raise SummaryError(message)


def validate_v2(row):
    """Validate one parsed v2 row; return it unchanged when consistent."""
    missing = sorted(V2_FIELDS - set(row))
    _require(not missing, "missing v2 fields: " + ", ".join(missing))
    _require(all(value >= 0 for value in row.values()),
             "negative value in summary")

    _require(row["planned"] == PLANNED,
             f"planned={row['planned']} is not the fixed {PLANNED}-request scenario")
    _require(row["bytes"] in PAYLOADS,
             f"bytes={row['bytes']} is not one of {PAYLOADS}")
    _require(row["window"] >= 1, "window must be positive")
    _require(row["timeout_us"] == SAMPLE_TIMEOUT_US,
             "unexpected sample timeout")
    _require(row["deadline_hit"] in (0, 1), "deadline_hit must be 0 or 1")
    _require(row["deadline_hit"] == (1 if row["us"] >= DEADLINE_US else 0),
             "deadline_hit disagrees with actual scenario wall time")
    _require(row["us"] > 0, "scenario wall time must be positive")

    _require(row["sent"] == row["attempts"],
             "legacy sent alias differs from attempts")
    _require(row["replies"] == row["unique"],
             "legacy replies alias differs from unique")
    _require(row["unique"] == row["rtt_n"],
             "RTT sample count differs from unique verified replies")

    # The three accounting equalities require every packet group to be
    # classified exactly once: attempts + unsent = planned;
    # send_err + sent_ok = attempts;
    # unique + corrupt + timeout + inflight = sent_ok.
    _require(row["planned"] == row["attempts"] + row["unsent"],
             "accounting: planned != attempts + unsent")
    _require(row["attempts"] == row["send_err"] + row["sent_ok"],
             "accounting: attempts != send_err + sent_ok")
    _require(row["sent_ok"] ==
             row["unique"] + row["corrupt"] + row["timeout"] + row["inflight"],
             "accounting: sent_ok != unique + corrupt + timeout + inflight")

    _require(row["bytes_ok"] == row["bytes"] * row["unique"],
             "bytes_ok is not verified unique payload bytes")
    expected_kib = (row["bytes_ok"] * 1000000 // row["us"]) // 1024
    _require(row["KiB_s"] == expected_kib,
             "KiB_s is not verified unique bytes over whole scenario wall time")

    n = row["rtt_n"]
    if n == 0:
        _require(all(row[key] == 0 for key in (
            "rtt_min_us", "rtt_us", "rtt_p50_us", "rtt_p95_us",
            "rtt_max_us", "rtt_total_us")),
            "empty RTT sample has non-zero statistics")
    else:
        lo, mean = row["rtt_min_us"], row["rtt_us"]
        p50, p95, hi = row["rtt_p50_us"], row["rtt_p95_us"], row["rtt_max_us"]
        total = row["rtt_total_us"]
        _require(lo <= mean <= hi, "RTT mean outside min/max")
        _require(lo <= p50 <= p95 <= hi,
                 "RTT percentiles outside min/max or out of order")
        _require(n * lo <= total <= n * hi, "RTT total outside min/max * n")
        _require(mean == total // n,
                 "mean RTT is not the truncated mean of recorded samples")
        _require(hi < row["timeout_us"],
                 "a counted valid reply reached the per-sample timeout")

    _require(row["cksum_max_us"] <= row["cksum_us"],
             "checksum max exceeds checksum total")
    _require(row["verify_max_us"] <= row["verify_us"],
             "verification max exceeds verification total")
    _require(row["cksum_us"] <= row["us"], "checksum time exceeds scenario")
    _require(row["verify_us"] <= row["us"], "verification time exceeds scenario")
    return row


def parse_summary_line(line):
    """Parse one [sdtest] v2 summary line or raise SummaryError."""
    text = line.strip()
    if not text.startswith("[sdtest] "):
        raise SummaryError("not an [sdtest] summary line")
    fields = {}
    for token in text.split()[1:]:
        if "=" not in token:
            raise SummaryError(f"malformed summary token: {token!r}")
        key, value = token.split("=", 1)
        if key in fields:
            raise SummaryError(f"duplicate summary key: {key}")
        try:
            fields[key] = int(value, 10)
        except ValueError as exc:
            raise SummaryError(f"non-integer summary value: {token!r}") from exc
    if fields.get("v") != 2:
        raise SummaryError(
            "legacy or unversioned summary cannot prove content verification; "
            "flash the B2 diagnostic image")
    return validate_v2(fields)


def row_issues(row):
    """Return human-readable reasons this row is not a completely healthy run."""
    issues = []
    if any(row[key] for key in (
            "send_err", "corrupt", "timeout", "inflight", "unsent",
            "duplicate", "late", "corrupt_late", "other", "recv_err")):
        for key in ("send_err", "corrupt", "timeout", "inflight", "unsent",
                    "duplicate", "late", "corrupt_late", "other", "recv_err"):
            if row[key]:
                issues.append(f"{key}={row[key]}")
    if row["attempts"] != row["planned"]:
        issues.append(f"attempts={row['attempts']} != planned={row['planned']}")
    if row["unique"] != row["planned"]:
        issues.append(f"unique={row['unique']} != planned={row['planned']}")
    if row["deadline_hit"]:
        issues.append("scenario hit the 6 s deadline")
    return issues


def measure(port):
    port.write(b"B")
    deadline = time.monotonic() + 25
    rows = {}
    while time.monotonic() < deadline:
        line = port.readline().decode(errors="replace").strip()
        if line.startswith(("[c5net] tx fail", "[c5] send type=", "[c5] phase=",
                           "[c5] SDIO ready")):
            print(line, flush=True)
        if not line.startswith("[sdtest]"):
            continue
        print(line, flush=True)
        if line.endswith("end"):
            missing = [size for size in PAYLOADS if size not in rows]
            if len(rows) != len(PAYLOADS) or missing:
                raise RuntimeError(
                    f"missing samples: got payload groups {sorted(rows)}, "
                    f"missing {missing}")
            return rows
        if "busy or offline" in line:
            if not rows:
                time.sleep(1)
                port.write(b"B")
                continue
            raise RuntimeError("diagnostic went busy/offline mid-run")
        if "socket error" in line or "no memory" in line:
            raise RuntimeError(line)
        if "bytes=" in line:
            try:
                row = parse_summary_line(line)
            except SummaryError as exc:
                raise RuntimeError(f"{exc}: {line}") from exc
            size = row["bytes"]
            if size in rows:
                raise RuntimeError(f"duplicate payload group {size}")
            rows[size] = row
            issues = row_issues(row)
            if issues:
                print(f"[sdtest] row warning bytes={size}: " + "; ".join(issues),
                      flush=True)
    raise TimeoutError("No completed run. Check the diagnostic build and C5 link.")


def summarize(samples):
    """Print per-payload medians across runs and return True when all healthy."""
    healthy = True
    for size in PAYLOADS:
        rows = [sample[size] for sample in samples]
        median_kib = statistics.median(r["KiB_s"] for r in rows)
        median_mean = statistics.median(r["rtt_us"] for r in rows)
        median_rtts = [statistics.median(r[key] for r in rows)
                       for key in ("rtt_min_us", "rtt_p50_us", "rtt_p95_us",
                                   "rtt_max_us")]
        missing = sum(r["attempts"] - r["unique"] for r in rows)
        print(size, "bytes: median KiB/s", median_kib,
              "median mean RTT us", median_mean,
              "median RTT min/P50/P95/max us", *median_rtts,
              "missing replies", missing)
        print(size, "bytes: totals",
              "send_err", sum(r["send_err"] for r in rows),
              "corrupt", sum(r["corrupt"] for r in rows),
              "timeout", sum(r["timeout"] for r in rows),
              "inflight", sum(r["inflight"] for r in rows),
              "unsent", sum(r["unsent"] for r in rows),
              "duplicate", sum(r["duplicate"] for r in rows),
              "late", sum(r["late"] for r in rows),
              "corrupt_late", sum(r["corrupt_late"] for r in rows))
        if any(row_issues(r) for r in rows):
            healthy = False
    return healthy


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--runs", type=int, choices=range(1, 11), default=3)
    args = parser.parse_args(argv)
    try:
        with serial.Serial(port=None, baudrate=115200, timeout=0.4) as port:
            port.port = args.port
            port.open()
            time.sleep(.4)
            port.reset_input_buffer()
            samples = []
            for _ in range(args.runs):
                samples.append(measure(port))
                time.sleep(.5)
    except (serial.SerialException, OSError, RuntimeError, TimeoutError,
            SummaryError) as exc:
        print(f"sdio_bench: error: {exc}", file=sys.stderr)
        return 2
    return int(not summarize(samples))


if __name__ == "__main__":
    raise SystemExit(main())
