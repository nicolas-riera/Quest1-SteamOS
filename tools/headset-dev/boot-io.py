#!/usr/bin/env python3
"""Sample per-process storage I/O during a boot or a Steam/SteamVR cold start.

    python3 boot-io.py --seconds 90 --interval 0.25 --out /userdata/boot-io.jsonl

Each sample is one JSON line (JSONL): per-process interval deltas of rchar, read_bytes, write_bytes,
major/minor faults and blkio_ticks (from /proc/<pid>/io, stat, schedstat/stat), D-state samples, disk
sector and busy-time deltas from /proc/diskstats, and newly seen mapped/fd paths for active processes.
Feed the file to `tools/boot-investigate.py io`. Standard library only, read-only, stops on SIGTERM or
after --seconds; put it under `timeout` on the headset (AGENTS.md section 2).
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

VM_KEYS_STAT = ("state", "minflt", "majflt", "blkio_ticks")
DISK_FIELDS = ("read_sectors", "write_sectors", "io_ms")


def uptime():
    with open("/proc/uptime") as f:
        return float(f.read().split()[0])


def boot_id():
    try:
        return Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    except OSError:
        return ""


def read_io(pid):
    try:
        out = {}
        with open("/proc/%s/io" % pid) as f:
            for line in f:
                k, v = line.split(":", 1)
                if k in ("rchar", "read_bytes", "write_bytes"):
                    out[k] = int(v.strip())
        return out
    except (OSError, ValueError):
        return None


def read_stat(pid):
    """state, minflt, majflt, blkio_ticks from /proc/<pid>/stat (comm may hold spaces and parentheses)."""
    try:
        raw = Path("/proc/%s/stat" % pid).read_text()
    except OSError:
        return None
    r = raw.rfind(")")
    if r < 0:
        return None
    fields = raw[r + 2:].split()
    # fields[0] is field 3 (state); field 10 is minflt (index 7), 12 majflt (9), 42 blkio ticks (39)
    if len(fields) < 40:
        return None
    try:
        return {
            "state": fields[0],
            "minflt": int(fields[7]),
            "majflt": int(fields[9]),
            "blkio_ticks": int(fields[39]),
        }
    except ValueError:
        return None


def read_comm(pid):
    try:
        return Path("/proc/%s/comm" % pid).read_text().strip()
    except OSError:
        return str(pid)


def read_disks():
    out = {}
    try:
        with open("/proc/diskstats") as f:
            for line in f:
                tok = line.split()
                if len(tok) < 14:
                    continue
                name = tok[2]
                try:
                    out[name] = {
                        "read_sectors": int(tok[5]),
                        "write_sectors": int(tok[9]),
                        "io_ms": int(tok[6]) + int(tok[12]),
                    }
                except ValueError:
                    continue
    except OSError:
        pass
    return out


def proc_paths(pid, cap=200):
    maps, fds = [], []
    try:
        with open("/proc/%s/maps" % pid) as f:
            for line in f:
                parts = line.split(None, 5)
                if len(parts) == 6:
                    p = parts[5].strip()
                    if p.startswith("/") and p not in maps:
                        maps.append(p)
                        if len(maps) >= cap:
                            break
    except OSError:
        pass
    try:
        for name in os.listdir("/proc/%s/fd" % pid):
            try:
                target = os.readlink("/proc/%s/fd/%s" % (pid, name))
            except OSError:
                continue
            if target.startswith("/") and target not in fds:
                fds.append(target)
                if len(fds) >= cap:
                    break
    except OSError:
        pass
    return maps, fds


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--interval", type=float, default=0.25)
    ap.add_argument("--seconds", type=float, default=90.0)
    ap.add_argument("--out", default="-", help="JSONL output (default stdout)")
    ap.add_argument("--all", action="store_true", help="also emit processes with no I/O delta in the sample")
    args = ap.parse_args()
    if args.interval <= 0.02:
        ap.error("--interval must be > 0.02 s")

    stop = {"flag": False}

    def on_signal(_s, _f):
        stop["flag"] = True

    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)

    out = sys.stdout if args.out == "-" else open(args.out, "w", buffering=1)
    emit = (lambda obj: out.write(json.dumps(obj, separators=(",", ":")) + "\n")) if out is not sys.stdout \
        else (lambda obj: (sys.stdout.write(json.dumps(obj, separators=(",", ":")) + "\n"), sys.stdout.flush()))

    hz = float(os.sysconf("SC_CLK_TCK"))
    emit({"kind": "start", "boot_id": boot_id(), "hz": hz, "interval": args.interval,
          "seconds": args.seconds, "start_uptime_s": uptime()})

    def counters(pid):
        io, st = read_io(pid), read_stat(pid)
        if io is None or st is None:
            return None, None
        return {"rchar": io.get("rchar", 0), "read_bytes": io.get("read_bytes", 0), "write_bytes": io.get("write_bytes", 0),
                "minflt": st["minflt"], "majflt": st["majflt"], "blkio_ticks": st["blkio_ticks"]}, st

    # what runs already: what it did before is not this window's
    prev_proc = {pid: c for pid in os.listdir("/proc") if pid.isdigit() for c in [counters(pid)[0]] if c}
    prev_disk = read_disks()
    seen_paths = {}
    t_end = time.monotonic() + args.seconds
    while not stop["flag"] and time.monotonic() < t_end:
        time.sleep(args.interval)
        t = uptime()
        pids = [n for n in os.listdir("/proc") if n.isdigit()]
        procs = []
        active = []
        for pid in pids:
            cur, st = counters(pid)
            if cur is None:
                continue
            old = prev_proc.get(pid)
            prev_proc[pid] = cur
            if old is None:
                delta = dict(cur)  # new process: everything it did so far belongs to this window
            else:
                delta = {k: max(0, cur[k] - old.get(k, 0)) for k in cur}
            dstate = st["state"] == "D"
            interesting = dstate or any(v for v in delta.values())
            if not interesting and not args.all:
                continue
            entry = {"pid": int(pid), "comm": read_comm(pid), "dstate": dstate}
            entry.update(delta)
            procs.append(entry)
            if interesting:
                active.append((pid, entry["comm"]))
        # forget exited pids so a reused pid starts from zero instead of a negative delta
        live = set(pids)
        for pid in list(prev_proc):
            if pid not in live:
                del prev_proc[pid]
                seen_paths.pop(pid, None)

        disks = {}
        cur_disk = read_disks()
        for dev, cur in cur_disk.items():
            old = prev_disk.get(dev, {"read_sectors": 0, "write_sectors": 0, "io_ms": 0})
            d = {k: max(0, cur[k] - old.get(k, 0)) for k in DISK_FIELDS}
            if any(d.values()):
                disks[dev] = d
        prev_disk = cur_disk

        sample = {"kind": "sample", "t": round(t, 6), "procs": procs, "disks": disks}
        emit(sample)

        for pid, comm in active:
            maps, fds = proc_paths(pid)
            seen = seen_paths.setdefault(pid, {"map": set(), "fd": set()})
            new_maps = [p for p in maps if p not in seen["map"]]
            new_fds = [p for p in fds if p not in seen["fd"]]
            if not new_maps and not new_fds:
                continue
            seen["map"].update(new_maps)
            seen["fd"].update(new_fds)
            emit({"kind": "files", "t": round(t, 6), "pid": int(pid), "comm": comm,
                  "new_maps": new_maps, "new_fds": new_fds})

    if out is not sys.stdout:
        out.close()
    else:
        sys.stdout.flush()


if __name__ == "__main__":
    main()
