#!/usr/bin/env python3
"""Capture a boot's systemd state on the headset for the inherited-services investigation.

    python3 boot-capture.py [--out services.json]

Writes one JSON file (stdout by default): every unit's properties from `systemctl show`, the enabled
unit files, socket/timer activations, D-Bus service files, the unit files and drop-ins (for the
activation and dependency checks), and `systemd-analyze critical-chain` for the boot targets.
Run it after the boot has settled (or after the services under study started); analysis is done on the
PC by `tools/boot-investigate.py services services.json`. Standard library only, read-only.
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
import subprocess
import sys
from pathlib import Path

UNIT_TYPES = "service,socket,target,timer,mount,path,automount,swap"
SHOW_PROPS = [
    "Id", "Description", "LoadState", "ActiveState", "SubState", "FragmentPath", "DropInPaths",
    "After", "Requires", "Wants", "BindsTo", "Requisite", "RequiredBy", "WantedBy",
    "TriggeredBy", "Triggers", "BusName", "DBusName",
    "ActiveEnterTimestampMonotonic", "ExecMainStartTimestampMonotonic",
    "ExecMainExitTimestampMonotonic", "InactiveEnterTimestampMonotonic",
]
CHAIN_TARGETS = ["multi-user.target", "steam.service", "monado.service", "quest1-steamvr.service"]
MAX_FILE = 65536


def run(cmd, timeout=30, keep_stdout=False):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        return r.stdout if (r.returncode == 0 or keep_stdout) else ""
    except (OSError, subprocess.SubprocessError):
        return ""


def systemctl(*args):
    return run(["systemctl"] + list(args))


def enabled_unit_files():
    out = systemctl("list-unit-files", "--type=" + UNIT_TYPES, "--no-legend", "--plain")
    enabled = []
    for line in out.splitlines():
        tok = line.split()
        if len(tok) >= 2 and tok[1] in ("enabled", "enabled-runtime", "alias") and tok[0].endswith((".service", ".socket", ".target", ".timer", ".mount", ".path")):
            if tok[1] != "alias" and "@" not in tok[0]:  # templates need an instance; they never start by themselves
                enabled.append(tok[0])
    return sorted(set(enabled))


def unit_names():
    names = set(enabled_unit_files())
    out = systemctl("list-units", "--all", "--type=" + UNIT_TYPES, "--no-legend", "--plain")
    for line in out.splitlines():
        tok = line.split()
        if tok and tok[0].lstrip("●").endswith((".service", ".socket", ".target", ".timer", ".mount", ".path")) and "@" not in tok[0]:
            names.add(tok[0].lstrip("●"))
    return sorted(names)


def show_units(names):
    """`systemctl show` blocks -> {unit: properties}. Id= identifies each block."""
    if not names:
        return {}
    args = ["show", "--no-pager"] + ["-p" + p for p in SHOW_PROPS]
    # keep the argument list comfortably below ARG_MAX
    units = {}
    for i in range(0, len(names), 120):
        # a batch with one missing unit exits nonzero while still printing the found units
        out = run(["systemctl"] + args + ["--"] + names[i:i + 120], keep_stdout=True)
        cur = None
        props = {}
        for line in out.splitlines():
            if line.startswith("-- ") or not line.strip():
                if cur and props:
                    units[cur] = props
                cur, props = None, {}
                continue
            if "=" not in line:
                continue
            k, v = line.split("=", 1)
            if k == "Id":
                cur = v
            if cur:
                props[k] = v
        if cur and props:
            units[cur] = props
    # make sure every requested name has an entry (a unit file that is not loaded shows LoadState=not-found)
    for n in names:
        if n not in units:
            units[n] = {"Id": n, "ActiveState": "not-found", "LoadState": "not-found",
                        "FragmentPath": "", "DropInPaths": ""}
    return units


def unit_files(units):
    """The main unit files and drop-ins, for activation and dependency checks."""
    files = {}
    root = Path("/")
    for u in units.values():
        paths = []
        fp = u.get("FragmentPath") or ""
        if fp:
            paths.append(fp)
        for d in (u.get("DropInPaths") or "").split():
            paths.append(d)
        out = []
        for p in paths:
            if p in files:
                out.append({"path": p, "text": files[p]})
                continue
            if not p.startswith("/") or ".." in Path(p).parts:
                continue
            try:
                local = root / p.lstrip("/")
                if not local.is_file():
                    continue
                data = local.read_text(encoding="utf-8", errors="replace")[:MAX_FILE]
            except OSError:
                continue
            files[p] = data
            out.append({"path": p, "text": data})
        if out:
            u["files"] = {e["path"]: e["text"] for e in out}
    return files


def parse_sockets():
    out = systemctl("list-sockets", "--all", "--no-legend", "--plain")
    rows = []
    for line in out.splitlines():
        tok = line.split()
        if not tok:
            continue
        idx = next((i for i, t in enumerate(tok) if t.endswith(".socket")), None)
        if idx is None:
            continue
        rows.append({"listen": " ".join(tok[:idx]), "unit": tok[idx],
                     "activates": tok[idx + 1] if idx + 1 < len(tok) else ""})
    return rows


def parse_timers():
    out = systemctl("list-timers", "--all", "--no-legend", "--plain")
    rows = []
    for line in out.splitlines():
        tok = line.split()
        idx = next((i for i, t in enumerate(tok) if t.endswith(".timer")), None)
        if idx is None:
            continue
        activates = tok[idx + 1] if idx + 1 < len(tok) else ""
        rows.append({"unit": tok[idx], "activates": activates})
    return rows


def dbus_services():
    rows = []
    dirs = ["/usr/share/dbus-1/system-services", "/usr/local/share/dbus-1/system-services",
            "/etc/dbus-1/system-services"]
    for d in dirs:
        base = Path(d)
        if not base.is_dir():
            continue
        for f in sorted(base.glob("*.service")):
            try:
                text = f.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            row = {"file": str(f)}
            for line in text.splitlines():
                line = line.strip()
                if line.startswith("Name="):
                    row["name"] = line.split("=", 1)[1]
                elif line.startswith("SystemdService="):
                    row["systemd_service"] = line.split("=", 1)[1]
            rows.append(row)
    return rows


def critical_chains():
    parts = []
    for t in CHAIN_TARGETS:
        out = run(["systemd-analyze", "critical-chain", "--no-pager", t], timeout=30)
        parts.append("### %s\n%s" % (t, out.strip()))
    return "\n\n".join(parts)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default="-", help="output JSON file (default stdout)")
    ap.add_argument("--no-chains", action="store_true", help="skip systemd-analyze critical-chain")
    args = ap.parse_args()

    names = unit_names()
    units = show_units(names)
    unit_files(units)
    try:
        uptime = float(Path("/proc/uptime").read_text().split()[0])
    except OSError:
        uptime = None
    capture = {
        "boot_id": Path("/proc/sys/kernel/random/boot_id").read_text().strip()
        if Path("/proc/sys/kernel/random/boot_id").exists() else "",
        "captured_uptime_s": uptime,
        "units": units,
        "enabled": enabled_unit_files(),
        "sockets": parse_sockets(),
        "timers": parse_timers(),
        "dbus_services": dbus_services(),
        "critical_chain_raw": "" if args.no_chains else critical_chains(),
    }
    text = json.dumps(capture, indent=1, sort_keys=True)
    if args.out == "-":
        sys.stdout.write(text + "\n")
    else:
        Path(args.out).write_text(text + "\n", encoding="utf-8")
        print("captured %d units, %d enabled into %s" % (len(units), len(capture["enabled"]), args.out))


if __name__ == "__main__":
    main()
