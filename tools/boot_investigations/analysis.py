"""Parsers and summaries for the six boot investigations (pure standard library, host or headset).

Every function takes text/parsed data and returns a dict; the CLI (tools/boot-investigate.py) formats it.
Measurement comes from the headset (AGENTS.md section 6); these functions turn one boot's log, journal,
capture or sampler file into the numbers each investigation asks for, and the unit tests feed them
synthetic captures covering the expected and broken cases.
"""

import json
import re
from pathlib import Path

TS_RE = re.compile(r"^\s*\[\s*([0-9]+(?:\.[0-9]+)?)\]\s*(.*)$")
NUM_RE = r"([0-9]+(?:\.[0-9]+)?)"


def timestamped_lines(text):
    """Yield (monotonic_seconds, message) for dmesg and journalctl -o short-monotonic lines.

    dmesg:    [    3.088690] holo-init: mode=holo
    journal:  [    9.771923] hostname unit[123]: message
    """
    for raw in text.splitlines():
        m = TS_RE.match(raw)
        if m:
            yield float(m.group(1)), m.group(2)


def _split_words(value):
    """A systemd space-separated property value as a list (empty string -> [])."""
    if not value:
        return []
    if isinstance(value, (list, tuple)):
        return [str(v) for v in value if str(v)]
    return str(value).split()


def _as_float(value, default=None):
    try:
        if value in (None, ""):
            return default
        return float(value)
    except (TypeError, ValueError):
        return default


def _ms(start, end):
    if start is None or end is None:
        return None
    return round((end - start) * 1000.0, 1)


# ---------------------------------------------------------------------------------------------------------
# 1. Initramfs and filesystem mounts
# ---------------------------------------------------------------------------------------------------------

def parse_initramfs(text):
    """Time root discovery, mounting and the handoff to systemd from dmesg/journal lines.

    New boots (initrd/init since 2026-12-18) log `holo-init: phase=<name> t=<uptime>`:
      start, gadget, network, discover-start, discover, mount-start, userdata-mounted,
      loop-start, loop-mounted, root, handoff-start, switch-root.
    Older logs only have mode=, gadget on, usb0 up, userdata=, root:, switching to holo; those are
    accepted as a fallback and the missing detail is reported, not guessed.
    """
    phases, extra, legacy = {}, {}, {}
    legacy_meta = {}
    systemd_start = None
    mount_failed = False
    for t, msg in timestamped_lines(text):
        if "systemd[1]:" in msg and systemd_start is None:
            systemd_start = t
        if "holo-init:" not in msg:
            continue
        body = msg.split("holo-init:", 1)[1].strip()
        if "holo mount failed" in body:
            mount_failed = True
        m = re.search(r"\bphase=([A-Za-z0-9_-]+)\b", body)
        if m:
            name = m.group(1)
            mt = re.search(r"\bt=([0-9]+(?:\.[0-9]+)?)\b", body)
            phases[name] = float(mt.group(1)) if mt else t
            extra[name] = body
            continue
        if body.startswith("mode="):
            legacy.setdefault("start", t)
            legacy_meta["mode"] = body.split("=", 1)[1]
        elif body.startswith("gadget on"):
            legacy.setdefault("gadget", t)
            legacy_meta["gadget"] = "ok"
        elif "gadget bind FAILED" in body:
            legacy.setdefault("gadget", t)
            legacy_meta["gadget"] = "failed"
        elif body.startswith("usb0 up"):
            legacy.setdefault("network", t)
        elif body.startswith("userdata="):
            legacy.setdefault("discover", t)
            legacy_meta["userdata_dev"] = body.split("=", 1)[1]
        else:
            rm = re.match(r"root:\s*(\S+)", body)
            if rm:
                legacy.setdefault("root", t)
                legacy_meta["root_kind"] = rm.group(1)
            elif body.startswith("switching to holo"):
                legacy.setdefault("switch-root", t)

    new_phases = bool(phases)
    pts = dict(legacy)
    pts.update(phases)
    root_kind = legacy_meta.get("root_kind")
    if "root" in extra:
        rm = re.search(r"\broot=([A-Za-z0-9_.-]+)", extra["root"])
        if rm:
            root_kind = rm.group(1)
    if "discover" in extra:
        dm = re.search(r"\buserdata=(\S+)", extra["discover"])
        if dm:
            legacy_meta["userdata_dev"] = dm.group(1)
    if "gadget" in extra and "FAILED" in extra["gadget"]:
        legacy_meta["gadget"] = "failed"

    stages = []

    def add(name, a, b):
        if a is not None and b is not None and b >= a - 0.0005:
            stages.append({"name": name, "start_s": round(a, 6), "end_s": round(b, 6), "ms": _ms(a, b)})

    start = pts.get("start")
    add("kernel & initramfs setup", 0.0, start)
    add("USB gadget bind", start, pts.get("gadget"))
    add("USB network", pts.get("gadget"), pts.get("network"))
    add("userdata discovery", pts.get("network"), pts.get("discover"))
    base = pts.get("discover")
    if "userdata-mounted" in phases:
        add("userdata mount", phases.get("discover", base), phases["userdata-mounted"])
        base = phases["userdata-mounted"]
    if "loop-mounted" in phases:
        add("loop setup & mount", phases.get("userdata-mounted", base), phases["loop-mounted"])
        base = phases["loop-mounted"]
    add("root setup", base, pts.get("root"))
    add("handoff (display, rescue)", pts.get("root"), pts.get("switch-root"))
    add("switch_root -> systemd", pts.get("switch-root"), systemd_start)

    expected = ["start", "gadget", "network", "discover", "root", "switch-root"]
    if new_phases:
        expected += ["userdata-mounted"]
        if root_kind == "holo.img":
            expected += ["loop-mounted"]
    missing = [p for p in expected if p not in pts]
    if systemd_start is None:
        missing.append("systemd[1]")

    warnings = []
    if not new_phases:
        warnings.append("no phase markers: boot image predates the 2026-12-18 initrd timings")
    if mount_failed:
        warnings.append("initramfs logged 'holo mount failed'")
    if legacy_meta.get("gadget") == "failed":
        warnings.append("USB gadget bind failed")
    if root_kind is None:
        warnings.append("root kind not logged")

    return {
        "format": "phases" if new_phases else "legacy",
        "root_kind": root_kind,
        "userdata_dev": legacy_meta.get("userdata_dev"),
        "phases": {k: round(v, 6) for k, v in sorted(pts.items(), key=lambda kv: kv[1])},
        "stages": stages,
        "systemd_start_s": round(systemd_start, 6) if systemd_start is not None else None,
        "total_to_systemd_s": round(systemd_start, 6) if systemd_start is not None else None,
        "missing_markers": missing,
        "warnings": warnings,
    }


