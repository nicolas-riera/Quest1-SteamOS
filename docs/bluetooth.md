# Bluetooth

The Quest 1's Bluetooth is the Bluetooth side of its Qualcomm WCN3990 (Wi-Fi is the other side, on SNOC). On Android,
Meta's HAL (`android.hardware.bluetooth@1.0-impl-qti.so`) drives it from userspace over `/dev/ttyHS0`. The Steam
Frame uses BlueZ on a kernel driver: so do we, with BlueZ and the kernel's `hci_uart` QCA protocol.

Status (2026-11-06): hci0 comes up powered (BR/EDR and LE) with the headset's own address about 13 s after
`quest1-bluetooth.service` starts; LE scans and BR/EDR inquiries find the devices around; a DualSense pairs from Steam and works (user, 2026-11-06).
On 2026-11-05 events from the chip were lost (no Disconnection Complete, no Inquiry Complete, so BR/EDR discovery
hung and a DualSense could not pair): the UART slept between transfers (Userspace, below).

## The chip (probed from userspace, 2026-11-05)

- Power: the `bt_power` rfkill (Meta's `bluetooth-power.c`, regulators only). The supplies are shared with Wi-Fi, so
  cutting `bt_power` does not reset the Bluetooth core: it keeps its state, its UART speed included, across power
  cycles and even reboots (a core left at 3 Mbit/s by an earlier run stays deaf at 115200). The WCN399x power pulses
  reset it: a circuit on its receive line decodes 0xC0 sent at 2400 baud (off) and 0xFC at 115200 (on), flow control
  off. After them it answers HCI_Reset at 115200 within 0.3 s. The version request only gets an answer after an
  HCI_Reset.
- Version (EDL vendor command 0xFC00 / 0x19): product 0x0a, ROM 0x0201, SoC id 0x40010214 = WCN3990 2.1, patch 1
  (2 once the patch is applied). The reply is followed by a Command Complete with opcode 0, as on later WCN399x.
- Firmware, in Meta's `vendor/firmware` (exposed in `/run/fw`, the kernel's firmware path, by holo-android-blobs):
  `crbtfw21.tlv` (patch, 130 KB) and `crnv21.bin` (NVM, a type-4 TLV enclosing several tag sets, the first of
  type 2). The `bluetooth_a` partition is empty.
- Patch download (TLV download mode 3): no segment is acknowledged, not even the last one, contrary to Linux's
  rule. ~150 ms after the last segment the core has applied the patch and sends in-band sleep wake indications
  (0xFD) until the host answers 0xFC. Segments sent back to back faster than the UART carries them are lost (the
  download then does nothing); one at a time, each fully sent before the next, it works.
- NVM download: each segment acknowledged by a vendor event and a Command Complete. The HCI_Reset that follows is
  answered, then the core restarts with its NVM: a command sent right after that answer is lost.
- Address: the NVM's BD_ADDR tag is all zeros. Meta keeps the headset's address in persist
  `bluetooth/.bt_nv.bin`: 9 bytes, `01 01 06` then the address in NVM byte order (it ends with Oculus' OUI
  2C:26:17 when reversed). Read only.

## Kernel (`kernel/bt-wcn3990.patch`, `kernel/steamos.config`)

Meta's 4.4 tree has `hci_uart` with the QCA protocol for ROME chips only, and it was never built there: it did not
compile (`hci_ldisc.c` initialized a removed `rx_lock`), `btqca.c` could not download anything (its file-size
checks always ended in "wrong config type selected"), and closing the line discipline unregistered and freed the
hci_dev twice (a kernel oops when btattach exits, e.g. restarting the service: it crashed the headset on
2026-11-05). Bluetooth's log helpers printed a pointer instead of the message (`%pKV`: a `%p` -> `%pK` replace
that also hit `%pV`). The patch:

- `hci_qca.c`: the WCN399x power pulses (Linux 5.x `qca_wcn3990_init`), an HCI_Reset, the version read at 115200 to
  tell a WCN399x (SoC id 0x4001xxxx), then 3 Mbit/s: the host switches as soon as the command has left the UART.
  This chip sends no vendor event after the speed change (the driver waits 100 ms for it and goes on), and toggling
  flow control around the switch garbled the next commands. Then the firmware, each unacknowledged segment waited
  for until it has left the UART (~11 s for the patch). No in-band sleep on a WCN399x (below).
- `btqca.c`: WCN399x firmware names (`qca/crbtfw%02x.tlv`, `qca/crnv%02x.bin`, from the ROM version), the TLV
  download modes with an injected Command Complete (Linux 5.4), the last patch segment unacknowledged on a WCN399x,
  NVM files with several tag sets (Linux 5.17), larger file limits, the NVM edited on a copy; the address written
  into the NVM's BD_ADDR tag from the parameter `btqca.nvm_bdaddr` (12 hex digits, NVM order); `qca_set_bdaddr`
  (0xFC14) for later changes; 300 ms for the patch to apply before the NVM, 200 ms after the final reset.
