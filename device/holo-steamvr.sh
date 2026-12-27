#!/bin/sh
# The Quest 1 edits to SteamVR (the Steam Frame's arm64 SteamVR, copied by the user to /opt/steamvr: nothing
# of Valve's is shipped here). Each edit is anchored on a line of Valve's file and applied once, so this can
# run again after a SteamVR update replaces the files.
#  - bin/linuxarm64/vrcompositor-launcher.sh: vrcompositor alone gets the Vulkan shim and the SteamVR compat
#    layer (src/vklayer-steamvr): simulated display, timeline semaphores...
#  - bin/vrwebhelper/linuxarm64/vrwebhelper.sh: X display :1 (Xvfb, Steam's), vrclient on the Adreno like
#    vrcompositor (it shares the overlay textures with it), CEF remote debugging when /tmp/q1-webdebug exists,
#    and the dashboard's CEF processes at nice 10 so they yield to vrcompositor, Monado and sshd
#  - resources/safe_mode_driver_whitelist.json: "quest1", so safe mode after a crash keeps our driver
#  - /usr/local/bin/steamvr-q1 (the environment every SteamVR program runs with) and the /etc/quest1-direct-*
#    and /etc/quest1-warp-lens defaults
#  - the right controller's render model with the Oculus logo on its Oculus button (src/steamvr-quest1/mkrendermodel.py,
#    into driver_quest1's resources)
#  - the dashboard's settings renderer: a button, headings and the Touch controllers' list, for our "Oculus Quest"
#    page (src/steamvr-quest1/touch_controllers.js)
#  - the dashboard's Video page: a text under the refresh rates that are experimental, and a rate given by its name (90, as
#    Steam's quick menu does) taken for the panels' own (89.77); the text is a string of SteamVR's own language files
#  - /usr/local/lib/q1lang: our words in every language (src/q1lang); steamvr-q1 writes that page in the headset's
#  - drivers/oculus/resources/icons/oculus_touch_{left,right}.svg, missing from the Frame's SteamVR: the pictures of
#    the binding and Test Controller pages (the one exception to "nothing of Valve's", AGENTS.md section 3)
# Usage (root): holo-steamvr.sh install [steamvr dir, default $ROOT/opt/steamvr]
# ROOT=<dir> works on a system image from outside (the installer's build): only python3 is needed on the host.
set -e
[ "$1" = install ] || { echo "usage: $0 install [steamvr dir]" >&2; exit 1; }
R=${2:-$ROOT/opt/steamvr}
[ -x "$R/bin/linuxarm64/vrserver" ] || { echo "no SteamVR in $R" >&2; exit 1; }
T=$(dirname "$0")/../src/steamvr-quest1/touch_controllers.js
[ -f "$T" ] || { echo "no $T" >&2; exit 1; }
python3 - "$R" "$T" <<'PY'
import json, os, sys
R = sys.argv[1]

# The Frame's own HMD driver (drivers/cv: driver_cv, XRService, libArcturusPerception, DSP firmware, ~150 MB) is
# useless here (our driver_quest1 is the HMD) and fatal from SteamVR 2.19 on: vrcompositor dlopens
# libArcturusPerception.so from it for its motion estimator, whose platform check aborts off the Frame's SoCs
# ("Expecting only to run on either SM8650 or SM8250"). Without the directory the load just fails, as in 2.17.
if os.path.isdir(os.path.join(R, "drivers", "cv")):
    import shutil
    shutil.rmtree(os.path.join(R, "drivers", "cv"))
    print("removed: drivers/cv (the Frame's HMD driver)")

def edit(rel, marker, steps):
    """steps: (anchor line, 'before'|'after'|'replace', text). Skipped when marker is already in the file."""
    p = os.path.join(R, rel)
    s = open(p, newline="").read()
    if marker in s:
        print("already done:", rel); return
    if not os.path.exists(p + ".orig"):
        open(p + ".orig", "w", newline="").write(s)
    lines = s.split("\n")
    for anchor, how, text in steps:
        i = next((i for i, l in enumerate(lines) if l.strip() == anchor), None)
        if i is None:
            sys.exit("%s: line %r not found (SteamVR changed?), nothing written" % (rel, anchor))
        new = text.split("\n")
        if how == "before": lines[i:i] = new
        elif how == "after": lines[i + 1:i + 1] = new
        else: lines[i:i + 1] = new
    st = os.stat(p)
    open(p, "w", newline="").write("\n".join(lines))
    os.chmod(p, st.st_mode)
    print("edited:", rel)