def compare_initramfs(reports):
    """Side-by-side stage totals for direct-userdata and loop-backed boots (list of (label, report))."""
    keys = []
    for _, rep in reports:
        for st in rep["stages"]:
            if st["name"] not in keys:
                keys.append(st["name"])
    rows = []
    for k in keys:
        row = {"stage": k}
        for label, rep in reports:
            st = next((s for s in rep["stages"] if s["name"] == k), None)
            row[label] = st["ms"] if st else None
        rows.append(row)
    totals = {label: rep["total_to_systemd_s"] for label, rep in reports}
    return {"rows": rows, "total_to_systemd_s": totals}


# ---------------------------------------------------------------------------------------------------------
# 6. Earlier visual feedback
# ---------------------------------------------------------------------------------------------------------

VISUAL_EVENTS = [
    ("audio_ready", re.compile(r"q1splash-play: audio output ready")),
    ("logo_blanked", re.compile(r"q1logo: panels blanked \((.*?)\)")),
    ("logo_on", re.compile(r"q1logo: logo on the panels")),
    ("logo_handover", re.compile(r"q1logo: handed over to q1splash")),
    ("logo_to_monado", re.compile(r"q1logo: Monado is up: left to it")),
    ("splash_cached", re.compile(r"q1splash: cached first frame on the panels")),
    ("splash_animated", re.compile(r"q1splash: first animated frame on the panels")),
    ("splash_frames", re.compile(r"q1splash: (\d+) frames shown, (\d+) failed commits")),
    ("splash_handover", re.compile(r"q1splash: panels handed over with the last frame")),
    ("splash_blanked", re.compile(r"q1splash: panels blanked \((.*?)\)")),
    ("splash_headset_off", re.compile(r"q1splash: headset removed, panels off")),
    ("splash_headset_on", re.compile(r"q1splash: headset worn, panels on")),
    ("steamvr_on_panels", re.compile(r"direct scanout: on the panels")),
]