- In-band sleep and deep sleep off in the NVM (HCI transport tag 17 bit 7, tag 27 bit 0), like Qualcomm's HAL with
  its low-power mode off: with them on, the core answered the host's wake indication after the NVM but never the
  HCI reset that followed. A plain H4 UART; the core stays awake while the service runs.
- `hci_core.c`: `__hci_cmd_send` (Linux 5.1), for segments the chip does not acknowledge.
- Config: `BT_HCIUART` (H4, QCA), RFCOMM, BNEP, HIDP; HID drivers for Sony and Microsoft pads and Apple keyboards
  (Steam itself reads pads through hidraw).

Left: a "command 0xfc00 tx timeout" line during the download (the version read's Command Complete has opcode 0,
which does not stop hci_core's command timer; harmless), and the patch download could go faster than one segment
per ~20 ms.

## Userspace (`device/holo-bluetooth.sh`)

`quest1-bluetooth.service` runs `quest1-bt start`: link `/run/fw/qca` to `/run/fw`, set `btqca.nvm_bdaddr` from
`.bt_nv.bin`, keep the UART awake, power the chip through `bt_power`, then `btattach -B /dev/ttyHS0 -P qca -S 115200`, which keeps the
line discipline (and hci0) while it runs; the kernel downloads the firmware when hci0 registers and bluetoothd
(BlueZ) powers it on. Stopping the unit cuts the chip's power (restart tested).

The UART's clock: msm_serial_hs uses runtime PM (`/sys/class/tty/ttyHS0/device/power`, autosuspend 100 ms) and
turns its clock off once a transfer is done; bytes the chip sends while it is off are lost. Replies right after a
command arrived (the UART was still awake), events that come later did not: an inquiry ended without its Inquiry
Complete and found 1 device instead of 6-7, disconnections and incoming connections were missed. Qualcomm's HAL
uses in-band sleep, whose wake bytes the host can afford to lose; with it off here, `quest1-bt` sets the UART's
`power/control` to `on` while the unit runs (`auto` again when it stops).

Pairing: BlueZ starts with Pairable off, so the kernel isn't bondable and answers a pad's pairing with "No Bonding":
the link key is thrown away, BlueZ shows the pad "Paired: no / Bonded: no" and rejects its next connection
(`hidp_add_connection() Rejected connection from !bonded device`; the pad turns off). `holo-bluetooth.sh` sets
`AlwaysPairable = true` in `/etc/bluetooth/main.conf`. Restarting bluetoothd under a running Steam leaves Steam with
stale D-Bus proxies (its Bluetooth page then finds nothing): restart Steam after it.


## SDP and the WMR controllers (2026-12-18)

The symptom: a Windows Mixed Reality controller (docs/wmr-controllers.md) paired from Steam vibrated, BlueZ showed it
connected, and nothing came: no hidraw node, the headset said "not connected". Turned off and on, it worked. At
other tries it connected and disconnected in a loop, or would not connect at all.

The cause: after pairing, BlueZ reads the device's service records (SDP) over an L2CAP channel with its default
receive MTU, 672. The controller's records are 981 bytes, so it answers in two parts (an SDP continuation). Right
after pairing it never answered the request for the second part (btmon captures on the headset: the request went
out, nothing came back until the channel timed out); in normal use it missed it now and then too. What BlueZ did
next depended on what it had: with no record it kept no Vendor/Product and the HID connection was never made; with a
record cut in the middle ("Could not parse HID SDP record") it looped connecting; and a controller left waiting on
its own answer did not answer BlueZ's HID connection either (`control_connect_cb() ... Connection timed out`).

How Windows does it (an HCI capture of a Windows 11 pairing of the same controller, with Microsoft's Bluetooth Test
Platform `btvs`, kept off the repository: it holds addresses): it opens the SDP channel with a larger MTU and gets
the 981 bytes in one answer, then opens the two HID channels (PSM 0x11, 0x13) itself within 400 ms of the pairing.
Checked on the headset with our own SDP client: with a receive MTU of 1024 the controller answered in one part, 3
times of 3.

The fix: `libquest1_sdpmtu.so` (`src/btsdpmtu`), preloaded into bluetoothd by a drop-in
(`bluetooth.service.d/quest1-sdpmtu.conf`, `device/holo-bluetooth.sh`). It wraps `connect()`: an L2CAP socket that
connects to PSM 1 (SDP) gets its receive MTU raised to 65535 first (`L2CAP_OPTIONS`), which is what BlueZ's own
`SDP_LARGE_MTU` flag does; its service browse just doesn't set it. Nothing else is touched. Measured on the headset
(btmon): the configuration request carries MTU 65535 and the 981 bytes come in one answer; the left controller,
paired from Steam, ran 2 s after the pairing, without being turned off and on (user, 2026-12-18).

## Game controllers' permissions (2026-12-18)

A DualSense paired again came up "connected" in Steam and did nothing. Its event and hidraw nodes were root 0600:
systemd 258's rules give joysticks to the active seat session (`uaccess`), and Steam runs here without a logind
seat session, so nobody got them. `holo-bluetooth.sh`
writes `/etc/udev/rules.d/99-quest1-gamepads.rules`: joystick event nodes and the hidraw nodes of Sony, Nintendo,
Valve, 8BitDo and Microsoft pads go to the `input` group (steamos is in it), 0660; the WMR controllers' hidraw nodes
stay root's (q1wmrd reads them). Checked: the DualSense worked right after a new pairing (user).

## Bluetooth audio (2026-12-23, issue #60)

A Google Nest Hub paired from Steam's settings, then nothing: no sound output, and the Nest Hub did not see that anything had
connected. The adapter offered no audio profile at all (`bluetoothctl show`: neither Audio Source nor Hands-Free). WirePlumber
registers them, and its Bluetooth monitor waits for its user to have the active seat (`monitor.bluez.seat-monitoring`, through
logind). Steam is a system service here, its user has no seat, so the monitor never loaded.

`device/holo-audio.sh` turns that wait off (`/etc/wireplumber/wireplumber.conf.d/50-quest1-bluetooth.conf`, WirePlumber's own setting
for it). Checked on the headset: the profiles are there (A2DP with SBC, AAC, aptX, LDAC, Opus; HFP) as soon as WirePlumber starts,
and the Nest Hub played the headset's sound until the owner unpaired it.

**It was not the default output.** `quest1-output` has priority 2000, WirePlumber gives a Bluetooth output 1010, so Steam's automatic
choice stayed on the headset. Bluetooth outputs now get 2600 and USB ones 2500; the microphone stays the headset's (a Bluetooth one
would bring the sound down to telephone quality). USB sound cards were off altogether: the rule that keeps WirePlumber away from the
SoC's card (docs/audio.md) named every card. They are let back in by their own name. Not checked: no USB card at hand.

