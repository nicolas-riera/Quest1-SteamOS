#!/bin/sh
# Updates of the whole system, made on the headset itself (installer/update.py, docs/updates.md):
#  - quest1-update, the command;
#  - Steam's settings (System > Updates): Steam's helper steamos-update asks quest1-update.service, which runs as root,
#    for a check or an install, and passes its progress on; steamos-select-branch does the same for the channel;
#  - quest1-update-confirm.service: a new version is kept once it runs well, else the one before it comes back;
#  - quest1-carry.service: at a new version's first start, what changed in /etc since it was made (a Wi-Fi network added
#    before the restart);
#  - quest1-complete.timer: what the install had to go on without (a server that did not answer) is downloaded later, until it is there;
#  - a pacman hook: a package installed while an update waits for the restart makes that update be made again.
# Usage (root, on the headset or in the version being made): holo-update.sh install
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }
U=/etc/systemd/system

cat > /usr/local/sbin/quest1-update <<'EOF'
#!/bin/sh
# Quest 1 (holo-update.sh): updates of the system, docs/updates.md
exec /usr/bin/python3 /usr/lib/quest1/repo/installer/update.py "$@"
EOF
chmod 755 /usr/local/sbin/quest1-update

# --- Steam's settings ---------------------------------------------------------------------------------------------
# Steam runs its helpers as steamos. They can only ask for one of four things, by a word in a file: no argument, path or
# address of their own reaches the root side
cat > /etc/tmpfiles.d/quest1-update.conf <<'EOF'
d /run/quest1-update 0755 root root -
f /run/quest1-update/request 0644 steamos steamos -
EOF
cat > $U/quest1-update.path <<'EOF'
[Unit]
Description=System updates asked for by Steam's settings

[Path]
PathChanged=/run/quest1-update/request

[Install]
WantedBy=multi-user.target
EOF
# in the background of everything: the headset is in use meanwhile
cat > $U/quest1-update.service <<'EOF'
[Unit]
Description=System update (quest1-update)
# asked more than 5 times in 10 s, systemd would refuse it, and with it end the .path unit that starts it: nothing
# would be heard again until a restart (2026-12-24)
StartLimitIntervalSec=0

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/quest1-update serve-request
Nice=19
IOSchedulingClass=idle
CPUSchedulingPolicy=idle
OOMScoreAdjust=800
TimeoutStopSec=30
EOF
mkdir -p /usr/bin/steamos-polkit-helpers
cat > /usr/bin/steamos-polkit-helpers/steamos-update <<'EOF'
#!/usr/bin/python3
"""Quest 1 (holo-update.sh): Steam's settings check for a system update ("check") or install it. Exit status as Valve's
own: 0 there is one / it is ready for the restart, 7 up to date. Progress lines: "<percent>% <time left>"."""
import json, os, sys, time

D = "/run/quest1-update"
# Only a call without a word installs. At its first check after each start Steam asks what this helper can do
# (--supports-duplicate-detection): taken for an install until 2026-12-27, it installed the update without anybody asking, with Steam's
# settings waiting for it meanwhile. 1 = it cannot, and Steam checks without that option; one that is not known gets the same answer
words = [a for a in sys.argv[1:] if a != "--enable-duplicate-detection"]
if words not in ([], ["check"]):
    sys.exit(1)
op = "check" if words else "install"
me = "%d-%d" % (os.getpid(), time.time())


def status():
    try:
        with open(D + "/status.json") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


try:
    with open(D + "/request", "w") as f:
        f.write("%s %s\n" % (op, me))
except OSError as e:
    sys.exit("steamos-update: %s" % e)