def parse_visual(text):
    """Timeline from bootloader frame (kernel start, time 0) to q1splash and SteamVR taking the panels.

    The bootloader logo is already on the panels when the kernel starts (the signed XBL/ABL part is never
    timed from inside Linux), so `logo_on` is the gap from the kernel handoff to the initramfs logo
    (q1logo replacing the bootloader's frame). Warnings flag markers of black frames or a fixed timeout
    being hit; normal panel-off while unworn (headset removed) is not a black-frame warning.
    """
    events = []
    for t, msg in timestamped_lines(text):
        for kind, rx in VISUAL_EVENTS:
            m = rx.search(msg)
            if not m:
                continue
            detail = m.group(1) if m.groups() else ""
            if kind == "splash_frames":
                detail = {"frames": int(m.group(1)), "failed": int(m.group(2))}
            events.append((t, kind, detail))
            break
    events.sort(key=lambda e: e[0])

    first = {}
    for t, kind, detail in events:
        if kind not in first:
            first[kind] = (t, detail)
    durations = {}

    def dur(name, a, b):
        if a in first and b in first and first[b][0] >= first[a][0]:
            durations[name] = {"from": a, "to": b, "ms": _ms(first[a][0], first[b][0]),
                               "start_s": round(first[a][0], 6), "end_s": round(first[b][0], 6)}

    dur("kernel_to_initramfs_logo", "start", "logo_on")
    dur("initramfs_logo_to_cached_frame", "logo_on", "splash_cached")
    dur("initramfs_logo_to_first_animated_frame", "logo_on", "splash_animated")
    dur("first_animated_frame_to_movie_end", "splash_animated", "splash_frames")
    dur("movie_end_to_panel_handover", "splash_frames", "splash_handover")
    dur("movie_end_to_steamvr_on_panels", "splash_frames", "steamvr_on_panels")
    dur("initramfs_logo_to_steamvr_on_panels", "logo_on", "steamvr_on_panels")

    # explicit aliases used by the CLI and tests
    t_logo = first.get("logo_on", (None,))[0]
    t_cached = first.get("splash_cached", (None,))[0]
    t_anim = first.get("splash_animated", (None,))[0]
    t_hand = first.get("splash_handover", (None,))[0]
    t_vr = first.get("steamvr_on_panels", (None,))[0]
    frames = first.get("splash_frames", (None, {"frames": 0, "failed": 0}))[1]

    warnings = []
    if "logo_blanked" in first:
        warnings.append("q1logo blanked the panels (%s) at %.3f s" % (first["logo_blanked"][1],
                                                                     first["logo_blanked"][0]))
    if "splash_blanked" in first:
        warnings.append("q1splash blanked the panels (%s) at %.3f s" % (first["splash_blanked"][1],
                                                                       first["splash_blanked"][0]))
    if isinstance(frames, dict) and frames.get("failed", 0) > 0:
        warnings.append("q1splash had %d failed commits" % frames["failed"])
    if "logo_blanked" in first or "splash_blanked" in first:
        pass
    if any(k in first and ("no boot animation in time" in str(first[k][1]) or
                           "nothing shown in time" in str(first[k][1]))
           for k in ("logo_blanked", "splash_blanked")):
        warnings.append("panel-blanking timeout reached (q1logo 90 s / q1splash 60 s)")
    if t_logo is not None and (t_cached is not None or t_anim is not None) and \
            t_cached is None and t_anim is None:
        warnings.append("q1splash showed no frame after the initramfs logo")
    if t_anim is not None and "logo_on" not in first:
        warnings.append("no q1logo logo marker before the boot animation")
    if t_anim is not None and t_cached is None:
        warnings.append("q1splash had no cached first frame marker before the first animated frame")
    if t_hand is not None and t_cached is not None and t_hand + 0.25 < t_cached:
        warnings.append("q1logo handed the panels over before q1splash committed its cached frame")
    if t_hand is not None and t_vr is None:
        warnings.append("panels handed over but SteamVR's first on-panels marker is missing")
    if t_vr is not None and t_hand is None and t_anim is not None:
        warnings.append("SteamVR reached the panels but q1splash never logged the handover")
    if not first:
        warnings.append("no boot animation markers in this log")

    return {
        "events": [{"t_s": round(t, 6), "kind": kind, "detail": detail} for t, kind, detail in events],
        "first": {k: round(v[0], 6) for k, v in first.items()},
        "durations": durations,
        "kernel_to_initramfs_logo_ms": _ms(0.0, t_logo),
        "initramfs_logo_to_first_animated_ms": _ms(t_logo, t_anim),
        "first_animated_to_handover_ms": _ms(t_anim, t_hand),
        "initramfs_logo_to_steamvr_ms": _ms(t_logo, t_vr),
        "frames": frames if isinstance(frames, dict) else None,
        "warnings": warnings,
    }


def blanking_timeouts_from_sources(root):
    """The panel-blanking timeouts that must stay in force (q1logo 90 s, q1splash hold 60 s)."""
    root = Path(root)
    out = {}
    splash = root / "src/q1splash/q1splash.c"
    logo = root / "src/q1splash/q1logo.c"
    if splash.exists():
        text = splash.read_text(encoding="utf-8", errors="replace")
        m = re.search(r"getenv\(\"Q1SPLASH_HOLD_S\"\);\s*\n?\s*int left_ms = \(e \? atoi\(e\) : (\d+)\)", text)
        if not m:
            m = re.search(r"atoi\(e\) : (\d+)", text)
        if m:
            out["splash_hold_s"] = int(m.group(1))
    if logo.exists():
        text = logo.read_text(encoding="utf-8", errors="replace")
        m = re.search(r"#define GIVE_UP_S\s+(\d+)", text)
        if m:
            out["logo_give_up_s"] = int(m.group(1))
    return out


# ---------------------------------------------------------------------------------------------------------
# 3. Inherited SteamOS services
# ---------------------------------------------------------------------------------------------------------

def parse_show_properties(text):
    """Parse `systemctl show` key=value output into a dict."""
    props = {}
    for line in text.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            if k and not k.startswith("#"):
                props[k.strip()] = v.strip()
    return props


def parse_sockets_lines(text):
    """Parse `systemctl list-sockets --no-legend` lines into {listen, unit, activates}.

    The LISTEN column can hold spaces (e.g. 'kobject-uevent 1'), so the first token ending in .socket
    marks the UNIT column.
    """
    out = []
    for line in text.splitlines():
        tokens = line.split()
        if not tokens or tokens[0].upper() == "LISTEN":
            continue
        idx = next((i for i, tok in enumerate(tokens) if tok.endswith(".socket")), None)
        if idx is None:
            continue
        listen = " ".join(tokens[:idx])
        unit = tokens[idx]
        activates = tokens[idx + 1] if idx + 1 < len(tokens) else ""
        out.append({"listen": listen, "unit": unit, "activates": activates})
    return out


def parse_dbus_service_file(text):
    """Name= and SystemdService= from a D-Bus .service file."""
    out = {}
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("Name="):
            out["name"] = line.split("=", 1)[1]
        elif line.startswith("SystemdService="):
            out["systemd_service"] = line.split("=", 1)[1]
    return out