**Pairing it again failed**, each time, 0.5 s after the pairing itself had succeeded. In btmon: both sides ask for encryption as soon
as the link is authenticated, the chip answers ours with LMP Error Transaction Collision (0x23), and Linux 4.4 takes it for a failed
encryption and disconnects. Android's stack waits and asks again. `kernel/bt-encrypt-collision.patch` does the same: the link is kept, and our
request sent again 250 ms later if the other side's did not go through, three times at most.

Checked on the headset the same day, with that kernel started from RAM: the Nest Hub paired again and connected, with one collision in
the kernel's log ("encryption collision 1, once more"), and became the default output by itself (AAC).

`hci0 ACL packet for unknown connection handle 3804` fills the kernel's log while Bluetooth works: 3804 is 0xEDC, probably the
handle Qualcomm's chips send their own debug log on (Linux's later hci_qca.c sets such packets aside). It takes nothing from the
connections.

## A controller lost while the headset looks for others (2026-12-23)

The symptom (user): a WMR controller paired from Steam's Bluetooth page ran, then went after 8 to 10 s. BlueZ still said
connected, there was no hidraw node any more, and nothing brought it back but turning the controller off and on; with the page
still open it went again 10 s later.

The cause is two things that meet. Steam's page looks for devices for as long as it is open (an LE scan, then an inquiry of 5 s,
over and over), and the chip has little time left for the links. q1wmrd sends a tracked controller about 290 small packets a
second (a time sync every 5 ms, docs/wmr-controllers.md, and a flash train for each exposure): the socket's queue was full within
seconds. And BlueZ, when one output report finds the queue full (`hidp_send_message() BT socket write error: Resource temporarily
unavailable`), takes the HID device away (`hidp_send_output`, `uhid_disconnect`) but leaves its connection up: "connected", and
dead. Any pad that gets many reports (rumble, lights) can meet the second half.

The fix, one for each half:

- q1wmrd counts the packets on their way: the reports name the last one that reached the controller. Above 32 it waits
  (`SendWindow`, `src/q1wmr/q1wmr_ledsync.h`; 5 to 10 is usual). A flash that waits longer than that is over anyway.