edit("bin/linuxarm64/vrcompositor-launcher.sh", "QUEST1_STEAMVR_COMPAT", [
    ('exec "$ROOT/vrcompositor-launcher" "$@"', "before",
     "# Quest 1: only vrcompositor needs the compat layer (simulated display, timeline semaphores...)\n"
     "export QUEST1_STEAMVR_COMPAT=1\n"
     "export LD_LIBRARY_PATH=/usr/local/lib/quest1-vk${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"),
])
edit("bin/linuxarm64/vrcompositor-launcher.sh", "libquest1_texhold", [
    ("export QUEST1_STEAMVR_COMPAT=1", "after",
     "# Quest 1: what vrcompositor deletes too early no longer crashes it (src/texhold)\n"
     "if [ -e /usr/local/lib/libquest1_texhold.so ]; then\n"
     "\texport LD_PRELOAD=${LD_PRELOAD:+$LD_PRELOAD:}/usr/local/lib/libquest1_texhold.so\n"
     "fi"),
])

edit("bin/vrwebhelper/linuxarm64/vrwebhelper.sh", "QUEST1_STEAMVR_COMPAT", [
    ('cd "${SCRIPT_DIR}"', "after",
     "\n# Quest 1: Steam and its X server (Xvfb) are on :1\n"
     "export DISPLAY=${DISPLAY:-:1}\n"
     "# Quest 1: vrclient in here shares the overlay textures with vrcompositor (OPAQUE_FD memory and\n"
     "# timeline semaphores), so it must run on the Adreno like vrcompositor: libhybris (inherited from\n"
     "# vrserver), the Vulkan shim with the SteamVR compat layer, and X11 surfaces from the shim for ANGLE.\n"
     "export LD_PRELOAD=/opt/hybris/lib/libbionictls.so\n"
     "export LD_LIBRARY_PATH=/usr/local/lib/quest1-vk-steam:/opt/hybris/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}\n"
     "export QUEST1_STEAMVR_COMPAT=1 QUEST1_VKSHIM_WSI=1"),
    ('if ! timeout 1s xset q &>/dev/null; then', "before",
     "# Quest 1: debug hook, /tmp/q1-webdebug enables CEF remote debugging (127.0.0.1:9333)\n"
     "[ -e /tmp/q1-webdebug ] && set -- \"$@\" --remote-debugging-port=9333 --remote-allow-origins=*\n"),
    ('exec ./vrwebhelper "$@"', "replace",
     "\t# Quest 1: the dashboard CEF processes yield to vrcompositor, Monado and sshd\n"
     "\texec nice -n 10 ./vrwebhelper \"$@\""),
])

# Dashboard camera test (src/camtap/q1_trackedcam_shim.cpp, docs/passthrough.md "The camera test"): the four cameras
# from the camera ring, when /usr/local/lib/libq1trackedcam.so is installed (tools/build-native.sh)
edit("bin/vrwebhelper/linuxarm64/vrwebhelper.sh", "QUEST1_TRACKEDCAM_SHIM", [
    ('export QUEST1_STEAMVR_COMPAT=1 QUEST1_VKSHIM_WSI=1', "after",
     "# Quest 1: the dashboard's camera test from the camera ring\n"
     "if [ -e /usr/local/lib/libq1trackedcam.so ]; then\n"
     "\texport LD_PRELOAD=$LD_PRELOAD:/usr/local/lib/libq1trackedcam.so QUEST1_TRACKEDCAM_SHIM=1\n"
     "fi"),
])

# q1-memguard ended the web UIs to make room for a game: vrserver starts this one again at once (WEBAWAY_FILE, src/memguard/q1_webtrim.h)
edit("bin/vrwebhelper/linuxarm64/vrwebhelper.sh", "quest1-web-away", [
    ('cd "${SCRIPT_DIR}"', "after",
     "# Quest 1: a game needs the memory (q1-memguard)\n"
     "while [ -e /run/quest1-web-away ]; do sleep 0.3; done\n"
     "# ... and the menu's button was pressed (src/steamvr-quest1/web_away.h)\n"
     "if rm /run/user/1000/quest1-dashboard-asked 2>/dev/null; then\n"
     "\tLD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64 timeout 50 /usr/local/bin/vrdash show --wait 45 &\n"
     "fi"),
])