def _unit_time(u, prefer_start=True):
    keys = ("ExecMainStartTimestampMonotonic", "ActiveEnterTimestampMonotonic",
            "ExecMainExitTimestampMonotonic") if prefer_start else (
        "ActiveEnterTimestampMonotonic", "ExecMainStartTimestampMonotonic",
        "ExecMainExitTimestampMonotonic")
    for k in keys:
        v = _as_float(u.get(k))
        if v and v > 0:
            return v / 1e6
    return None


def unit_started(u):
    """Whether the unit ran in this boot (state resets every boot; timestamps are monotonic)."""
    state = str(u.get("ActiveState", ""))
    if state in ("active", "activating", "reloading", "deactivating"):
        return True
    for k in ("ActiveEnterTimestampMonotonic", "ExecMainStartTimestampMonotonic",
              "ExecMainExitTimestampMonotonic"):
        v = _as_float(u.get(k))
        if v and v > 0:
            return True
    return False


def _unit_files_text(u):
    files = u.get("files") or {}
    if isinstance(files, str):
        return files
    return "\n".join(str(v) for v in files.values())


def _compute_chain(units, times, end):
    if end not in times:
        return []
    chain = [end]
    seen = {end}
    cur = end
    while True:
        u = units.get(cur, {})
        deps = set()
        for key in ("After", "Requires", "Wants", "BindsTo", "Requisite"):
            deps.update(_split_words(u.get(key)))
        candidates = [d for d in deps if d in times and d not in seen and times[d] <= times[cur] + 0.05]
        if not candidates:
            break
        prev = max(candidates, key=lambda d: times[d])
        chain.append(prev)
        seen.add(prev)
        cur = prev
    chain.reverse()
    out = []
    for i, name in enumerate(chain):
        nxt = chain[i + 1] if i + 1 < len(chain) else None
        out.append({"unit": name, "start_s": round(times[name], 6),
                    "to_next_ms": _ms(times[name], times[nxt]) if nxt else None})
    return out


