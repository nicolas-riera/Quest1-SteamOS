
## The USB link is not a network in the first-boot setup (2026-12-21, #137)

Reported 2026-12-19: on the first-boot setup's network step, picking "Wired connection 1" made the headset reboot and
leave a navy blue screen. The reboot itself is the setup's normal end (Steam writes `CompletedOOBEStage1`, then logind
reboots; docs/frame-mode.md): the bug is that the step accepted a link with no Internet. "Wired connection 1" is
NetworkManager's automatic profile for an ethernet device, here usb0, the static link to the PC. The intended split
(NetworkManager runs wlan0 only) should keep it from existing, so something let NetworkManager manage usb0 on that
install; which one is not known without the headset.

Fix, in `device/holo-wifi.sh`: the options file is now `99-holo-quest.conf` (sorts after anything the base image
sets; the old `10-` file is removed), usb0 is also unmanaged by name (`[device-q1-usb0] managed=0`),
`no-auto-default=*` stops automatic profiles, and ethernet profiles already saved in
`/etc/NetworkManager/system-connections` are removed (that folder survives updates). `tests/test_boot_network.py`
checks all four.

Not checked on a headset: that the list in Steam's setup no longer shows a wired entry, and which file of the base
image overrode the old options. To check after a fresh install: `nmcli device status` must list wlan0 only,
`nmcli connection show` no wired profile, and the setup's network list only Wi-Fi networks.