p = os.path.join(R, "resources/safe_mode_driver_whitelist.json")
s = open(p, newline="").read()
if "quest1" not in json.loads(s)["drivers"]:
    i = s.index("[", s.index('"drivers"')) + 1
    s = s[:i] + (' "quest1",' if s[i] == " " else '"quest1", ') + s[i:]
    json.loads(s)
    open(p, "w", newline="").write(s)
    print("edited: resources/safe_mode_driver_whitelist.json")

# The settings schema's controls (toggle, select, segment, slider...) have no button: SteamVR's own buttons are written
# into its pages (developer settings: div.SettingsItem > div.Label + div.SubsectionStem > div.ButtonControl). The
# dashboard's schema renderer gets a "button" control drawn the same way, for driver_quest1's page: a click sets the
# setting to "value" (default true), after a second click when "confirm_label" is given; "text" goes below in italics.
# The renderer is minified: its local names are read from its "label" case, so a SteamVR update with the same code
# keeps working, and one without it stops this script before anything is written.
import glob, re
D = os.path.join(R, "resources/webinterface/dashboard")
pat = re.compile(r'case"label":(\w+)=(\w+)\.createElement\((\w+),Object\.assign\(\{key:(\w+)\.name\},\4\)\)')
hits = [p for p in glob.glob(os.path.join(D, "*.js")) if 'case"segment":' in open(p, encoding="utf-8").read()
        and pat.search(open(p, encoding="utf-8").read())]
if len(hits) != 1:
    sys.exit("dashboard settings renderer: %d candidates (SteamVR changed?), nothing written" % len(hits))
p = hits[0]
s = open(p, encoding="utf-8", newline="").read()
if "/*quest1 button*/" in s:
    print("already done:", os.path.relpath(p, R))
else:
    m = pat.search(s)
    c, e, r = m.group(1), m.group(2), m.group(4)
    js = ('/*quest1 button*/case"button":{c}={e}.createElement("div",{{key:{r}.name,className:"SettingsItem"}},'
          '{e}.createElement("div",{{className:"Label"}},{r}.label||""),'
          '{e}.createElement("div",{{className:"SubsectionStem"}},{e}.createElement("div",{{className:"ButtonControl",'
          'onClick:q=>{{const t=q.currentTarget,b={r}.button_label||"OK",z=(x,ms)=>{{clearTimeout(t.q1timer);'
          't.textContent=x;t.q1timer=setTimeout(()=>{{delete t.dataset.q1armed;t.textContent=b}},ms)}};'
          'if({r}.confirm_label&&!t.dataset.q1armed){{t.dataset.q1armed="1";z({r}.confirm_label,4e3);return}}'
          'delete t.dataset.q1armed;const n={r}.name.split("/");'
          'VRHTML.VRSettings.Set(n[2],n[3],void 0==={r}.value?!0:{r}.value);z({r}.done_label||b,3e3)}}}},'
          '{r}.button_label||"OK")));'
          'if({r}.text){c}={e}.createElement({e}.Fragment,{{key:{r}.name}},{c},{e}.createElement("div",'
          '{{className:"SettingsItem"}},{e}.createElement("div",{{className:"SettingsItemValueInfo Left"}},{r}.text)));'
          'break;').format(c=c, e=e, r=r)
    if not os.path.exists(p + ".orig"):
        open(p + ".orig", "w", encoding="utf-8", newline="").write(s)
    s = s[:m.start()] + js + s[m.start():]
    open(p, "w", encoding="utf-8", newline="").write(s)
    print("edited:", os.path.relpath(p, R))