def analyze_services(capture):
    """Compare the boot chain and used units with enabled units; flag activation and offline/recovery risks."""
    raw_units = capture.get("units", [])
    units = {}
    if isinstance(raw_units, dict):
        for name, props in raw_units.items():
            if isinstance(props, dict):
                d = dict(props)
                d.setdefault("Id", name)
                units[name] = d
    else:
        for u in raw_units:
            if isinstance(u, dict):
                name = u.get("Id") or u.get("Unit") or u.get("name")
                if name:
                    units[name] = u
    enabled = []
    for e in capture.get("enabled", []):
        if isinstance(e, dict):
            e = e.get("unit") or e.get("name") or ""
        if e:
            enabled.append(e)
    # deduplicate preserving order
    seen_en = set()
    enabled = [e for e in enabled if not (e in seen_en or seen_en.add(e))]

    sockets = capture.get("sockets", [])
    if isinstance(sockets, str):
        sockets = parse_sockets_lines(sockets)
    timers = capture.get("timers", [])
    dbus_services = capture.get("dbus_services", [])

    socket_map = {}
    for s in sockets:
        act = s.get("activates") or ""
        if act and act != "-":
            socket_map.setdefault(act, []).append("%s (%s)" % (s.get("unit", "?"), s.get("listen", "")))
        # some systemd versions name the property differently
        act2 = s.get("Triggers") or s.get("Triggers") or s.get("Unit")
        if isinstance(act2, str) and act2 and act2 != s.get("unit") and act2 != act:
            socket_map.setdefault(act2, []).append(str(s.get("unit", "?")))

    timer_map = {}
    for tm in timers:
        if not isinstance(tm, dict):
            continue
        tname = tm.get("unit") or tm.get("Id") or ""
        target = tm.get("activates") or tm.get("Unit") or ""
        if not target and tname.endswith(".timer"):
            target = tname[: -len(".timer")] + ".service"
        if target:
            timer_map.setdefault(target, []).append(tname or "timer")

    dbus_map = {}
    for d in dbus_services:
        if isinstance(d, dict) and d.get("systemd_service"):
            dbus_map.setdefault(d["systemd_service"], []).append(d.get("name") or d.get("file") or "dbus")

    # reverse dependencies from all captured units
    reverse_required, reverse_wanted, reverse_after = {}, {}, {}
    for name, u in units.items():
        for key, dest in (("Requires", reverse_required), ("BindsTo", reverse_required),
                          ("Requisite", reverse_required), ("Wants", reverse_wanted),
                          ("After", reverse_after)):
            for dep in _split_words(u.get(key)):
                dest.setdefault(dep, set()).add(name)

    times = {}
    used = []
    for name, u in units.items():
        if unit_started(u):
            st = _unit_time(u)
            active = _as_float(u.get("ActiveEnterTimestampMonotonic"))
            exit_t = _as_float(u.get("ExecMainExitTimestampMonotonic"))
            if st is not None:
                times[name] = st
            used.append({
                "unit": name,
                "start_s": round(st, 6) if st is not None else None,
                "active_s": round(active / 1e6, 6) if active else None,
                "run_ms": round((exit_t - _as_float(u.get("ExecMainStartTimestampMonotonic"))) / 1000.0, 1)
                if exit_t and _as_float(u.get("ExecMainStartTimestampMonotonic")) else None,
                "state": u.get("ActiveState", ""),
                "sub": u.get("SubState", ""),
            })
    used.sort(key=lambda r: (r["start_s"] is None, r["start_s"] or 0, r["unit"]))

    # times for chain targets that are active but have no ExecMainStart
    for name, u in units.items():
        if name not in times:
            t = _unit_time(u)
            if t is not None:
                times[name] = t

    unused = []
    for name in enabled:
        u = units.get(name)
        if u is None:
            unused.append({"unit": name, "flags": ["not-loaded-or-not-captured"], "details": {},
                           "used": False})
            continue
        if unit_started(u):
            continue
        flags, details = [], {}
        files_text = _unit_files_text(u)
        # socket activation
        sock = list(socket_map.get(name, []))
        for key in ("TriggeredBy", "Triggers"):
            for v in _split_words(u.get(key)):
                if v.endswith(".socket") and v not in sock:
                    sock.append(v)
        if sock or re.search(r"^\s*(ListenStream|ListenDatagram|ListenFIFO|ListenSequentialPacket)=", files_text, re.M):
            if sock or name.endswith(".socket"):
                flags.append("socket-activated")
                details["socket"] = sock
        # D-Bus activation
        dbus = list(dbus_map.get(name, []))
        for key in ("BusName", "DBusName"):
            if u.get(key):
                dbus.append(u[key])
        if not dbus:
            for m in re.finditer(r"^\s*(?:DBusName|BusName)=(\S+)", files_text, re.M):
                dbus.append(m.group(1))
        if dbus:
            flags.append("dbus-activated")
            details["dbus"] = sorted(set(dbus))
        # timer
        tim = list(timer_map.get(name, []))
        for key in ("TriggeredBy",):
            for v in _split_words(u.get(key)):
                if v.endswith(".timer") and v not in tim:
                    tim.append(v)
        if tim:
            flags.append("timer-activated")
            details["timer"] = sorted(set(tim))
        # offline startup dependency
        offline = []
        for key in ("After", "Wants", "Requires", "BindsTo"):
            for v in _split_words(u.get(key)):
                if v == "network-online.target":
                    offline.append("%s=%s" % (key, v))
        if "network-online.target" in files_text:
            offline.append("unit file mentions network-online.target")
        if re.search(r"\b(NetworkManager-wait-online|systemd-networkd-wait-online)\b", files_text):
            offline.append("unit file waits for network online")
        if offline:
            flags.append("offline-sensitive")
            details["offline"] = sorted(set(offline))
        # dependencies of other units on this one
        req = set(_split_words(u.get("RequiredBy"))) | reverse_required.get(name, set())
        want = set(_split_words(u.get("WantedBy"))) | reverse_wanted.get(name, set())
        afters = reverse_after.get(name, set())
        if req:
            flags.append("required-by")
            details["required_by"] = sorted(req)
        if want:
            flags.append("wanted-by")
            details["wanted_by"] = sorted(want)
        if afters:
            details["ordered-after-by"] = sorted(afters)
        text_l = (name + " " + str(u.get("Description", ""))).lower()
        if re.search(r"recover|rescue|emergency|debug-shell|coredump|pstore", text_l):
            flags.append("recovery-related")
        if not flags:
            flags.append("unused-no-activation-flags")
        unused.append({"unit": name, "flags": flags, "details": details, "used": False,
                       "description": u.get("Description", ""),
                       "fragment": u.get("FragmentPath", "")})

    chains = {}
    for target in ("multi-user.target", "steam.service", "monado.service", "quest1-steamvr.service"):
        chains[target] = _compute_chain(units, times, target)
    chain_raw = capture.get("critical_chain_raw", "")
    return {
        "enabled_count": len(enabled),
        "captured_units": len(units),
        "used_count": len(used),
        "used": used,
        "enabled_not_started": unused,
        "chains": chains,
        "critical_chain_raw": chain_raw,
        "notes": ["Flags are checks before disabling anything: required-by and ordered-after relationships, "
                  "socket/D-Bus/timer activation, network-online dependencies and recovery units."],
    }


# ---------------------------------------------------------------------------------------------------------
# 4. GPU initialization and shader caches
# ---------------------------------------------------------------------------------------------------------

GPU_PATTERNS = [
    ("instance", re.compile(r"timing: vkCreateInstance (\d+) us")),
    ("device", re.compile(r"timing: vkCreateDevice (\d+) us \(create (\d+) us, cache (\d+) us\)")),
    ("cache_load", re.compile(r"timing: pipeline cache load (\d+) KB in (\d+) us")),
    ("cache_write", re.compile(r"timing: pipeline cache write (\d+) KB in (\d+) us")),
    ("graphics", re.compile(r"timing: graphics pipeline #(\d+) n=(\d+) (\d+) us cache (\d+) KB")),
    ("compute", re.compile(r"timing: compute pipeline #(\d+) n=(\d+) (\d+) us")),
]


