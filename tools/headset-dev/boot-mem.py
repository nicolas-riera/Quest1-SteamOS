#!/usr/bin/env python3
"""Sample memory pressure, swap and zram during startup.

    python3 boot-mem.py --seconds 120 --interval 0.25 --out /userdata/boot-mem.jsonl

One JSON line per sample: meminfo (MemAvailable, SwapTotal, SwapFree, ...), per-interval vmstat
deltas (pgmajfault, pswpin, pswpout, allocstall, compact_stall, reclaim/kswapd scan+steal), zram
mm_stat and disk sector/io_ms deltas. Feed the file to
`tools/boot-investigate.py mem boot-mem.jsonl --services services.json`. Standard library only,
read-only, stops on SIGTERM or after --seconds; run it under `timeout` on the headset.
"""
import os
import sys

# The directory holds a script named dis.py; keep it out of sys.path so the standard library's
# inspect/dis imports (used by argparse) do not pick it up.
_HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:] = [p for p in sys.path if os.path.abspath(p or ".") != _HERE]

import argparse
import json
import os
import signal
import sys
import time
from pathlib import Path

VM_KEYS = ("pgmajfault", "pswpin", "pswpout", "allocstall", "compact_stall",
           "pgscan_direct", "pgsteal_direct", "pgscan_kswapd", "pgsteal_kswapd")
VM_KEYS_ALT = ("pgscan_direct_normal", "pgsteal_direct_normal", "pgscan_kswapd_normal",
               "pgsteal_kswapd_normal")
MEMINFO_KEYS = ("MemTotal", "MemFree", "MemAvailable", "Buffers", "Cached", "SwapCached",
                "SwapTotal", "SwapFree", "Dirty", "Writeback", "Active", "Inactive")
ZRAM_FIELDS = ("orig_data_size", "compr_data_size", "mem_used_total", "mem_limit", "mem_used_max",
               "same_pages", "pages_compacted", "huge_pages")
DISK_FIELDS = ("read_sectors", "write_sectors", "io_ms")


def uptime():
    with open("/proc/uptime") as f:
        return float(f.read().split()[0])


def boot_id():
    try:
        return Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    except OSError:
        return ""


def read_meminfo():
    out = {}
    try:
        with open("/proc/meminfo") as f:
            for line in f:
                k, v = line.split(":", 1)
                tok = v.split()
                if tok and tok[0].isdigit():
                    out[k] = int(tok[0])
    except (OSError, ValueError):
        pass
    return out


def read_vmstat():
    out = {}
    try:
        with open("/proc/vmstat") as f:
            for line in f:
                tok = line.split()
                if len(tok) == 2:
                    try:
                        out[tok[0]] = int(tok[1])
                    except ValueError:
                        pass
    except OSError:
        pass
    # kernel 4.4 names some of the direct/kswapd counters with a _normal suffix
    for key, alt in zip(VM_KEYS, VM_KEYS_ALT):
        if key not in out and alt in out:
            out[key] = out[alt]
    return out


def read_zram():
    out = {}
    try:
        tok = Path("/sys/block/zram0/mm_stat").read_text().split()
    except OSError:
        return out
    for i, name in enumerate(ZRAM_FIELDS):
        if i < len(tok):
            try:
                out[name] = int(tok[i])
            except ValueError:
                pass
    # zero_pages is not in every kernel's mm_stat; take it from io_stat if present
    try:
        for line in Path("/sys/block/zram0/io_stat").read_text().splitlines():
            tok = line.split()
            if len(tok) == 2 and tok[0] == "zero_pages":
                out["zero_pages"] = int(tok[1])
    except (OSError, ValueError):
        pass
    return out


def read_disks():
    out = {}
    try:
        with open("/proc/diskstats") as f:
            for line in f:
                tok = line.split()
                if len(tok) < 14:
                    continue
                try:
                    out[tok[2]] = {"read_sectors": int(tok[5]), "write_sectors": int(tok[9]),
                                   "io_ms": int(tok[6]) + int(tok[12])}
                except ValueError:
                    continue
    except OSError:
        pass
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--interval", type=float, default=0.25)
    ap.add_argument("--seconds", type=float, default=120.0)
    ap.add_argument("--out", default="-", help="JSONL output (default stdout)")
    args = ap.parse_args()
    if args.interval <= 0.02:
        ap.error("--interval must be > 0.02 s")

    stop = {"flag": False}

    def on_signal(_s, _f):
        stop["flag"] = True

    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)

    def emit(obj):
        line = json.dumps(obj, separators=(",", ":")) + "\n"
        if out is sys.stdout:
            sys.stdout.write(line)
            sys.stdout.flush()
        else:
            out.write(line)

    out = sys.stdout if args.out == "-" else open(args.out, "w", buffering=1)
    emit({"kind": "start", "boot_id": boot_id(), "interval": args.interval, "seconds": args.seconds,
          "start_uptime_s": uptime()})

    prev_vm = read_vmstat()
    prev_disks = read_disks()
    t_end = time.monotonic() + args.seconds
    while not stop["flag"] and time.monotonic() < t_end:
        time.sleep(args.interval)
        t = uptime()
        vm = read_vmstat()
        dvm = {k: max(0, vm.get(k, 0) - prev_vm.get(k, 0)) for k in VM_KEYS}
        prev_vm = vm
        disks = {}
        cur_disks = read_disks()
        for dev, cur in cur_disks.items():
            old = prev_disks.get(dev, {k: 0 for k in DISK_FIELDS})
            d = {k: max(0, cur[k] - old.get(k, 0)) for k in DISK_FIELDS}
            if any(d.values()):
                disks[dev] = d
        prev_disks = cur_disks
        mi = read_meminfo()
        emit({"kind": "sample", "t": round(t, 6),
              "meminfo": {k: mi[k] for k in MEMINFO_KEYS if k in mi},
              "vmstat": dvm, "zram": read_zram(), "disks": disks})

    if out is not sys.stdout:
        out.close()
    else:
        sys.stdout.flush()


if __name__ == "__main__":
    main()