# Two more controls for that page (issue #167). "heading": a line, except above the first one ("first"), and a title, as
# SteamVR's own pages have them (hr, then div.SettingsItem > div.Label.Title); its schema has no control for it, and a
# setting's "group" only filters the camera page. "touch_controllers": touch_controllers.js, a function of the page's
# React. Both stand between two marks, so that running this again puts the present ones in the place of older ones. A
# renderer without our cases (this edit not made, or SteamVR's files replaced) draws an unknown control as an empty div:
# the page only lacks the titles and the rows.
BEGIN, END = "/*quest1 page*/", "/*quest1 page end*/"
component = open(sys.argv[2], encoding="utf-8").read().strip()
new = re.sub(re.escape(BEGIN) + ".*?" + re.escape(END), "", s, flags=re.S)
m = pat.search(new)
c, e, r = m.group(1), m.group(2), m.group(4)
js = (BEGIN + 'case"heading":%s=%s.createElement(%s.Fragment,{key:%s.name},%s.first?null:%s.createElement("hr",null),'
      '%s.createElement("div",{className:"SettingsItem"},%s.createElement("div",{className:"Label Title"},%s.label)));break;'
      % (c, e, e, r, r, e, e, e, r) +
      'case"touch_controllers":%s=%s.createElement(window.q1touch||(window.q1touch=(%s)(%s)),{key:%s.name,words:%s.words});break;'
      % (c, e, component, e, r, r) + END)
new = new[:m.start()] + js + new[m.start():]
if new == s:
    print("already done: the headings and the Touch controllers' list")
else:
    st = os.stat(p)
    open(p + ".new", "w", encoding="utf-8", newline="").write(new)
    os.chmod(p + ".new", st.st_mode)
    os.replace(p + ".new", p)
    print("edited:", os.path.relpath(p, R), "(the headings and the Touch controllers' list)")
PY

# The refresh rate on SteamVR's Video page (docs/direct-scanout.md, "104 Hz"). With several rates in the driver's list the page
# shows a button for each (with one rate it shows none and neither text nor list). Two edits, each in
# its place once, and made anew when this runs again:
#  - under the buttons, for those over 72 Hz, a text of ours: a string of SteamVR's language files, so that it is in the
#    language SteamVR shows, one up to 90 Hz and one for what is over it. 60 Hz has it where it is the only other rate, on AUO's
#    panels: on Samsung's it is Meta's own (docs/direct-scanout.md, "60 Hz"). Their words are "video.refreshRateExperimental" and
#    "...VeryExperimental" of src/q1lang/lang (docs/headset-languages.md), or these, in English, where those are not there;
#  - Steam's quick menu writes the rate it shows, rounded (90): vrcompositor takes one within 0.1 Hz of the list only (89.77), and
#    did nothing. The page, through which it goes, takes the one of the list that rounds to it.
# A SteamVR with other code keeps its page as it is: said, and no reason to stop.
python3 - "$R" "$(dirname "$0")/../src/q1lang" <<'PY'
import glob, json, os, re, sys
D = os.path.join(sys.argv[1], "resources/webinterface/dashboard")
TEXTS = {  # SteamVR's string: (ours, English)
    "Settings_Video_RefreshRate_Quest1Experimental": ("video.refreshRateExperimental", "{0} is experimental."),
    "Settings_Video_RefreshRate_Quest1VeryExperimental": ("video.refreshRateVeryExperimental",
                                                          "{0} is very experimental: display problems may occur."),
}
TOKEN, VERY = TEXTS
MARK = "/*quest1 rates*/"
TRY = ".filter((q,k,a)=>q>72||q<72&&Math.max(...a)<=72)"  # the experimental ones
TRY_WAS = ".filter(q=>q>72)"  # until 2026-12-24: a page edited then is brought up to date
I = r"[\w$]+"
page = re.compile(r"(" + I + r")\|\|((" + I + r")\.createElement\(" + I + r"\." + I + r",\{name:[^{}]{1,40},onChange:(\w+)=>(" + I + r")\.p\.setRefreshRateValue\(\4\),"
                  r"comparator:[^{}]{1,80},label:(\(0," + I + r"\." + I + r"\))\(\"#Settings_Video_RefreshRate_Label_Hz\"\),"
                  r"items:\5\.p\.refreshRatesAvailable\.map\(.{1,80}?\)\}\))\}")
setter = re.compile(r"setRefreshRateValue\((\w+)\)\{(?!/\*)")