- `libquest1_sdpmtu.so`, already in bluetoothd, wraps `writev()`: a HID output report that finds the queue full is dropped and
  said sent. Only for output reports on a Bluetooth socket; a link that is really gone still says so.

Tests: `TestSendWindow` in `src/q1wmr/test_q1wmr.cpp` (a slow link for 5 s: over 1,000 packets waited without the count),
`src/btsdpmtu/test_hid_output.c` (the library whole, over a full socket).

On the headset, with the page open and looking: the controller stays (user, worn). It follows less smoothly while the page is
open, as the search has the radio.

## A Steam Controller that stopped (2027-01-01)

The symptom (user): a Steam Controller (2026), paired over Bluetooth LE, gave Steam no input any more a few minutes after it had connected.
BlueZ still said connected. Connecting it again did not help; a restart of Bluetooth did, for some minutes.

What was seen while it was so: the controller went on sending its ~130 reports a second (btmon) and answered what it was asked; Steam's
"Controller Work" thread stood in `__uhid_report_queue_and_wait`; every feature report, of Steam's or of a test program, failed after 5 s
with EIO; and opening its hidraw node hung.

The cause: for a Bluetooth controller bluetoothd makes the HID device through `/dev/uhid`, and the kernel passes it each feature report that a
program asks, with a number of 32 bits that the answer has to carry. BlueZ 5.84, Holo's, takes that number as a `uint8_t` on the way back
(`bt_uhid_set_report_reply`, `bt_uhid_get_report_reply`, `src/shared/uhid.c`). The 256th answer carries 0, the kernel takes it for
a late one and drops it, and so with all that follow. Each request then waits its 5 s in the kernel, holding hidraw's lock: Steam asks for
some by itself, all the time, and its thread for controllers hardly does anything else. BlueZ 5.85 keeps the 32 bits.

The fix: `libquest1_sdpmtu.so`, already in bluetoothd, notes the number of each request as bluetoothd reads it from `/dev/uhid`, and puts it
back whole into an answer that carries its low 8 bits only. uhid asks a device for one thing at a time, so there is only the last one to know. With
BlueZ 5.85 or later it finds nothing to put right, and can go. Classic Bluetooth controllers (DualSense, WMR) go through the same two functions
(`profiles/input/device.c`); whether any is asked for 256 feature reports in a connection was not looked at.

Test: `src/btsdpmtu/test_uhid_number.c` (the library whole, 2,000 requests of each kind answered as BlueZ 5.84 does).

Measured on the headset with the same change in a library of its own: 1,842 feature reports in two runs over one connection, none waited (61 ms
for the slowest two), ~135 input reports a second all along. Five were refused at once (`Attribute PDU was invalid`, from the controller), and the
next ones answered; before, it stopped twice, 4 and 12 minutes after it had connected, with test programs
asking too. Not measured: how long Steam alone takes to get there.

## Notes moved from the to-do list (2026-11-08): Hardware

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- Power LED: Meta's battery colours since 2026-11-03 (`device/holo-battery.sh`). Later (low
  priority): let the user control it, e.g. from the quick menu.
- Bluetooth lost events (user, 2026-11-05: DualSense pairing failed, discovery hung): the UART's runtime PM
  suspended it 100 ms after each transfer and bytes the chip sent later were lost (no Inquiry Complete,
  Disconnection Complete or incoming connection). Fixed 2026-11-06 (quest1-bt keeps it on, docs/bluetooth.md):
  BR/EDR inquiries complete and find several times more devices. A DualSense pairs and works since AlwaysPairable (user, 2026-11-06). Left: the
  power cost (in-band sleep would let the UART sleep).
- Bluetooth (docs/bluetooth.md): up since 2026-11-05 evening (hci0 up, LE scans find devices). Left: pairing
  a keyboard/mouse, a gamepad, audio (A2DP); Steam's and Plasma's Bluetooth settings; `rfkill block bluetooth`
  cuts the chip's power (bt_power rfkill) under the attached hci0: check what Plasma's toggle does; a faster
  patch download (~11 s).
- USB OTG (low priority): keyboards, storage and other USB devices on the headset's port.

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

## Hardware

- Heat after hours of use: read the thermal zones after a long session (stream, games) and check whether the
  kernel's thermal mitigation throttles the CPU/GPU meanwhile (the fan and the CPU clocks follow the temperature now,
  docs/performance.md).
- Bluetooth works (user, 2026-11-12): more tests and polish: keyboard/mouse, audio (A2DP), Steam's and Plasma's
  Bluetooth settings, what Plasma's toggle does to the chip's power, a faster patch download (~11 s), the UART's
  power cost (in-band sleep).
- Power LED colour controlled by the user (low priority).
- USB OTG: keyboards, storage and other devices on the headset's port (low priority).