def parse_gpu_log(text):
    """Timings logged by the Vulkan layer (quest1_compat timing lines) for one process log."""
    out = {"instance_us": [], "device": [], "cache_load": [], "cache_write": [],
           "graphics": [], "compute": []}
    for line in text.splitlines():
        for kind, rx in GPU_PATTERNS:
            m = rx.search(line)
            if not m:
                continue
            if kind == "instance":
                out["instance_us"].append(int(m.group(1)))
            elif kind == "device":
                out["device"].append({"total_us": int(m.group(1)), "create_us": int(m.group(2)),
                                      "cache_us": int(m.group(3))})
            elif kind == "cache_load":
                out["cache_load"].append({"kb": int(m.group(1)), "us": int(m.group(2))})
            elif kind == "cache_write":
                out["cache_write"].append({"kb": int(m.group(1)), "us": int(m.group(2))})
            elif kind == "graphics":
                out["graphics"].append({"index": int(m.group(1)), "n": int(m.group(2)),
                                        "us": int(m.group(3)), "cache_kb": int(m.group(4))})
            elif kind == "compute":
                out["compute"].append({"index": int(m.group(1)), "n": int(m.group(2)),
                                       "us": int(m.group(3))})
            break
    gp = out["graphics"]
    cp = out["compute"]
    out["summary"] = {
        "instance_create_us": out["instance_us"][0] if out["instance_us"] else None,
        "device_create_us": out["device"][0]["total_us"] if out["device"] else None,
        "device_vkcreate_us": out["device"][0]["create_us"] if out["device"] else None,
        "device_cache_us": out["device"][0]["cache_us"] if out["device"] else None,
        "cache_load_kb": out["cache_load"][0]["kb"] if out["cache_load"] else 0,
        "cache_load_us": out["cache_load"][0]["us"] if out["cache_load"] else None,
        "cache_write_kb": out["cache_write"][-1]["kb"] if out["cache_write"] else 0,
        "cache_write_us": out["cache_write"][-1]["us"] if out["cache_write"] else None,
        "first_graphics_us": gp[0]["us"] if gp else None,
        "graphics_logged": len(gp),
        "graphics_total_us": sum(p["us"] for p in gp),
        "graphics_slow_count": sum(1 for p in gp if p["us"] >= 20000),
        "graphics_max_us": max((p["us"] for p in gp), default=None),
        "first_compute_us": cp[0]["us"] if cp else None,
        "compute_logged": len(cp),
        "compute_total_us": sum(p["us"] for p in cp),
    }
    return out


def compare_gpu(reports):
    """Compare parsed GPU timing summaries by label (e.g. cold and warm cache runs)."""
    labels = list(reports)
    fields = ["device_create_us", "device_vkcreate_us", "device_cache_us", "cache_load_kb",
              "cache_load_us", "first_graphics_us", "graphics_total_us", "graphics_logged",
              "graphics_slow_count", "graphics_max_us"]
    rows = []
    for f in fields:
        row = {"field": f}
        for label in labels:
            row[label] = reports[label].get("summary", {}).get(f)
        vals = [row[l] for l in labels if isinstance(row[l], (int, float))]
        if len(vals) == 2:
            row["delta"] = vals[1] - vals[0]
        rows.append(row)
    return {"labels": labels, "rows": rows}


# ---------------------------------------------------------------------------------------------------------
# 2. Steam and SteamVR disk I/O
# ---------------------------------------------------------------------------------------------------------

def parse_jsonl(text):
    out = []
    for i, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        try:
            out.append(json.loads(line))
        except json.JSONDecodeError as e:
            raise ValueError("line %d: %s" % (i, e))
    return out


def analyze_io(entries, until=None, top=10):
    """Per-process storage reads, major faults and blocked-on-storage time from boot-io.py JSONL."""
    start = next((e for e in entries if e.get("kind") == "start"), {})
    hz = _as_float(start.get("hz"), 100.0) or 100.0
    procs = {}
    disks = {}
    files = []
    samples = 0
    times = []
    for e in entries:
        kind = e.get("kind")
        t = _as_float(e.get("t"))
        if kind == "sample":
            if until is not None and t is not None and t > until:
                continue
            samples += 1
            if t is not None:
                times.append(t)
            for p in e.get("procs", []):
                comm = p.get("comm") or str(p.get("pid", "?"))
                st = procs.setdefault(comm, {
                    "comm": comm, "pids": set(), "rchar": 0, "read_bytes": 0, "write_bytes": 0,
                    "majflt": 0, "minflt": 0, "blkio_ticks": 0, "dstate_samples": 0,
                    "active_samples": 0, "first_t": None, "last_t": None,
                    "peak_interval_read": 0, "peak_interval_t": None,
                })
                if "pid" in p:
                    st["pids"].add(p["pid"])
                for k in ("rchar", "read_bytes", "write_bytes", "majflt", "minflt", "blkio_ticks"):
                    st[k] += int(p.get(k, 0) or 0)
                if p.get("dstate"):
                    st["dstate_samples"] += 1
                st["active_samples"] += 1
                if t is not None:
                    st["first_t"] = t if st["first_t"] is None else min(st["first_t"], t)
                    st["last_t"] = t if st["last_t"] is None else max(st["last_t"], t)
                    cur = int(p.get("read_bytes", 0) or 0) + int(p.get("rchar", 0) or 0)
                    if cur > st["peak_interval_read"]:
                        st["peak_interval_read"] = cur
                        st["peak_interval_t"] = t
            for dev, d in (e.get("disks") or {}).items():
                dst = disks.setdefault(dev, {"read_sectors": 0, "write_sectors": 0, "io_ms": 0})
                for k in ("read_sectors", "write_sectors", "io_ms"):
                    dst[k] += int(d.get(k, 0) or 0)
        elif kind == "files":
            if until is not None and t is not None and t > until:
                continue
            comm = e.get("comm") or str(e.get("pid", "?"))
            for how, key in (("map", "new_maps"), ("fd", "new_fds")):
                for path in e.get(key, []) or []:
                    files.append({"t_s": round(t, 6) if t is not None else None,
                                  "comm": comm, "how": how, "path": path})
    rows = []
    for st in procs.values():
        st["blkio_ms"] = round(st["blkio_ticks"] * 1000.0 / hz, 2)
        st["pids"] = sorted(st["pids"])
        rows.append(st)
    rows.sort(key=lambda r: (r["read_bytes"] + r["rchar"], r["majflt"], r["blkio_ticks"]), reverse=True)
    heavy = [r["comm"] for r in rows[:top]]
    files_by_comm = {}
    seen = set()
    for f in sorted(files, key=lambda x: (x["t_s"] is None, x["t_s"] or 0)):
        if f["comm"] not in heavy:
            continue
        key = (f["comm"], f["how"], f["path"])
        if key in seen:
            continue
        seen.add(key)
        files_by_comm.setdefault(f["comm"], []).append(f)
    for comm in files_by_comm:
        files_by_comm[comm] = files_by_comm[comm][:80]

    disk_rows = []
    for dev, d in sorted(disks.items()):
        disk_rows.append({
            "dev": dev,
            "read_bytes": d["read_sectors"] * 512,
            "write_bytes": d["write_sectors"] * 512,
            "io_ms": d["io_ms"],
        })
    return {
        "boot_id": start.get("boot_id"),
        "interval_s": start.get("interval"),
        "samples": samples,
        "window": {"start_s": round(min(times), 6), "end_s": round(max(times), 6)} if times else None,
        "until_s": until,
        "totals": {
            "rchar": sum(r["rchar"] for r in rows),
            "read_bytes": sum(r["read_bytes"] for r in rows),
            "write_bytes": sum(r["write_bytes"] for r in rows),
            "majflt": sum(r["majflt"] for r in rows),
            "blkio_ms": round(sum(r["blkio_ms"] for r in rows), 2),
        },
        "processes": rows,
        "disks": disk_rows,
        "heavy_processes": heavy,
        "files_by_heavy_process": files_by_comm,
        "files_seen": len(files),
    }