def write(path, text):
    st = os.stat(path)
    with open(path + ".new", "w", encoding="utf-8", newline="") as f:
        f.write(text)
    os.chmod(path + ".new", st.st_mode)
    os.replace(path + ".new", path)


def words():
    """SteamVR's name of each language -> our words in it."""
    try:
        sys.path.insert(0, sys.argv[2])
        sys.dont_write_bytecode = True
        import q1lang
        names = dict(q1lang.STEAM, korean="ko")
    except Exception:
        return {}
    out = {}
    for steam, code in names.items():
        try:
            with open(os.path.join(sys.argv[2], "lang", code + ".json"), encoding="utf-8") as f:
                out[steam] = json.load(f)
        except (OSError, ValueError):
            pass
    return out


hits = [p for p in glob.glob(os.path.join(D, "*.js")) if "setRefreshRateValue(" in open(p, encoding="utf-8").read()]
done = [p for p in hits if MARK in open(p, encoding="utf-8").read()]
if done:
    for p in done:
        s = open(p, encoding="utf-8", newline="").read()
        if "refreshRatesAvailable.map(Math.round)" + TRY_WAS in s:
            write(p, s.replace("refreshRatesAvailable.map(Math.round)" + TRY_WAS, "refreshRatesAvailable.map(Math.round)" + TRY))
            print("edited again:", os.path.basename(p), "(the refresh rates' text)")
    print("already done: the refresh rates' text")
else:
    for p in hits:
        s = open(p, encoding="utf-8", newline="").read()
        m, n = page.search(s), setter.search(s)
        if not m or not n:
            continue
        e, react, store, text = m.group(1), m.group(3), m.group(5), m.group(6)
        rates = "%s.p.refreshRatesAvailable.map(Math.round)%s" % (store, TRY)
        new = ('%s||%s%s.createElement(%s.Fragment,null,%s,%s.length>0&&%s.createElement("div",{className:"SettingsItem"},'
               '%s.createElement("div",{className:"SettingsItemValueInfo Left"},%s.map(q=>%s(q>90?"#%s":"#%s",q+" Hz")).join(" "))))}'
               % (e, MARK, react, react, m.group(2), rates, react, react, rates, text, VERY, TOKEN))
        s = s[:m.start()] + new + s[m.end():]
        v = n.group(1)
        s = setter.sub(lambda k: k.group(0) + "/*quest1*/%s=(this.refreshRatesAvailable||[]).find(q=>Math.round(q)==Math.round(%s))||%s;"
                       % (v, v, v), s, count=1)
        if not os.path.exists(p + ".orig"):
            with open(p, "rb") as a, open(p + ".orig", "wb") as b:
                b.write(a.read())
        write(p, s)
        print("edited:", os.path.basename(p), "(the refresh rates' text)")
        done = [p]
        break
if not done:
    print("the refresh rates' text: not this SteamVR's code, its page left as it is", file=sys.stderr)
else:
    ours, count = words(), 0
    for p in sorted(glob.glob(os.path.join(D, "localization/vrmonitor_*.json"))):
        s = open(p, encoding="utf-8", newline="").read()
        name = os.path.basename(p)[len("vrmonitor_"):-len(".json")]
        # SteamVR's strings number their arguments: %1$s
        line = ",\n\t".join("%s: %s" % (json.dumps(token), json.dumps(ours.get(name, {}).get(key, english).replace("{0}", "%1$s"),
                                                                     ensure_ascii=False)) for token, (key, english) in TEXTS.items())
        new = re.sub(r',\s*"(?:%s)": "(?:[^"\\]|\\.)*"' % "|".join(TEXTS), "", s)
        end = new.rstrip().rfind("}")
        body = new[:end].rstrip()
        new = body + ("" if body.endswith("{") else ",") + "\n\t" + line + "\n" + new[end:]
        try:
            assert all(json.loads(new)[token] for token in TEXTS)
        except (ValueError, AssertionError, KeyError):
            print("the refresh rates' text: %s left as it is" % os.path.basename(p), file=sys.stderr)
            continue
        if new != s:
            write(p, new)
            count += 1
    print("the refresh rates' text: %d of SteamVR's language files written" % count)
PY