t0, last, asked = time.time(), None, time.time()
while True:
    s = status()
    if s.get("request") == me:
        if "rc" in s:
            if op == "check":
                # Steam takes the last word it gets for the version ("update available to version parse error" without one,
                # 2026-12-26; read in steamclient.so): that one alone
                if not s["rc"] and s.get("version"):
                    print(s["version"])
            elif s.get("message"):
                print("steamos-update: " + s["message"], file=sys.stderr if s["rc"] else sys.stdout)
            # offline is not an error to show: the next check will tell
            sys.exit(7 if op == "check" and s["rc"] else s["rc"])
        p = s.get("percent", 0)
        if op == "install" and p != last:
            left = int((time.time() - t0) * (100 - p) / p) if p else 0
            print("%.2f%% %dm%02ds" % (p, left // 60, left % 60), flush=True)
            last = p
    elif time.time() - t0 > 60:
        # the service does not answer: another request is being served, or the units are not there
        sys.exit(7 if op == "check" else "steamos-update: another update is in progress")
    elif time.time() - asked > 3:
        # systemd does not see a request written while the service is ending (a check right after a change of channel)
        asked = time.time()
        with open(D + "/request", "w") as f:
            f.write("%s %s\n" % (op, me))
    time.sleep(0.5 if op == "check" else 1)
EOF
chmod 755 /usr/bin/steamos-polkit-helpers/steamos-update
ln -sfn /usr/bin/steamos-polkit-helpers/steamos-update /usr/local/bin/steamos-update
# Steam's "System Update Channel". It knows a few names (rel, beta, preview...); any other is shown only with its advanced
# channels on, or while in use, and can be left but not come back to by that menu's "Stable", which asks for "rel". Our test
# version is "preview", not "beta": Steam asks for "beta" by itself as soon as its own client is on a beta, and that must
# not bring anyone the version of the last push (read in steamui, 2026-12-22). Without its advanced channels the menu is always
# Stable, Beta and Preview, each for the system and the client at once, and shows nothing while the pair is none of them: so
# "beta" is kept as the name in use, and gives our releases (2026-12-23)
cat > /usr/bin/steamos-polkit-helpers/steamos-select-branch <<'EOF'
#!/bin/sh
# Quest 1 (holo-update.sh): the versions Steam's settings offer: rel and beta = the releases, preview = the one being tested.
# -l: the names, -c: the one in use, or a name to change to. Changing is for root: quest1-update.service does it
D=/run/quest1-update
now() {
	case "$(sed -n 's/^ *channel *= *\([a-z]*\) *$/\1/p' /etc/quest1/update.conf 2>/dev/null | tail -n 1)" in
	test) echo preview ;; beta) echo beta ;; *) echo rel ;;
	esac
}
case "$1" in
-l) printf 'rel\nbeta\npreview\n'; exit 0 ;;
-c) now; exit 0 ;;
rel) to=stable ;;
beta) to=beta ;;
preview) to=test ;;
*) exit 0 ;; # a channel we do not have: nothing changes
esac
i=0
while [ "$(now)" != "$1" ]; do
	[ $i -lt 60 ] || { echo "steamos-select-branch: no answer (another update in progress?)" >&2; exit 1; }
	# asked again every 3 s: the service may have been ending as it was asked
	[ $((i % 6)) != 0 ] || echo "channel-$to $$-$(date +%s)" > $D/request || exit 1
	i=$((i + 1)); sleep 0.5
done
EOF
chmod 755 /usr/bin/steamos-polkit-helpers/steamos-select-branch
ln -sfn /usr/bin/steamos-polkit-helpers/steamos-select-branch /usr/local/bin/steamos-select-branch
# Steam's "Check for updates" asks for a new BIOS too, after its client and the system. Without this helper the check ended as failed with
# both of them up to date (the user, 2026-12-26; Steam's systemmanager.txt: "jupiter-biosupdate check' returned: 127", "update
# check error"). There is none for this headset: 0, up to date. Its answers are not those of steamos-update, where 7 says so: here 7 is an update
# (read in steamclient.so, YieldingCheckForUpdateBIOS: 0 up to date, 7 available, anything else an error). v0.1.0 said 7, and Steam found an
# update at each check, for good ("update available to version ", with no version)
cat > /usr/bin/steamos-polkit-helpers/jupiter-biosupdate <<'EOF'
#!/bin/sh
# Quest 1 (holo-update.sh): no BIOS that Steam could update
exit 0
EOF
chmod 755 /usr/bin/steamos-polkit-helpers/jupiter-biosupdate

