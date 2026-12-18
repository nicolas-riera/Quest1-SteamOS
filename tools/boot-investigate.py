#!/usr/bin/env python3
"""Summarise the six boot investigations from headset captures (AGENTS.md section 6).

    boot-investigate.py initramfs dmesg.txt [dmesg2.txt ...]
    boot-investigate.py visual journal.txt [dmesg.txt ...]
    boot-investigate.py services services.json
    boot-investigate.py gpu cold.log [warm.log]
    boot-investigate.py io boot-io.jsonl [--until SECONDS]
    boot-investigate.py mem boot-mem.jsonl [--services services.json]

The headset samplers are tools/headset-dev/boot-capture.py, boot-io.py and boot-mem.py; the Vulkan
layer logs the `timing:` lines gpu reads and q1logo/q1splash log the markers visual reads. Everything
is standard library, and each command can dump its parsed data with --json.
"""
import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from boot_investigations import analysis  # noqa: E402


def read_text(path):
    if path == "-":
        return sys.stdin.read()
    return Path(path).read_text(encoding="utf-8", errors="replace")


def label(path):
    return Path(path).stem if path != "-" else "stdin"


def table(rows, cols, indent=""):
    if not rows:
        return
    widths = {c: max(len(c), *(len(str(r.get(c, ""))) for r in rows)) for c in cols}
    print(indent + "  ".join(c.ljust(widths[c]) for c in cols))
    print(indent + "  ".join("-" * widths[c] for c in cols))
    for r in rows:
        print(indent + "  ".join(str(r.get(c, "")).ljust(widths[c]) for c in cols))


def fmt_ms(v):
    return "" if v is None else "%.1f ms" % v


def cmd_initramfs(args):
    reports = []
    for path in args.files:
        rep = analysis.parse_initramfs(read_text(path))
        reports.append((label(path), rep))
    if args.json:
        data = dict(reports) if len(reports) > 1 else reports[0][1]
        print(json.dumps(data, indent=2, sort_keys=True))
        return
    for name, rep in reports:
        print("== %s: root=%s userdata=%s format=%s" % (name, rep["root_kind"], rep["userdata_dev"], rep["format"]))
        table(rep["stages"], ["name", "start_s", "end_s", "ms"], "  ")
        print("  to systemd: %s" % (("%.3f s" % rep["total_to_systemd_s"]) if rep["total_to_systemd_s"] is not None else "n/a"))
        if rep["missing_markers"]:
            print("  missing: %s" % ", ".join(rep["missing_markers"]))
        for w in rep["warnings"]:
            print("  warning: %s" % w)
    if len(reports) > 1:
        comp = analysis.compare_initramfs(reports)
        print("== comparison (ms per stage)")
        rows = []
        for r in comp["rows"]:
            row = {"stage": r["stage"]}
            for name, _ in reports:
                row[name] = fmt_ms(r.get(name))
            rows.append(row)
        table(rows, ["stage"] + [n for n, _ in reports], "  ")


def cmd_visual(args):
    reports = []
    for path in args.files:
        rep = analysis.parse_visual(read_text(path))
        reports.append((label(path), rep))
    if args.json:
        data = dict(reports) if len(reports) > 1 else reports[0][1]
        print(json.dumps(data, indent=2, sort_keys=True))
        return
    for name, rep in reports:
        print("== %s" % name)
        for ev in rep["events"]:
            print("  %9.3f s  %-20s %s" % (ev["t_s"], ev["kind"], ev["detail"]))
        if rep["durations"]:
            rows = [{"interval": k, "ms": v["ms"], "from_s": v["start_s"], "to_s": v["end_s"]}
                    for k, v in rep["durations"].items()]
            table(rows, ["interval", "from_s", "to_s", "ms"], "  ")
        if rep["warnings"]:
            for w in rep["warnings"]:
                print("  warning: %s" % w)
        else:
            print("  no black-frame or timeout warnings")


def cmd_services(args):
    cap = json.loads(read_text(args.file))
    rep = analysis.analyze_services(cap)
    if args.json:
        print(json.dumps(rep, indent=2, sort_keys=True))
        return
    print("captured %d units, %d enabled, %d used" % (rep["captured_units"], rep["enabled_count"], rep["used_count"]))
    print("== enabled but not started (%d)" % len(rep["enabled_not_started"]))
    for u in rep["enabled_not_started"]:
        extra = ""
        if u["flags"]:
            extra = " [%s]" % ", ".join(u["flags"])
        print("  %s%s" % (u["unit"], extra))
    print("== critical chains")
    for target, chain in rep["chains"].items():
        if not chain:
            print("  %s: no chain captured" % target)
            continue
        print("  %s: %s" % (target, " -> ".join("%s@%.3f" % (c["unit"], c["start_s"]) for c in chain)))
    for w in rep["notes"]:
        print("  note: %s" % w)


def cmd_gpu(args):
    reports = {}
    for path in args.files:
        reports[label(path)] = analysis.parse_gpu_log(read_text(path))
    if args.json:
        print(json.dumps(reports if len(reports) > 1 else next(iter(reports.values())), indent=2, sort_keys=True))
        return
    for name, rep in reports.items():
        s = rep["summary"]
        print("== %s" % name)
        print("  vkCreateInstance: %s us" % s["instance_create_us"])
        print("  vkCreateDevice: %s us (create %s us, cache %s us)" % (
            s["device_create_us"], s["device_vkcreate_us"], s["device_cache_us"]))
        print("  pipeline cache load: %s KB in %s us; write: %s KB in %s us" % (
            s["cache_load_kb"], s["cache_load_us"], s["cache_write_kb"], s["cache_write_us"]))
        print("  graphics: first %s us, total %s us over %d, slow(>=20ms) %d, max %s us" % (
            s["first_graphics_us"], s["graphics_total_us"], s["graphics_logged"],
            s["graphics_slow_count"], s["graphics_max_us"]))
        print("  compute: first %s us, total %s us over %d" % (
            s["first_compute_us"], s["compute_total_us"], s["compute_logged"]))
    if len(reports) == 2:
        comp = analysis.compare_gpu(reports)
        print("== comparison (%s -> %s)" % tuple(comp["labels"]))
        rows = [{"field": r["field"], comp["labels"][0]: r.get(comp["labels"][0]),
                 comp["labels"][1]: r.get(comp["labels"][1]), "delta": r.get("delta", "")}
                for r in comp["rows"]]
        table(rows, ["field", comp["labels"][0], comp["labels"][1], "delta"], "  ")