# Steam's windows at a scale of 1 (docs/performance.md, 2026-12-26). SteamVR makes the bar, the menus and the keyboard of Steam as large as they
# have pixels, by one number: 0.167 m for the bar's 120 rows, which are 80 at Steam's own scale of 1.5. steam-q1 starts Steam with
# -disablehighdpi when it finds the mark this leaves: 80 rows. A SteamVR with other code stays as it is, and Steam with it.
python3 - "$R" <<'PY'
import glob, os, re, sys
MARK = "/*quest1 scale 1*/"
size = re.compile(r"(MetersPerPixel\)&&void 0!==[\w$]+\?[\w$]+:)\.167/120(?=\*)")
found = 0
for p in sorted(glob.glob(os.path.join(sys.argv[1], "resources/webinterface/dashboard/*.js"))):
    s = open(p, encoding="utf-8", newline="").read()
    if MARK in s:
        found += 1
        continue
    new = size.sub(lambda m: m.group(1) + MARK + ".167/80", s)
    if new == s:
        continue
    found += 1
    st = os.stat(p)
    with open(p + ".new", "w", encoding="utf-8", newline="") as f:
        f.write(new)
    os.chmod(p + ".new", st.st_mode)
    os.replace(p + ".new", p)
    print("edited:", os.path.basename(p), "(the size of Steam's windows)")
if not found:
    print("the size of Steam's windows: not this SteamVR's code, Steam keeps its scale of 1.5", file=sys.stderr)
PY
# our words in the headset's language (src/q1lang, docs/headset-languages.md): the settings page, the desktop's name
L=$(dirname "$0")/../src/q1lang
install -d -m 755 "$ROOT/usr/local/lib/q1lang/lang"
install -m 644 "$L/q1lang.py" "$ROOT/usr/local/lib/q1lang/q1lang.py"
install -m 644 "$L"/lang/*.json "$ROOT/usr/local/lib/q1lang/lang/"

# steamvr-q1: how every SteamVR program is started here (quest1-steamvr, -vrsession and -frame-dashboard units)
mkdir -p "$ROOT/usr/local/bin"
cat > "$ROOT/usr/local/bin/steamvr-q1" <<'Q1EOF'
#!/bin/sh
# steamvr-q1 [program args]: run a SteamVR program (default vrserver) on the Quest 1:
# hybris GPU env, Monado as the OpenXR runtime for driver_quest1, Vulkan through quest1_vkshim
# + the compat layer (timeline semaphores etc.)
# The time zone by its name, for SteamVR's web pages too: why is in steam-q1 (holo-steam-session.sh, 2026-12-26)
z=$(readlink /etc/localtime)
case "$z" in */zoneinfo/?*) export TZ=":${z#*/zoneinfo/}" ;; esac
S=/opt/steamvr/bin/linuxarm64
export QUEST1_STEAMVR_COMPAT=1
export QUEST1_COMPAT_SPIRV=${QUEST1_COMPAT_SPIRV:-}
# vrcompositor-launcher.sh puts quest1-vk (shim + compat layer) first for vrcompositor only
case "${1:-vrserver}" in
vrcompositor*) VK=/usr/local/lib/quest1-vk: ;;
*) VK= ;;
esac
export LD_LIBRARY_PATH=$VK$S:/opt/hybris/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export LD_PRELOAD=/opt/hybris/lib/libbionictls.so${LD_PRELOAD:+:$LD_PRELOAD}
export XR_RUNTIME_JSON=${XR_RUNTIME_JSON:-/opt/monado/share/openxr/1/openxr_monado.json}
# the Monado client looks for $XDG_RUNTIME_DIR/monado_comp_ipc
if [ "$(id -u)" = 0 ]; then
	export XDG_RUNTIME_DIR=/run/monado
else
	export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
	ln -sf /run/monado/monado_comp_ipc "$XDG_RUNTIME_DIR/monado_comp_ipc"