# --- a new version's first starts -----------------------------------------------------------------------------------
# At every start, not only for a version on trial: it also tells the bootloader that this one runs, without which a headset stops
# starting after 7 times. With the condition that a trial be there a new installation never said so (issue #166, 2026-12-23)
cat > $U/quest1-update-confirm.service <<'EOF'
[Unit]
Description=Keep a new version of the system once it runs well, or go back to the one before
ConditionPathIsDirectory=/sysroot/quest1/boot
After=multi-user.target

[Service]
ExecStart=/usr/local/sbin/quest1-update confirm

[Install]
WantedBy=multi-user.target
EOF
cat > $U/quest1-carry.service <<'EOF'
[Unit]
Description=Settings changed since this version of the system was made
ConditionPathExists=/usr/lib/quest1/carry.json
DefaultDependencies=no
After=local-fs.target
Before=sysinit.target systemd-tmpfiles-setup.service
RequiresMountsFor=/sysroot

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/quest1-update carry

[Install]
WantedBy=sysinit.target
EOF

# --- what an install went on without ----------------------------------------------------------------------------------
# The pictures of the PS VR2 Sense controllers, the charge screen's font and the Frame's performance overlay come from servers that never stop an install (installer/parts.py,
# LATER). Until 2026-12-28 a headset whose install met one that did not answer stayed without them until its next update
cat > $U/quest1-complete.service <<'EOF'
[Unit]
Description=Download what the installation had to go on without
ConditionPathExists=|!/usr/lib/quest1/charger.ttf
ConditionPathExists=|!/usr/lib/quest1/rendermodels/models.zip
ConditionPathExists=|!/usr/lib/quest1/mangoapp/mangoapp
After=network-online.target

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/quest1-update complete
# no network yet, or the server still away: the next time will tell
SuccessExitStatus=1
Nice=19
IOSchedulingClass=idle
CPUSchedulingPolicy=idle
OOMScoreAdjust=800
EOF
cat > $U/quest1-complete.timer <<'EOF'
[Unit]
Description=Download what the installation had to go on without

[Timer]
OnActiveSec=2min
OnUnitInactiveSec=15min
AccuracySec=1min

[Install]
WantedBy=timers.target
EOF

# --- packages ------------------------------------------------------------------------------------------------------
mkdir -p /etc/pacman.d/hooks
cat > /etc/pacman.d/hooks/zz-quest1-update.hook <<'EOF'
[Trigger]
Operation = Install
Operation = Upgrade
Operation = Remove
Type = Package
Target = *

[Action]
Description = Checking the update that waits for the restart (Quest 1, holo-update.sh)
When = PostTransaction
Exec = /usr/local/sbin/quest1-update invalidate
EOF
# what this headset never uses is not installed by later package updates either (installer/slim.txt)
S=$(dirname "$0")/../installer/slim.txt
if [ -f "$S" ]; then
	sed -i '/^# quest1 slim$/,/^# quest1 slim end$/d' /etc/pacman.conf
	# one NoExtract line a pattern, in their order; a {lang} line once for each of the "languages" (parts.py slim_patterns)
	{ echo '# quest1 slim'; awk '/^#/ || !NF {next}
		$1 == "languages" {n = split($0, l); next}
		/\{lang\}/ {for (i = 2; i <= n; i++) {p = $0; sub(/\{lang\}/, l[i], p); print "NoExtract = " p}; next}
		{print "NoExtract = " $0}' "$S"; echo '# quest1 slim end'; } > /run/q1slim
	sed -i '/^\[options\]$/r /run/q1slim' /etc/pacman.conf
	rm -f /run/q1slim
fi

systemctl daemon-reload
systemctl enable quest1-update.path quest1-update-confirm.service quest1-carry.service quest1-complete.timer
echo "holo-update: installed"