def cmd_io(args):
    entries = analysis.parse_jsonl(read_text(args.file))
    rep = analysis.analyze_io(entries, until=args.until, top=args.top)
    if args.json:
        print(json.dumps(rep, indent=2, sort_keys=True, default=list))
        return
    print("samples=%d window=%s totals=%s" % (rep["samples"], rep["window"], rep["totals"]))
    rows = [{"comm": p["comm"], "read_bytes": p["read_bytes"], "rchar": p["rchar"],
             "write_bytes": p["write_bytes"], "majflt": p["majflt"], "blkio_ms": p["blkio_ms"],
             "dstate": p["dstate_samples"], "pids": ",".join(str(x) for x in p["pids"][:4])}
            for p in rep["processes"][:args.top]]
    table(rows, ["comm", "read_bytes", "rchar", "write_bytes", "majflt", "blkio_ms", "dstate", "pids"], "  ")
    if rep["disks"]:
        print("  disks:")
        table(rep["disks"], ["dev", "read_bytes", "write_bytes", "io_ms"], "    ")
    for comm, files in rep["files_by_heavy_process"].items():
        print("  %s new maps/fds (%d shown):" % (comm, len(files)))
        for f in files[:20]:
            print("    %.3f %s %s" % (f["t_s"] or 0, f["how"], f["path"]))


def cmd_mem(args):
    entries = analysis.parse_jsonl(read_text(args.file))
    services = read_text(args.services) if args.services and args.services != "-" else None
    rep = analysis.analyze_memory(entries, low_mb=args.low_mb, services=services)
    if args.json:
        print(json.dumps(rep, indent=2, sort_keys=True))
        return
    print("samples=%d window=%s" % (rep["samples"], rep["window"]))
    print("MemAvailable: start=%s end=%s min=%s KB at %s s" % (
        rep["mem_available_kb"]["start"], rep["mem_available_kb"]["end"],
        rep["mem_available_kb"]["min"], rep["mem_available_kb"]["min_t_s"]))
    print("vmstat totals: %s" % rep["vmstat_totals"])
    print("swap used max: %s KB; swap I/O: %s pages (%s KB)" % (
        rep["swap_used_kb"]["max"], rep["swap_io_pages"], rep["swap_io_kb"]))
    print("low-memory intervals: %d" % len(rep["low_intervals"]))
    print("pressure events: %d" % len(rep["pressure_events"]))
    rows = [{"t_s": e["t_s"], "avail_kb": e["mem_available_kb"], "allocstall": e["allocstall"],
             "pswpin": e["pswpin"], "pswpout": e["pswpout"], "majflt": e["pgmajfault"],
             "units": ",".join(e["units"][:4])} for e in rep["pressure_events"][:20]]
    table(rows, ["t_s", "avail_kb", "allocstall", "pswpin", "pswpout", "majflt", "units"], "  ")
    if rep["zram"]:
        print("zram: %s" % rep["zram"])
    if rep["unit_overlaps"]:
        print("unit-start windows: %d" % len(rep["unit_overlaps"]))
        table([{"t_s": o["t_s"], "units": ",".join(o["units"][:5]), "count": o["unit_count"],
                "allocstall": o["allocstall"], "pswpin": o["pswpin"], "pswpout": o["pswpout"],
                "majflt": o["pgmajfault"], "avail_kb": o["mem_available_kb"]}
               for o in rep["unit_overlaps"][:20]],
              ["t_s", "units", "count", "allocstall", "pswpin", "pswpout", "majflt", "avail_kb"], "  ")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("initramfs")
    p.add_argument("files", nargs="+")
    p.add_argument("--json", action="store_true")
    p.set_defaults(fn=cmd_initramfs)
    p = sub.add_parser("visual")
    p.add_argument("files", nargs="+")
    p.add_argument("--json", action="store_true")
    p.set_defaults(fn=cmd_visual)
    p = sub.add_parser("services")
    p.add_argument("file")
    p.add_argument("--json", action="store_true")
    p.set_defaults(fn=cmd_services)
    p = sub.add_parser("gpu")
    p.add_argument("files", nargs="+")
    p.add_argument("--json", action="store_true")
    p.set_defaults(fn=cmd_gpu)
    p = sub.add_parser("io")
    p.add_argument("file")
    p.add_argument("--until", type=float, default=None)
    p.add_argument("--top", type=int, default=10)
    p.add_argument("--json", action="store_true")
    p.set_defaults(fn=cmd_io)
    p = sub.add_parser("mem")
    p.add_argument("file")
    p.add_argument("--services", default=None)
    p.add_argument("--low-mb", type=int, default=250)
    p.add_argument("--json", action="store_true")
    p.set_defaults(fn=cmd_mem)
    args = ap.parse_args()
    try:
        args.fn(args)
    except (OSError, ValueError, json.JSONDecodeError) as e:
        print("boot-investigate: %s" % e, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