fi
export DISPLAY=${DISPLAY:-:1}
# direct scanout (quest1_scanout.c): vrcompositor distorts for the lenses and its 2880x1600 output goes
# straight to the panels; Monado only tracks. /etc/quest1-direct-scanout holds the default (0/1).
export QUEST1_DIRECT_SCANOUT=${QUEST1_DIRECT_SCANOUT:-$(cat /etc/quest1-direct-scanout 2>/dev/null || echo 0)}
# orientation knobs of the direct distortion (driver_quest1 DirectFlip), /etc/quest1-direct-flip
export QUEST1_DIRECT_FLIP=${QUEST1_DIRECT_FLIP:-$(cat /etc/quest1-direct-flip 2>/dev/null || echo 0)}
[ "$QUEST1_DIRECT_SCANOUT" = 1 ] && export QUEST1_DISPLAY_SIZE=${QUEST1_DISPLAY_SIZE:-2880x1600}
# vrcompositor output size, read by driver_quest1 and the simulated display (must agree)
export QUEST1_DISPLAY_SIZE=${QUEST1_DISPLAY_SIZE:-1836x1020}
[ -f /etc/quest1-direct-nofull ] && export QUEST1_DIRECT_NO_FULL_PASS=1 # debug
[ -f /etc/quest1-spirv-dump ] && export QUEST1_COMPAT_SPIRV=2 # debug
prog=${1:-vrserver}; [ $# -gt 0 ] && shift
# Steam ending no longer takes vrserver down with it (src/steamhold)
[ "$prog" = vrserver ] && [ -e /usr/local/lib/libquest1_steamhold.so ] &&
	export LD_PRELOAD=$LD_PRELOAD:/usr/local/lib/libquest1_steamhold.so
# the "Oculus Quest" page of SteamVR's settings: vrserver reads its settings schema from VR_SETTINGSSCHEMA_FILE when
# set (a path relative to its resources directory); this SteamVR's own schema with driver_quest1's section added, made
# again at each start (SteamVR updates)
if [ "$prog" = vrserver ]; then
	Q=/opt/quest1-steamvr/quest1/resources/settings/quest1_settingsschema.json
	rel=$(python3 - "$S/../../resources" "$Q" "$XDG_RUNTIME_DIR/quest1-settingsschema.vrsettings" <<'PY'
import json, os, sys
res = os.path.realpath(sys.argv[1])
schema = json.load(open(os.path.join(res, "settingsschema.vrsettings")))
ours = json.load(open(sys.argv[2], encoding="utf-8"))
try:  # in the headset's language (src/q1lang); English, as the file is written, when that is not there
    sys.path.insert(0, "/usr/local/lib/q1lang")
    import q1lang
    ours = q1lang.translate_settings(ours)
except Exception as e:
    print("steamvr-q1: settings page in English: %s" % e, file=sys.stderr)
schema = [s for s in schema if s.get("controller") != ours["controller"]]
at = next((i for i, s in enumerate(schema) if s.get("controller") == "startupshutdown_settings"), len(schema))
schema.insert(at, ours)
tmp = sys.argv[3] + ".tmp"
json.dump(schema, open(tmp, "w"), indent=1)
os.replace(tmp, sys.argv[3])
print(os.path.relpath(os.path.realpath(sys.argv[3]), res))
PY
) && export VR_SETTINGSSCHEMA_FILE=$rel
	# the playspace: vrserver needs a universe (universe 2, driver_quest1's Prop_CurrentUniverseId) with a standing
	# pose, or the room setup draws no floor and no brush and Accept commits nothing. With none saved yet (first
	# start) a default one goes in the chaperone file: standing = raw (driver_quest1's raw
	# space is floor-anchored), no bounds. Not through the driver's Prop_DriverProvidedChaperoneJson: with it,
	# vrserver never saves the user's playspace (docs/boundary.md).
	/usr/local/bin/quest1-chaperone-default || true
fi
exec $S/$prog "$@"
Q1EOF
chmod 755 "$ROOT/usr/local/bin/steamvr-q1"
# quest1-chaperone-default: puts the default universe 2 (standing = raw, no bounds) in the user's chaperone file when
# it has none (run by steamvr-q1 before vrserver; "Clear playspace" keeps the universe, with a default 1x1 m boundary)
cat > "$ROOT/usr/local/bin/quest1-chaperone-default" <<'Q1EOF'
#!/usr/bin/python3
import json, os, sys
p = os.path.expanduser('~/.local/share/Steam/config/chaperone_info.vrchap')
try:
    d = json.load(open(p))
    if not isinstance(d.get('universes'), list):
        raise ValueError
except (OSError, ValueError):
    d = {'jsonid': 'chaperone_info', 'version': 5, 'universes': []}
if any(str(u.get('universeID')) == '2' and 'standing' in u for u in d['universes']):
    sys.exit(0)
d['universes'] = [u for u in d['universes'] if str(u.get('universeID')) != '2']
d['universes'].append({'universeID': '2', 'collision_bounds': [], 'play_area': [0, 0],
                       'seated': {'translation': [0, 0, 0], 'yaw': 0},
                       'standing': {'translation': [0, 0, 0], 'yaw': 0}})
os.makedirs(os.path.dirname(p), exist_ok=True)
with open(p + '.tmp', 'w') as f:
    json.dump(d, f, indent=3)
os.replace(p + '.tmp', p)
print('quest1-chaperone-default: default universe 2 written to', p)
Q1EOF
chmod 755 "$ROOT/usr/local/bin/quest1-chaperone-default"
# display defaults read by steamvr-q1 and quest1-frame-settings, kept if already set:
# direct scanout on (vrcompositor's output goes straight to the panels), its orientation flags (driver_quest1
# DirectFlip), and scene mode (2): vrcompositor's eyes go straight to Monado, whose warp does the lens distortion and
# its chromatic aberration (docs/performance.md "scene mode"; checked worn by the user 2026-11-12; mode 0's 4x MSAA
# system layer cost ~25 ms a frame on Steam's loading screen)
[ -f "$ROOT/etc/quest1-direct-scanout" ] || echo 1 > "$ROOT/etc/quest1-direct-scanout"
[ -f "$ROOT/etc/quest1-direct-flip" ] || echo 19 > "$ROOT/etc/quest1-direct-flip"
[ -f "$ROOT/etc/quest1-warp-lens" ] || echo 2 > "$ROOT/etc/quest1-warp-lens"
# the right controller's render model, with the Oculus logo on its Oculus button instead of the menu glyph
# (src/steamvr-quest1/mkrendermodel.py, made from this SteamVR's own models; driver_quest1 uses it when present)
M=$(dirname "$0")/../src/steamvr-quest1/mkrendermodel.py
[ -f "$M" ] || M=/usr/local/lib/holo/mkrendermodel.py
if [ -f "$M" ]; then python3 "$M" "$R" "$ROOT/opt/quest1-steamvr/quest1"; else echo "no mkrendermodel.py: Oculus button glyph left as is" >&2; fi
# the PS VR2 Sense's render models: the installer's (installer/parts.py, sense_models), else the user's own when they put them there
# (src/steamvr-quest1/sensemodel.py); without any the Touch's are shown
for n in playstation_vr2_sense_left playstation_vr2_sense_right; do
	from=/usr/lib/quest1/rendermodels/$n
	[ -f "$ROOT$from/$n.json" ] || from=/home/steamos/rendermodels/$n
	install -d "$ROOT/opt/quest1-steamvr/quest1/resources/rendermodels"
	ln -sfn "$from" "$ROOT/opt/quest1-steamvr/quest1/resources/rendermodels/$n"
done
# The binding and Test Controller pages draw a controller from its type's profile. Ours are "oculus_touch", so
# SteamVR takes the type's pictures from its own oculus driver's profile: {oculus}/icons/oculus_touch_*.svg. The
# Frame's SteamVR has no such directory: the pages showed a broken image and every button's line at (0, 0)
# (2026-12-15, vrwebhelper_controllerbinding.txt: "/oculus/icons/oculus_touch_right.svg -> 404"). The two SVGs from
# the PC's SteamVR are kept in our driver's resources and copied there (approved by the user, AGENTS.md section 3).
I=$(dirname "$0")/../src/steamvr-quest1/quest1/resources/icons
[ -f "$I/oculus_touch_right.svg" ] || I=$ROOT/opt/quest1-steamvr/quest1/resources/icons
if [ -f "$I/oculus_touch_right.svg" ]; then
	install -d "$R/drivers/oculus/resources/icons"
	install -m 644 "$I/oculus_touch_left.svg" "$I/oculus_touch_right.svg" "$R/drivers/oculus/resources/icons/"
else
	echo "no Touch pictures: the binding pages will show none" >&2
fi