# ---------------------------------------------------------------------------------------------------------
# 5. Memory pressure and swap
# ---------------------------------------------------------------------------------------------------------

def analyze_memory(entries, low_mb=250, services=None):
    """Available memory, major faults, direct reclaim, zram and swap from boot-mem.py JSONL.

    If a services capture is given (boot-capture.py services.json), unit start timestamps are matched to
    the sample windows where reclaim stalls, swap I/O or major faults occur, to show whether overlapping
    service launches line up with extra reclaim stalls.
    """
    start = next((e for e in entries if e.get("kind") == "start"), {})
    samples = sorted([e for e in entries if e.get("kind") == "sample"], key=lambda e: e.get("t", 0))
    totals = {"pgmajfault": 0, "pswpin": 0, "pswpout": 0, "allocstall": 0, "compact_stall": 0,
              "pgscan_direct": 0, "pgsteal_direct": 0, "pgscan_kswapd": 0, "pgsteal_kswapd": 0}
    peak = {"pgmajfault": {"value": 0, "t_s": None}, "allocstall": {"value": 0, "t_s": None}}
    min_avail = {"kb": None, "t_s": None}
    max_swap = {"kb": 0, "t_s": None}
    low_intervals = []
    cur_low = None
    pressure_events = []
    disk_totals = {}
    zram_first = zram_last = None
    zram_peak_mem = 0
    first_avail = last_avail = None
    prev_t = None
    unit_starts = []
    if services:
        try:
            from .analysis import analyze_services as _as  # noqa: F401 (same module; keeps callers simple)
        except Exception:
            pass
        raw = services if isinstance(services, dict) else json.loads(services)
        raw_units = raw.get("units", [])
        if isinstance(raw_units, list):
            ub = {u.get("Id") or u.get("Unit") or u.get("name"): u for u in raw_units if isinstance(u, dict)}
        else:
            ub = raw_units
        for name, u in ub.items():
            if not name or not isinstance(u, dict) or not unit_started(u):
                continue
            t = _unit_time(u)
            if t is not None:
                unit_starts.append({"t_s": t, "unit": name})
        unit_starts.sort(key=lambda x: x["t_s"])
    total_samples = 0
    for e in samples:
        t = _as_float(e.get("t"), 0.0)
        total_samples += 1
        mi = e.get("meminfo") or {}
        avail = mi.get("MemAvailable")
        if avail is None:
            avail = mi.get("MemFree")
        if avail is not None:
            avail = int(avail)
            if first_avail is None:
                first_avail = avail
            last_avail = avail
            if min_avail["kb"] is None or avail < min_avail["kb"]:
                min_avail = {"kb": avail, "t_s": round(t, 6)}
            if avail < int(low_mb) * 1024:
                if cur_low is None:
                    cur_low = {"start_s": round(t, 6), "end_s": round(t, 6), "min_kb": avail,
                               "min_t_s": round(t, 6)}
                cur_low["end_s"] = round(t, 6)
                if avail < cur_low["min_kb"]:
                    cur_low["min_kb"] = avail
                    cur_low["min_t_s"] = round(t, 6)
            elif cur_low is not None:
                low_intervals.append(cur_low)
                cur_low = None
        swap_used = None
        st = mi.get("SwapTotal")
        sf = mi.get("SwapFree")
        if st is not None and sf is not None:
            swap_used = int(st) - int(sf)
            if swap_used > max_swap["kb"]:
                max_swap = {"kb": swap_used, "t_s": round(t, 6)}
        vm = e.get("vmstat") or {}
        deltas = {k: int(vm.get(k, 0) or 0) for k in totals}
        for k, v in deltas.items():
            totals[k] += v
        if deltas["pgmajfault"] > peak["pgmajfault"]["value"]:
            peak["pgmajfault"] = {"value": deltas["pgmajfault"], "t_s": round(t, 6)}
        if deltas["allocstall"] > peak["allocstall"]["value"]:
            peak["allocstall"] = {"value": deltas["allocstall"], "t_s": round(t, 6)}
        if deltas["allocstall"] or deltas["pswpin"] or deltas["pswpout"]:
            pressure_events.append({
                "t_s": round(t, 6), "window_s": round(t - prev_t, 6) if prev_t is not None else None,
                "mem_available_kb": avail, "allocstall": deltas["allocstall"],
                "pswpin": deltas["pswpin"], "pswpout": deltas["pswpout"],
                "pgmajfault": deltas["pgmajfault"], "swap_used_kb": swap_used,
                "units": [u["unit"] for u in unit_starts
                          if prev_t is not None and prev_t <= u["t_s"] <= t + 0.001],
            })
        for dev, d in (e.get("disks") or {}).items():
            dst = disk_totals.setdefault(dev, {"read_sectors": 0, "write_sectors": 0, "io_ms": 0})
            for k in ("read_sectors", "write_sectors", "io_ms"):
                dst[k] += int(d.get(k, 0) or 0)
        z = e.get("zram") or {}
        if z:
            if zram_first is None:
                zram_first = z
            zram_last = z
            mu = int(z.get("mem_used_total", 0) or 0)
            if mu > zram_peak_mem:
                zram_peak_mem = mu
        prev_t = t
    if cur_low is not None:
        low_intervals.append(cur_low)
    # unit launch overlap bins: every sample window with a unit start or pressure signal
    overlaps = []
    if unit_starts and samples:
        for i, e in enumerate(samples):
            t = _as_float(e.get("t"), 0.0)
            lo = _as_float(samples[i - 1].get("t"), 0.0) if i > 0 else t - (_as_float(start.get("interval"), 0.25) or 0.25)
            started = [u["unit"] for u in unit_starts if lo < u["t_s"] <= t + 0.001]
            if not started:
                continue
            vm = e.get("vmstat") or {}
            mi = e.get("meminfo") or {}
            overlaps.append({
                "t_s": round(t, 6), "units": started, "unit_count": len(started),
                "allocstall": int(vm.get("allocstall", 0) or 0),
                "pswpin": int(vm.get("pswpin", 0) or 0),
                "pswpout": int(vm.get("pswpout", 0) or 0),
                "pgmajfault": int(vm.get("pgmajfault", 0) or 0),
                "mem_available_kb": mi.get("MemAvailable"),
            })
    zram_out = None
    if zram_last is not None:
        z0 = zram_first or {}
        z1 = zram_last
        orig = int(z1.get("orig_data_size", 0) or 0)
        compr = int(z1.get("compr_data_size", 0) or 0)
        zram_out = {
            "orig_start_kb": round(int(z0.get("orig_data_size", 0) or 0) / 1024.0, 1),
            "orig_end_kb": round(orig / 1024.0, 1),
            "compr_start_kb": round(int(z0.get("compr_data_size", 0) or 0) / 1024.0, 1),
            "compr_end_kb": round(compr / 1024.0, 1),
            "mem_used_end_kb": round(int(z1.get("mem_used_total", 0) or 0) / 1024.0, 1),
            "peak_mem_used_kb": round(zram_peak_mem / 1024.0, 1),
            "compression_ratio": round(orig / compr, 2) if compr else None,
            "zero_pages": z1.get("zero_pages"),
            "pages_compacted": z1.get("pages_compacted"),
        }
    disk_rows = [{"dev": dev, "read_bytes": d["read_sectors"] * 512,
                  "write_bytes": d["write_sectors"] * 512, "io_ms": d["io_ms"]}
                 for dev, d in sorted(disk_totals.items())]
    return {
        "boot_id": start.get("boot_id"),
        "interval_s": start.get("interval"),
        "samples": total_samples,
        "window": {"start_s": round(samples[0]["t"], 6), "end_s": round(samples[-1]["t"], 6)} if samples else None,
        "mem_available_kb": {"start": first_avail, "end": last_avail, "min": min_avail["kb"],
                             "min_t_s": min_avail["t_s"]},
        "low_threshold_kb": int(low_mb) * 1024,
        "low_intervals": low_intervals,
        "vmstat_totals": totals,
        "peak_interval": peak,
        "pressure_events": pressure_events,
        "swap_used_kb": {"start": (samples[0].get("meminfo", {}).get("SwapTotal", 0) -
                                   samples[0].get("meminfo", {}).get("SwapFree", 0)) if samples else None,
                         "max": max_swap["kb"], "max_t_s": max_swap["t_s"]},
        "swap_io_pages": totals["pswpin"] + totals["pswpout"],
        "swap_io_kb": (totals["pswpin"] + totals["pswpout"]) * 4,
        "zram": zram_out,
        "disks": disk_rows,
        "unit_overlaps": overlaps,
    }
