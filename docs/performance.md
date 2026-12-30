# Performance

Where the frame time goes and what was tried. Current numbers and the direct scanout path:
docs/direct-scanout.md; Steam's UI: docs/steam-gpu.md.


## 2026-12-30: the whole view blue as the room is recentred, the laser a metre wide (#303)

Worn, with the dashboard open: at each recentre the laser "went into the face" for half a second and the whole view was blue.

**Cause, in the layer's own picture of the controllers** (`quest1_ctrls.c`). A frame's controller sits in its hand by the frame with the least motion (the seat), and what differs from that is the same for all of the hand's parts: the largest of them is
brought to the seat, the others go along. As SteamVR recentres its room it leaves the controllers' models out of two or three frames and draws the laser alone. The laser was the largest part then, so it was put where the model sits, with the model's
size: a unit cylinder, a metre wide and a metre long, from the hand on. That stayed until the next frame whose parts were all known, which is longer the longer SteamVR takes for the frames of a recentre.

**Fix.** Only a model is brought to the seat; a laser without one stays where its hand has it. And whatever the reason, a laser that comes within 7 cm of an eye or is wider than 3 cm is drawn by nobody (`q1k_in_face`), neither by the layer nor in
SteamVR's frame, and the layer's log says so with its measures.

**Measured on the headset** (unworn, panels on, two controllers simulated by the driver, the head turned and moved by a test build, four recentres with the dashboard open): with the second half of the fix alone, the log had five pictures or more with a laser of
1000.0 mm, one frame after the room moved, from a list with one part. With both, none, and the laser was in 90 pictures a second all along. SteamVR's own frames had the laser more than 0.48 m from the eyes in each of 1695 frames
around such recentres, by its button and by its API: it was never SteamVR's. `test_ctrls_gpu.c` has the frame with the laser alone: 1000 mm wide and 60 mm off without the fix. Left: worn.

## 2026-12-30: the dark line on Steam's page, the part of it that was left (#256)

The owner still saw a thin black rectangle that moves with the head on a version that has the fix of 2026-12-26 (below). With the head still, pictures of the panels
had shown none. It was looked for on the PC this time, with a head that turns.

**Cause.** The warp draws the page's cells with two shaders: the cells across the rectangle, whose shader joins the frame's part of the page to its own texture without a line, and
those inside of it, whose shader knows of no join. A cell counted as inside from the rectangle's edge on. But the layer leaves the page out only from 2 to 3 of the frame's pixels inside of that
edge, and a tap reads half a pixel further: a cell whose side fell into those 3.5 pixels had the join in it and the shader without it. The page was then as dark there as before
the first fix. Which cells these are changes with every turn of the head, so pieces of the rectangle's outline came, went and slid along.

**Fix** (`Q1_PAGE_JOIN`, `quest1_page.h`): a cell is inside only from 3.5 pixels of the frame inside of the rectangle. The shaders are the same.

`test_page_join.c` goes the whole way of a warp on Mesa's software Vulkan: a panel of one gray, flat and bent, the frame with the hole, the turned grid, the cells' lists, the committed shader. With the
warp's own mesh (`warp_build_mesh`, taken out of its file for the measurement) and the head turned by 0 to 3 degrees since the frame:

| A gray of 150, 2808 pictures | Before | Now |
| --- | ---: | ---: |
| darkest value on the join | 130 | 150 |
| pictures with a line | 2796 | 0 |
| length of the outline that is dark: mean, most | 3 %, 32 % | 0 |

What it adds: 9 of the 1600 cells of a panel (0.5 % of its pixels) go to the other shader. The GPU's time was not measured.

What is ruled out: a gap between the two that opens as the head turns. The page's place is taken from the place in the frame's buffer, so both are turned by the same grid, with the same rotation, for each colour; a
step to the side moves neither (the warp turns only).

**A panel that lets a little through** (SteamVR's settings) had a faint bright line there instead: 155 for 150 with an alpha of 0.97, taken for the test, in all of 56 pictures. The frame's part of the join was laid *over* the panel's
own texture by its alpha, and at the join that is the same panel twice. The share that the frame has of it is its alpha against the panel's: `quest1_page_spv.h` takes that now, and the line is gone. For an opaque panel it is the same number.
Only the shader of the cells across the rectangle changed, in the pixels where the frame and the texture meet; the headset's GPU time was not measured with it.

**On the headset** (2026-12-30, before that last change, unworn, panels on, Steam's page made one gray, pictures of the panels with the warp turned by 20 angles from 0.1 to 2.6 degrees, pixels darker than the page with the page on both sides):

| | Before | Now |
| --- | ---: | ---: |
| dark pixels in a picture | 153 to 311, other places at each angle | 140 to 183, the same place at nearly every angle |

In another run of 6 angles, one picture of the version before had pieces of the line in all three colours (266 pixels, down to half of the page's value), none of the new one. What stays is no line: the page's upper
edge in blue alone, which the lenses' correction puts beside the other colours'. The warp's GPU time shows no difference: 6.8 to 7.6 ms on average now, 7.1 to 7.5 before, by the run.

Not checked yet: worn. Left: the picture for the PC (the spectator's shader) still joins the two the old way.


## 2026-12-27: what all of it gives a PC game

Old and new by turns, one start of Steam and SteamVR each, panels on, nobody wearing the headset, menus closed for 90 s, beside a program that only looks like a game: **1217 -> 1512 MB available**. The menu
opened after 0.2 s both times, the bar's popup for the first time after 1.7 and 2.0 s. With less than 600 MB beside a game some 170 MB come once more (Steam's graphics process, below). Beside Sopwith VR 680 to
880 MB were available, 540 before; a part of that comes from work on the games themselves that is not in here.

Both numbers are from v0.1.0's system with every change of that night in it; the sections up to `q1-hangwatch`'s are those that bring memory. All of it together was not measured again on a later version.
SteamVR's sky at half its size, 24 MB of GPU memory, was in the 1512 too and is not in here.

Not checked: hours of it (the longest run was one hour, with an earlier version of the graphics process' rule), a stream to the headset while the menus stand still, and what Steam or SteamVR draw over a game
while the dashboard is hidden (a notification, the volume's bar, the keyboard a game asks for): a page that stands still draws nothing.


## 2026-12-27: the controllers' textures at 1024

vrcompositor keeps the colour texture of each controller's render model uncompressed, with its mip levels: two of 2048x2048, 21.5 MB each, memory of the GPU that no swap takes,
in every state, streams and Encore's games too. `mkrendermodel.py`, which already copies SteamVR's Touch models, now writes that texture at 1024x1024: 5.4 MB each, 32 MB less
(vrcompositor's kgsl memory 376 -> 344 MB, two starts each). PC games made with SteamVR's Unity plugin load the same texture for themselves.

What it costs in sharpness, from the Quest 1 model's mesh: at 2048 it has 5.2 to 12.6 texels for each mm of the controller (8.6 for the median of its surface), at 1024 half of
that. An eye's picture, 1500 pixels over ~94 degrees, has about 700 / distance in mm: 2.3 pixels for each mm at 30 cm. So the GPU reads the 1024 level at arm's length anyway,
and the coarsest twentieth of the surface is softer only nearer than ~27 cm. The mean is taken of the light, not of the sRGB values, as the GPU's own mip levels.
The WMR controllers' textures were 1024 from the start.
Worn, the controllers looked fine up close.


## 2026-12-27: SteamVR's memory that it never touches

Beside a game, vrcompositor touched 6 of its own 167 MB in 90 s and vrserver 3 of 28 (`clear_refs`, then `Referenced` in `smaps`). It is what their start left over, most of it empty: 146 MB took 11 MB in zram.
The kernel never packed it, because the unit is protected (`MemoryLow=700M`, for the pages it does work with). `q1-memguard` now asks for it 20 s after a PC game's start (`src/memguard/q1_vrcold.h`):
`memory.high` goes down to 48 MB in steps, which takes 3 to 5 s, and right after that the limit is gone again.

Panels on, a program that only looks like a game, by the real q1-memguard:

| | before | after |
| --- | ---: | ---: |
| vrcompositor / vrserver, in memory | 199 / 53 MB | 62 / 29 MB |
| pictures a second | 71.8 | 71.4 in the 5 s of the packing, then 71.8 |
| page faults in the next 90 s | | 10 / 30 |

It gave 165 MB of available memory, measured apart from the menus' pause. As the menu opens some hundred pages come back; it was shown after 0.27 s. The rest stays packed, also after the game. Not touched: the
tracking (12 of 53 MB in use) and Monado, where a late page would show at once.


## 2026-12-27: the menus' web pages stand still beside a PC game

**Since 2026-12-29 only while the game loads** (the end of this section).

A game that Steam started runs, the dashboard is hidden, and yet Steam's and SteamVR's web pages (`steamwebhelper`, `vrwebhelper`, 17 to 20 processes) took 27 % of a core in Sopwith VR, 60 to 150 % for the
first seconds after the dashboard had closed. Once it has been hidden for 15 s, `q1-memguard` now stops them (SIGSTOP) and takes their memory down to 20 MB for each of the two groups
(`src/memguard/q1_menuhold.h`): what stands still reads nothing back, as it did at 150 MB.

**Whatever needs one of these pages must let them go on first** (SIGCONT, after `quest1-menus-wake` is made so that q1-memguard does not stop them again in between). A page that stands still answers nothing and says
nothing about it. Something new that asks Steam or SteamVR for a page, or that a page has to act on, goes into this list, with a test:

| What needs them | Who wakes them | Test |
| --- | --- | --- |
| the system button of the Touch, Windows Mixed Reality and Sense controllers and of the hands | the driver, before SteamVR hears of the press | `test_the_menus_are_woken_by_every_menu_button` |
| the dashboard asked for by a program of ours: `vrdash`, `q1apps`, `q1desktop` | each, right before it asks | `test_every_program_that_opens_the_dashboard_wakes_the_menus_first` |
| a `steam://` link: the power button's short press, its long one and the automatic sleep (`quest1-powerbutton`), Encore's sign-in page and its entries in Steam's library (`encore-setup.py`) | `/usr/local/bin/steam`, which all of them call | `test_a_steam_link_wakes_the_menus_first`, `test_every_steam_link_goes_through_the_command_that_wakes_the_menus` |
| the dashboard that shows by any other way (`quest1-dashboard-hidden` goes) | q1-memguard | `test_only_the_wake_ends_a_look_early`, `test_menuhold.c` |
| the end of the game | q1-memguard, within a second | `test_menuhold.c` |
| q1-memguard that ends or is killed | itself, as it ends or as systemd starts it again 2 s later | `test_the_menus_go_on_when_the_guard_ends` |
| SteamVR's keyboard, when a game asks for it (`KeyboardOpened_Global`, 6 ms after the call, also while they stand still); they stay awake until it closes | the SteamVR driver (`src/steamvr-quest1/menus_seen.h`) | `test_menus_seen.cpp`, `test_a_keyboard_that_a_game_asks_for_wakes_the_menus` |
| a keyboard asked for through Steam's own API (ISteamUtils) | not known: it may not come by SteamVR | |

They stand still again 15 s after the last wake if the dashboard is still hidden.

Who sends them a signal has to know too: one that stands still takes it only as it goes on. The quick menu's leak watch (`q1qamd`) would have ended Steam's browser just as the menu was opened, so it leaves
one that stands still alone (`test_leak_decision_only_idle_and_over_the_limits`).

The pages that were in memory as they stopped are read back at once (`src/memguard/q1_prefetch.h`): the processes' own through `process_vm_readv`, a file's with `posix_fadvise`. Never a file's page through
the process: this kernel makes a private copy of it (94 MB of copies in Steam's pages after two pauses). Which pages these are is noted by a child at a normal priority, as q1-memguard is real time and the game
would wait for it; their memory goes down to 20 MB only once that is done, and if the menu is wanted before, the child ends and there is nothing to read back.

| Screens off, a program that only looks like a game, v0.1.0 | Before | Now |
| --- | --- | --- |
| available beside it | 1180 MB (trimmed) | 1270 MB |
| the menu, from the button | 0.28 to 0.33 s | 0.39 to 0.40 s |
| the first menu page opened in it | 0.9 to 1.4 s | 1.8 to 2.1 s |

Beside Sopwith VR itself the menu came after 0.4 to 0.8 s and its pages after 0.6 to 1.9 s, 2.6 s at the slowest, after a long pause. A page that is stopped just after its birth leaves the menu broken: hence the 15 s.

**Beside Encore's games too since 2026-12-28.** They had been left out: their pages were trimmed and went on, every few seconds, since what is trimmed of a page that works comes back. The same day SteamVR's memory that it never touches is packed beside
them as beside a PC game. Started from Steam, panels lit, nobody wearing it, Steam started again before each start, the two guards in turn (without, with, with, without, without, with) [M]:

| | the pages go on | they stand still |
| --- | --- | --- |
| Pistol Whip, from "Play" to its menu at 55 pictures a second or more | 92, 107, 116 s | 71, 77, 78 s |
| its first picture | 26, 26, 27 s | 26, 27, 28 s |
| available at the least | 189 to 199 MB | 154 to 166 MB |
| Space Slurpies, pictures a second | 34, 34 | 34, 34, 34, 34 |

So Pistol Whip is at its menu some 30 s sooner: it loads with nothing beside it that wants the same memory and the same CPUs. A game that had its room already draws no faster.

**Tried beside it and left out (2026-12-29)**, each from "Play" to Pistol Whip's menu, by turns, with the pages standing still in all of them. 2.6 GB are swapped out in those 70 s, so the kernel's side of it looked like the next thing to gain:

| | as it is | with it |
| --- | --- | --- |
| `kswapd` allowed on all CPUs, not on 0 to 3 alone | 72, 73, 77 s; the game's threads had to make room themselves 100 to 1200 times | 71, 72, 73 s; 2 to 70 times |
| 1 GB of zram packed by lz4 before the one packed by zstd | 67 s | 72, 77 s; as much CPU for `kswapd` (18 and 19 s, 16 without), and 85 s to take it away afterwards |

The game's own work is what is left: its loading thread unpacks its files (zlib-ng, half of its time at first) and makes its objects.

The menu button beside Beat Saber, pages at rest [M]: the menu is there after 0.88 to 1.63 s the first time and 0.49 to 0.52 s the second (0.57 and 0.18 s when they go on), the page answers within 0.29 s, the power menu's link wakes them after 0.16 to 0.21 s
(three times out of three), and they stand still again 9 to 14 s after the menu is closed. At the game's end they go on at once.

**The graphics process of Steam's pages ends meanwhile, once.** It stood still with 130 to 180 MB of graphics memory, which nothing swaps out. With less than 600 MB available, 20 s into the pause, `q1-memguard`
ends that one process; Steam's browser starts another (0.3 s) as soon as it goes on. Beside a program that only looks like a game 1551 MB available became 1723. In Aperture Hand Lab the menu came after 1.3 s then
and its first page after 3.1, and after 0.5 to 0.8 and 0.7 to 1.0 s the next two times. Only the first graphics process in the browser's life: Steam counts their starts, and at the third it ends all of its
pages, about ten seconds after the menu was wanted ("Triggering shutdown due to GPU process restarts" in `steamwebhelper.log`). A version that ended one every 11 minutes did that three times in two hours before it
was seen: the menu was gone for a minute, and Steam did not take "close the game". Three pauses in a row with this rule: one ended, the browser the same throughout.

**The power button did nothing at first** (2026-12-28, found in review). `quest1-powerbutton` hands Steam `steam://shortpowerpress` and `steam://longpowerpress`, and it is Steam's page that puts the headset to sleep and
shows the power menu. The automatic sleep takes the same way, so a headset taken off during a game would have stayed awake until its battery was empty. Not tried on a headset yet, with the fix either: a short press, a
long one, and the headset taken off, beside a PC game. If the power menu does not count as the dashboard, it stands still too after 15 s.

**While they stand still q1-memguard looks as often as ever.** Any file made or removed in `/run/user/1000` ended its wait early, so that the storage faults of its last looks were taken over less than 3 s, and one burst could
look like a thrash, which ends a game (2026-12-28, found in review, never seen).

**The whole of it from one build, in the system** (2026-12-28, installed as an update, panels lit, nobody wearing it, beside a program of 700 MB that only looks like a game): the pages stop 16 s after the dashboard is closed, three times out of three; the menu button shows it
after 0.65 and 0.49 s, the page answers within 0.08 s; the link of the power menu wakes them and shows the dashboard after 0.14 s; they go on 0.9 s after the game's end. 902 MB were available before the pages stopped, 1182 after. `q1-hangwatch` has 2.7 MB locked.

**Not checked**: more than an hour of it (Steam's client counts messages that a page does not take, and starts the web pages anew at the fifth that fails; it did not in 9 minutes), and what these pages draw over a game
with the dashboard hidden, which cannot come meanwhile: a notification of Steam's. (The bar of the volume and SteamVR's panels: next.)

**What these pages draw over a game** (worn, 2026-12-29: SteamVR's "Next up" stayed over Pistol Whip until the menu was opened and closed, and neither the volume's bar nor the lenses' distance showed). A page that stands still
draws nothing, and does not take away what it drew. Who draws what [read in `systemui.js` of 2.19.3 and in its log]:

| | drawn by | what lets it go on now |
| --- | --- | --- |
| "Next up", from a game's launch to its first picture | SteamVR's page | the game's first picture after 2 s or more without one, seen by the layer in vrcompositor (a hitch wakes nothing) |
| the lenses' distance | SteamVR's page | the driver, as the slider moves |
| the bar of the volume | Steam's page | the buttons' service, at the press |

The first two let SteamVR's page alone go on, for 6 s (`menuhold_wake_panel()`): Steam's, three times its size, stays asleep. `q1-memguard` does it as it does the menu button's wake, by a file it waits for.

**Six seconds were too short** (worn, the same day, Gorilla Tag: "Next up" stayed, and the volume's bar came late and stayed long). By q1-memguard's log SteamVR's page was stopped at 12:51:01 as the game loaded, and woken at 12:51:11 by its first
picture with 5 to 12 MB of it left in memory and 148 to 337 MB available. It was stopped again 6 s later, and went on at 12:51:52, as both pages were woken. Now:

- SteamVR's page does not stand still before the game's first picture (`menuhold_pictured()`, 90 s at most, for a game that has none); Steam's does, as before;
- a page woken for a panel, or for the volume, is not stopped while its processes still have 100 major faults a second or more (`menuhold_busy()`): 30 s at most for SteamVR's alone, 45 for both.

**Only while the game loads, since the same day.** These pages draw everything that Steam and SteamVR show over a game: a low battery's notification, the sign that somebody watches, the volume's bar, the lenses' distance and the
windows left floating in it. One process draws all windows of a UI, so none of them can go on by itself, and waking them for each had to be known beforehand. They now go on for good once the game has shown
its pictures steadily for 5 s, none of them for longer than 250 ms (`menuhold_plays()`, seen by the layer in vrcompositor), and 120 s after its start at the latest. All of the above holds until then.

Gorilla Tag, from its start, panels lit, nobody wearing it, one run each [M]:

| | they stand still throughout (before) | they never do | only while it loads |
| --- | --- | --- | --- |
| pictures a second after 80 s | 60.4 | 57.1 | 59.7 |
| available meanwhile | 177 to 314 MB | 321 to 439 MB | 280 to 444 MB from 30 s on |
| the pages' own CPU, once settled | none | some 30 % of a core | 23 to 26 % of a core |

They stood still from 15 to 27 s after the game's start. One run each is too few to tell 57 from 60. Not checked: the panels themselves, worn.


## 2026-12-27: a process for the sound service

Chromium runs its sound service as a program of its own. Beside what it does, that process holds 13 to 14 MB for itself, for 2 in use: its copy of what the loader writes into as it starts (9 MB of libcef.so's
tables of addresses). Steam's and SteamVR's web UIs have one each. Chromium can keep the service in the browser process (`AudioServiceOutOfProcess` off), and both do so now: Steam's through
`src/memtrim/quest1_fewprocs.h`, which puts it behind Steam's own list of features, SteamVR's in its start script (`device/holo-steamvr.sh`).

One round each, Steam started anew (SteamVR too for its own): a process of 16 MB fewer in Steam's web UI and one of 19 in SteamVR's; the popup as fast as before. Worn, the menus' sounds
were as before. Not the network service, which would be 15 MB more: with it in Steam's browser process every TLS handshake failed and no window of Steam's opened.


## 2026-12-27: SteamVR's full-screen picture that nobody draws into

With the direct scanout vrcompositor's three full-screen images are never drawn into nor read: the layer shows pictures of its own. They already shared one memory, 17.6 MB at 2880x1600, which no swap takes. That one now
gets no pages either: the kernel's rule for SteamVR's upload rings (`kernel/kgsl-lazy.patch`), asked for just before the allocation (`lazy_next`). In vrcompositor's start on the headset the GPU driver's
`page_alloc` was 389439488 before the allocation and after it. A kernel without the patch gives the pages as before.


## 2026-12-27: three GPU queues where one is used

ANGLE makes a queue for each of its three priorities, protected ones where the driver has protected memory. The Adreno driver takes 4 MB for each queue and 4.06 MB of secure memory for a protected one: 24.2 MB in
Steam's browser process and 24.2 in its GPU process, which no swap takes. No page of Steam's asks for another priority or for a protected context. The shim shows both web UIs one queue and no protected memory
(`src/vklayer-steamvr/quest1_onequeue.h`); ANGLE then puts all three priorities on that one.

By turns, as it was and with one queue, twice each: 56.5 MB of queues to 16.0, of these 24.4 secure to none, both times. The popup opened after 1372, 1143, 1602, 1070, 1049 and 2119 ms as it was, after 1148, 1153,
887, 1145, 1153 and 1131 with one queue: not slower. What Steam's GPU process holds besides moves by more than these 40 MB from round to round, so "available" does not show them.


## 2026-12-27: Steam's own start: 50 MB of zeros

Steam's client and its browser process talk through two rings of 25 MB in `/dev/shm`. The browser makes them and writes zeros over the whole of each, which are zeros already. After a quarter of an hour the messages
had used 0.2 and 0.7 MB of them. Such a write now gives the pages back instead (`MADV_REMOVE`, `src/memtrim/quest1_zerostream.h`).

Steam started anew for each, dashboard shown, no game, nobody wearing the headset, one round each (`tools/headset-dev/steamsize.py`), read 25 s after the popup was opened three times:

| | before | now |
| --- | ---: | ---: |
| Steam's browser process, its share of memory (Pss) | 178 MB | 119 MB |
| of that the rings | 50 MB | under 1 MB |
| Steam's bar after its start | 7.1 s | 8.0 s |
| its popup opened | 1404, 1105, 1209 ms | 1233, 1205, 786 ms |

Beside a game it brings nothing: the zeros had gone to zram by then, where they cost nothing.


## 2026-12-27: q1-hangwatch held 60 MB of locked memory again

It is a real-time program that must run when nothing can be read from storage, so it locks its memory. In Python that was 12 MB of the interpreter and 46 MB of glibc's `locale-archive`, mapped whole
at the start: 60.4 MB locked. It is a C program now (`src/hangwatch/`) that writes the same lines to the kernel's log: 3.5 MB locked, 56 MB more available (913 -> 969 MB), and 1.0 % of a core instead of
1.4 to 1.7, as it no longer opens the stat files of kernel threads that are not real time more than once a minute.

It restarts the headset when the storage is dead, as the Python script did (docs/kernel-security.md, 2026-12-28). That part of the C program has only run in its unit test; the numbers above are from before it.


## 2026-12-27: trimming the menus with no game, while less than 1500 MB is free

Tried and left out. With no game and the dashboard shown, the rule below held nearly always: this headset has about 1000 MB available when it does nothing, and what it compressed was the menus somebody was looking at. The same pages then went to zram and back.

The game hold still let the menus grow again once no game was running and the dashboard stayed shown. After the Steam browser had been restarted, idle memory with the dashboard shown sat near 1039 MB, Steam's web UI at 369 MB PSS and SteamVR's at 173 MB. The old rule without a game waited until the dashboard had been hidden for 30 s and less than 300 MB was free, and then took 32 MB a step.

The trial kept both web UIs trimmed whenever less than 1500 MB was available, dashboard shown or not, and with no game. The keep values without a game were unchanged: 300 MB for Steam's web UI, 200 MB for SteamVR's. A stream kept the old rule. The 30 s wait and the 300 MB threshold did not apply. One writer reclaimed. Gamebrake still saw only a real game's ask.

One boot, kernel 4.4.302-monterey-proteus, dashboard shown, no game, no `vrlink`, brightness left at 17.3. The new binary was installed and only `q1-memguard` was restarted.

MemAvailable and PSS below are the kB figures divided by 1024, the same megabyte `q1-memguard` logs. Cgroup sizes are bytes divided by 1024².

| | before | 8 s after the restart | 15 s later |
| --- | ---: | ---: | ---: |
| Available, MB | 1039 | 1057 | 1056 |
| Steam web cgroup, MB | 366 | 300 | 300 |
| SteamVR web cgroup, MB | 158 | 158 | 158 |
| Steam web PSS, MB | 369 | 342 | 341 |
| SteamVR web PSS, MB | 173 | 173 | 173 |

Steam's web cgroup went from 366 MB to the 300 MB it keeps. The first log line of the new binary said the trim started at 368 MB and 1035 MB available. SteamVR's web UI was already under 200 MB, so it gave nothing. Available rose by about 18 MB. The pages that left the cgroup did not all become available memory. While the cgroup sat on the 300 MB line, the log alternated between trimmed and not trimmed every few seconds; `memory.high` was `max` between those steps.

The bar's quick settings were then opened three times (`popuplat.py 796 3`). The popup was drawn in 1438 ms, then 769 ms, then 609 ms. Closing it took 203, 117 and 132 ms. Available was 1048 MB afterward, Steam's web cgroup 301 MB, brightness still 17.3. An untrimmed opening was not timed on this boot before the change. The earlier hidden-dashboard trim had opened the same popup in 340-590 ms.

Not tried: a stream, a game started from this idle state, or the menus worn.


## 2026-12-27: the menus stay small while a Steam game still wants the memory

The rule of 2026-12-25 trimmed the web UIs once as a game started, then only while the dashboard was hidden. Reckless Gravity (15520) left the dashboard shown. On this boot the start step ran, both limits were released within 3 s, and Steam's web UI read back to about 340 MB and SteamVR's to about 150 MB while the game's own buffer was still growing. At `main.exe` 658 MB the headset had 450 MB available; a later sample of the same load reached 417 MB.

`webtrim_trim_now` now keeps that trim while a game wants memory and the dashboard has stayed shown since that game started, and MemAvailable is under 1500 MB. Hidden and then shown again, the player asked for the menus, and the game trim stops. The keep values are unchanged: 150 MB for Steam's web UI, 60 MB for SteamVR's. After each reclaim `memory.high` still goes back to `max`, so the next second trims again if the menus have read pages back.

One boot, kernel 4.4.302-monterey-proteus of 14:47, the new `q1-memguard`, dashboard shown the whole time, brightness left at 17.3. The menus had not fully returned after the first run of the new binary: idle Steam web 206 MB PSS and SteamVR web 127 MB, against about 330 MB and 150 MB before the earlier run. Reckless was stopped by PID once `main.exe` passed 720 MB. PSS below is the sum of each helper; MemAvailable is from `/proc/meminfo`.

| | earlier, menus read back | menus held |
| --- | ---: | ---: |
| Available at the start, MB | 1320 | 1426 |
| Steam web / SteamVR web while the game grew, MB | 319–376 / 146–151 | 146–198 / 99–108 |
| `main.exe` 641 MB, available, MB | — | 560 |
| `main.exe` 658 MB, available, MB | 450 | — |
| `main.exe` 722 MB, available, MB | — | 470 |
| later sample, `main.exe` about 725 MB, available, MB | 417 | — |

The menus stayed down with the dashboard shown. Near `main.exe` 650 MB, available was 560 MB against 450 MB before; at `main.exe` 722 MB it was 470 MB, against 417 MB in the later sample of about that size. The game's own buffer still took the rest: available fell from 1426 MB to 470 MB. The first opening of a menu after the game was not timed. Right after the stop the web UIs were at 200 MB and 121 MB, and a minute later they had not returned to the idle size.

Not tried: a game that hides the dashboard, Encore's own `encore-wants-mb`, or the menus worn.


## 2026-12-26: the room view behind a stream at 104 Hz

Issue #207. The simulated stream with the PC's key colour, so that the room is seen all around it, the recorded head, two controllers, nobody wearing it, 8 s a scene. With the **menu closed** the GPU was full: Monado's warp took 5.9 to 6.7 ms of the 9.6 that a frame has, the stream's copy 3.3, and vrcompositor made 5 to 10
frames a second [M]. A stream without the key, behind which no room shows: 3.1 and 2.2.

**The shader held too much at once.** With the key taken out as the picture is copied, a pixel is the picture over the room under the overlays. `quest1_compose_spv.h` asked at each pixel which of them shows, to spare reads and the colour work; but what the largest of its branches holds is kept for every pixel, and the Adreno then runs few of them side by
side. A variant without questions (`PLAIN`) reads each once and blends in linear light, with polynomials in the place of the powers: 0.9 of a step of 255 off at the most, by a simulation in half floats. `test_key_shaders.c` renders it on a software device beside the composition worked out step by step: as meant in all 80 cases.
It is used when no colour work is asked for and the room is behind both eyes.

| Menu closed, room view | The stream's pictures a second | Monado's warp, ms | vrcompositor | GPU busy |
| --- | --- | --- | --- | --- |
| before, two runs | 87.6, 97.7 | 6.4, 6.0 | 7.4, 9.5 | 99, 100 % |
| the short way, seven runs | 100.6, 98.8, 97.1, 100.8, 99.8; 83.4, 82.8 | 4.0 to 4.1; 6.4, 6.7 | 34.6 to 51.9; 5.5, 4.7 | 83 to 89; 100 % |

Two of its runs stayed as before, not explained: they were the first two after another restart of the bench, with Steam's page still being drawn. **With the menu open nothing changed**: 72 to 85 pictures a second, 6.2 to 7.0 ms, vrcompositor at 5 to 10. There, half of the panels' cells have something of the overlays in them and need nine reads a pixel.

**Tried and left out**: the same for the panel read from its own texture (`quest1_page_spv.h`), the polynomials alone in the old way, and in the stream's copy (`nv12_key.frag`). None gave a gain, and the last put colours up to 22 steps off at the key's edges, which the test caught.

## 2026-12-27: Pistol Whip beside Steam

Pistol Whip needs 1.2 GB of GPU memory, which is never swapped, and 1.5 GB of its own (issue #211). It was ended as it loaded, each time. It now loads and runs at 71 to 72 pictures a second with Steam and its menus there and 300 to 360 MB available, in four runs of five on the final set-up and the trials next to it [M]; in the fifth it was still loading when the bench ended it after 95 s. Nobody was wearing the headset. **It takes long**: 60 to 100 s of black after the game's logo. Steam's menu opens over it in 4 s, the game then at 40 to 45 pictures a second.

What was in the way, in the order found:

1. **A hidden page of SteamVR's**, 240 MB: the next section.
2. **224 MB that nearly nobody may use.** With the game stuck, 215 MB were free and the kernel went on reclaiming, 77,000 pages a second. They were CMA: memory that a driver can ask for in one piece. Meta's kernel lends it to fresh anonymous pages only (`__GFP_CMA`), not to one that comes back from swap; the GPU's and zram's own memory cannot be there at all. Once the game's pages had been through zram, those regions stood empty and all that was reclaimed fell into them. 156 of the 224 MB are for protected video, which nothing uses here: `kernel/cma-for-everyone.patch` takes that region and its ION heap out of the device tree, and lets a page read back from swap go to the other 68. The game's textures were then loaded in 20 s, 60 before. This is for every game, stream and app, not this one only.
3. **Our own guard.** `q1-memguard` held Steam's hidden pages to 150 MB each second, for as long as a game ran, and the game to 300 while less than 320 MB were available. Both read their own program back from storage all the time, 100 MB a second in all, 40 % of it `libcef.so`. The pages keep 240 MB now (SteamVR's 110, it was 60), and a game is held back under 110 MB only.
4. **What a game that needs nearly everything asks of the kernel** (`quest1-gameswap`, `device/holo-perf.sh`). When a game runs and less than 300 MB are available the guard turns three things, and puts them back when no game runs:
   - the coldest pages go to a 1 GB swap file that is made for it, before zram: zram held 780 MB of the memory itself. With all of it on storage the game crawled (0.2 pictures a second), and with half of it too;
   - `vm.extra_free_kbytes` from 96 MB to 8: 70 MB are kept free, not 160;
   - storage reads 16 KiB ahead, not 128: a page of a program that was read back brought 31 others, and threw out as many.

   With the file alone the game was ended (60 MB available); without the file too (118 MB, 3034 storage faults a second).

Pages read into the file cache in 3 s of loading: 79,000 before the third and fourth point, 3,155 after them [M].

**The guard's limits while it is so** (`GUARD_LIMITS`): 2300 to 5200 storage faults a second for a minute is what this loading looks like, and was taken for the headset about to freeze. The freezes that those limits came from had two causes that are gone: the kernel's (`kernfs-notify-atomic.patch`), and the second point above. A game that gets nowhere still ends, after a minute.

**Other games**, one run each: Gorilla Tag 48 to 62 pictures a second beside Steam (24 to 31 before), 282 MB the least; Beat Saber 71 to 72, Hand Physics Lab 43 to 45, Phantom 71 to 72, Space Slurpies 28 to 30, as before. Hand Physics Lab and Space Slurpies come under 300 MB as they load, so the kernel is set for them too [M].

Not measured: how much each start writes to the storage beyond the file's 1 GB, and the time to the first menu after such a game.

**One such game after another** (worn, 2026-12-29: Gorilla Tag, started 4 s after another game, was ended by the guard after 115 s, while it loaded its 10,100 cosmetics; started alone it lives). As the first game ended, `quest1-gameswap off` emptied the 1 GB swap file, and read all of it back beside
the second one for most of a minute; the kernel was set for a game that needs nearly everything only 46 s after its start. The end waits for 20 s without a game now (`SHORT_END_AFTER_S`), and a game that starts meanwhile stops it (`short_next`, `q1_webtrim.h`). Pistol Whip, then Gorilla Tag 4 s later, for 135 s:
107 MB available at the least, 53 before [M, one run each; both lived on the bench].

## 2026-12-27: a page nobody had opened, 240 MB

With two controllers on, 239 MB less were available than without (901 -> 663 MB) [M]. SteamVR had a second web process, `vrwebhelper_controllerbinding`: its page of controller bindings, never shown.
`vrwebhelper_main.txt` says who asked for it: "Spinning up controllerbinding because binding_load_failed was sent to bindingui/overlay", and `vrserver.txt` which one failed: "steam.client (quest1_hmd) has no configured binding", then the same for `oculus_touch`.

Steam's client declares an action manifest with one action, a vibration, and no binding for any device. SteamVR takes that for a failure and opens the page to tell; it stays as long as SteamVR runs. Three things were missing:

- **The headset had no input profile**, unlike the Steam Frame's (`frame_hmd`). With `Prop_InputProfilePath_String` and `quest1_hmd_profile.json` its `default_bindings` are read.
- **Steam had no binding for our controllers.** `quest1_*_steam_bindings.json`, one for each type, bind nothing: a binding that is there is enough.
- **The Touch controllers' defaults are SteamVR's own**, as for the menus and Steam Link VR (docs/controllers-native.md): the driver selects ours by the setting `steam.client/oculus_touch_250820_CurrentURL_steamvrinput`.

After it: 824 -> 833 MB as the controllers come, 374 MB of display buffers instead of 486, no second process [M]. `tests/test_input_profiles.py`. The Windows Mixed Reality controllers' files are written alike and were not tried.

## 2026-12-27: Steam's menus ended for a game, tried and taken out

Pistol Whip was ended 45 to 80 s after each start, Gorilla Tag and the Z-Race demo before their first picture (issue #211). Pistol Whip has 1.4 GB of textures, which belong to the GPU and are never swapped, and 1.3 GB beside them. Steam's and SteamVR's web UIs, trimmed to nothing, still held some 550 MB [M]:
the textures of their pages, most of them never shown, their code, and their pages in zram. For half a day `q1-memguard` ended their processes when such a game ran short. All three games then ran (Pistol Whip 71.8 pictures a second with 300 MB available, nobody wearing it).

**Worn the same day, it was no good**, and it is gone from the code:

- A press of the menu's button while the game loaded brought the UIs back, the memory ran out, and the game was ended: it looked like a crash, twice.
- It came in Hand Physics Lab too, which runs beside Steam.
- The menu took 20 to 30 s, and the cross that ended the game meanwhile did so when a controller passed over it.

**Steam and its menus stay beside every game.** The same evening Pistol Whip ran beside them (above).

**The file cache goes too as a game starts** (`WEBTRIM_DROP`). Each unit and each ssh session that has ended leaves a memory cgroup behind for as long as pages are charged to it, 594 of them after four hours of work on the headset, and what the kernel takes from a cgroup at first is a 4096th of each of its lists: nothing, for a list under 16 MB. So
530 MB of files that nobody read stayed, counted as available, and all that was needed came from the one large cgroup, the game's. Pistol Whip read 10,000 to 18,000 pages a second back from zram as it loaded with 520 MB "available", 300 to 4,000 without them. How much it brings on a headset that was just started is not measured.

**A game killed with Steam left its wish behind**: `encore-wants-mb` stayed, and the menus were pressed into zram as if a game ran, until the next one. The wish counts while the process that made it lives (`webtrim_wanted`).

## 2026-12-27: SteamVR's web UI was never trimmed again after it had ended once

When `vrwebhelper` ends (a crash, memory running out), `vrdashboard-run` ends the dashboard left without it and vrserver starts a new one, in its own cgroup, `quest1-steamvr.service`.
`q1-memguard` looked for it in `quest1-frame-dashboard.service` and `quest1-apps.service` only, so until SteamVR's next start it never trimmed that one. It looks in
`quest1-steamvr.service` too now (`also` in `src/memguard/q1_webtrim.h`), once a second, and moves it to its subgroup as it starts. That matters: what a process holds stays counted in the
cgroup where it took it, so moving one that had run for 100 s freed nothing.

Sopwith VR running, the dashboard hidden, `vrwebhelper` ended by hand before each, read 75 s later, in the order after, before, after, before:

| | before | after |
| --- | ---: | ---: |
| Available, MB | 570, 598 | 662, 655 |
| `vrwebhelper` in memory / in zram, MB (Pss) | 284 / 0, 296 / 0 | 205 / 47, 172 / 98 |

So 57 to 92 MB more between neighbouring runs, and only once `vrwebhelper` has ended and come back: one that never ended is trimmed as before.

The menu opened over the game 0.3 s after it was asked for and was drawn whole, with the service as it is now.

**Tried and left out**, for more memory in a game:

- **Ending `vrwebhelper` as a game starts**, for it to come back smaller: it does not grow (326 to 355 MB over 10 minutes of a game), and 45 s later no more was available than before.
- **Stopping the new one (SIGSTOP) until the menu is wanted**: 197 to 270 MB more, but the menu did not open within 10 s of being asked for, and was drawn 6 to 8 s after the process went on.

## 2026-12-25 (night): a game gets the menus' memory as it starts

`q1-memguard` already made room for Encore's games (`encore-wants-mb`), 32 MB a second and only once the dashboard was hidden. SteamVR hides it at the game's first picture, and by then the game
has loaded: the menus were compressed while it already drew. Games that Steam starts asked for nothing. Now (`src/memguard/q1_webtrim.h`):

- **As the game starts**, seen or not, one step takes all that is missing up to 1500 MB available (1200 before). After it the old rule holds: nothing while the dashboard is shown.
- **Three writers** share that step, 32 MB at a time, and look at the usage before each. In one large write each they went far past it: Steam's pages 700 MB to 4, instead of the 300 they kept.
- **The menus keep less while a game runs** (`game_keep_mb`): Steam's 150 MB instead of 300, SteamVR's 60 instead of 200. Without a game nothing changes.
- **A game that Steam starts** counts too: a process of `steam.service` with `SteamLaunch AppId=N`. Not SteamVR, Steam Link, a stream or Encore's window.

QuakeQuest in its first level (`+map e1m1`), panels on at low brightness, nobody wearing it, one boot, Steam's limits (`RLIMIT_RTPRIO` 40), the menus read back before each run. Measured in two steps, each after one run to warm up and in
the order before, after, after, before, before, after. **First the step at the start**, still with 1200 MB and the old 300 and 200, 820 to 860 MB available at each start:

| | before | after |
| --- | ---: | ---: |
| Available at the first frame, MB | 436, 403, 416 | 595, 552, 568 |
| Least available, MB | 401, 356, 354 | 466, 419, 384 |
| Both menus together under 560 MB, s after the start | 17.2, 17.4, 16.7 | 3.6, 4.4, 4.4 |
| Longest frame while it starts, ms | 1398, 1155, 1303 | 715, 616, 790 |
| First frame, s after the start | 13.3, 12.5, 12.4 | 15.6, 12.4, 13.0 |

**Then 1500 MB, and 150 and 60 kept**, against the step above; 550 to 600 MB available at each start, so not to be compared with the first table. After each game the bar's quick settings were opened three times (`popuplat.py 796 3`):

| | 1200, 300 and 200 | 1500, 150 and 60 |
| --- | ---: | ---: |
| Available at the first frame, MB | 370, 385, 446 | 581, 591, 553 |
| Least available, MB | 355, 336, 328 | 431, 438, 420 |
| Longest frame while it starts, ms | 954, 704, 641 | 673, 663, 732 |
| Read back from swap while playing, MB/s | 0.7, 0.7, 0.7 | 0.9, 2.1, 0.5 |
| Quick settings, first opening after the game, ms | 1186, 1216, 897 | 1332, 1407, 1219 |
| ... second and third, ms | 426 to 636 | 450 to 750 |

So a game starts with more room and a shorter hitch; it does not start sooner, and it runs no faster (71.7 to 72.0 frames a second in all of them). The price is the first opening of a menu after a game, about 0.2 s later.

**A game that Steam starts**: The WereCleaner (2795000, Windows, Unity) from Steam's library, by Proton 11.0 (ARM64), the dashboard shown all along. One run to warm up, then before, after, after, before, before, after:

| | before | after |
| --- | ---: | ---: |
| Available when it was launched, MB | 778, 733, 786 | 774, 831, 766 |
| Both menus together under 560 MB, s after Steam's launch process | 84, 70, 65 | 2.4, 2.2, 2.4 |
| Available 10 to 55 s after it, mean, MB | 700, 686, 687 | 960, 1041, 1089 |
| Least available in the first minute, MB | 578, 583, 592 | 716, 774, 782 |
| Read back from swap in that time, MB | 11, 3, 5 | 248, 327, 155 |

The menus read that much back because they were still in view. **The game does not play here**: it draws nothing and ends by itself, 70 to 79 s after the launch before and 57 to 59 after; in one longer run it stood still at 54 MB instead. Why is not
known. A stand-in with Steam Link's number: nothing is trimmed.

**How far this goes.** By hand, no game: 1018 MB available, 1373 with the web UIs at 110 and 50 MB, 1437 with the Steam client at 45 MB too. What is left is no menu's cold memory: 445 MB of ION and 413 MB of KGSL buffers. The client is not
in this change: the games that Steam starts run in its cgroup.

The writers still pass their mark by up to 80 MB. In the second table 1500 MB came from a test build of memguard, not from `encore-run`. Not tried: a game from Steam's library that plays, a game that needs more than QuakeQuest, the menus worn.


**Measured again with Beat Saber before it was merged** (2026-12-26, main and this change by turns on one boot, 72 Hz, panels lit, nobody wearing it, the menus' memory read back from swap before each start, three starts each after one to warm up):

| | main | with it |
| --- | ---: | ---: |
| Available at the start, MB | 639, 687, 696 | 682, 730, 687 |
| Least available in the first 52 s, MB | 319, 333, 324 | 342, 350, 348 |
| Longest frame while it starts, ms | 1233, 1263, 1435 | 1072, 1406, 1420 |
| Frames a second once in the menu | 71.6 to 72.0 | 71.4 to 72.0 |

Some 20 MB more at the lowest point, and no shorter hitch: this game takes 700 MB for itself, and its long frames are its own loading. Nothing got worse.


## 2026-12-25 (night): fewer frames made each of them dearer: the surroundings and a head that moves

Without a stream, 104 Hz, a recorded head that moves and two controllers that do (`accept.py alone`): 3 of 13 scenes held their rate. The GPU was full in all those that did not.

The surroundings of SteamVR's home are drawn every other frame, but into the frame itself while the head moves "too fast" (the section on it below). That was counted from one frame to the next. When frames came late each held more
of the movement, so more of them had the surroundings drawn into them, 4 ms each, and fewer came still. Share of the frames that have them, from the recorded head and the rules (a calculation):

| Head above the floor | Counted | 104 fps | 85 | 70 | 55 |
| --- | --- | ---: | ---: | ---: | ---: |
| 1.2 m, sitting | by frame, until now | 6 % | 11 % | 19 % | 29 % |
| | by time, now | 6 % | 6 % | 5 % | 5 % |
| 1.65 m, standing | by frame, until now | 3 % | 7 % | 14 % | 23 % |
| | by time, now | 3 % | 3 % | 3 % | 3 % |

**Now** the movement counts in one of the panels' periods, whatever the rate of the frames (`qbd_every`, `qbd_pace` in `quest1_backdrop.h`). At the full rate nothing changes: the floor lies off by 1.5 pixels at most, as before. When frames come
late it may be that much for each period one of them took.

**The play area's walls** go with the surroundings too: they stand still in the room as those do, and as something "over" them they could cover all of an eye, which put the surroundings back into the frame. No gain of it by itself was shown.

Measured on the headset at 104 Hz with the head at 1.2 m (sitting), without a stream: installed, new, new, installed, 8 s a scene, each scene from the same second of the recorded head, SteamVR and Steam started anew before each
turn, nobody wearing it. This is the code as it is, 1.5 pixels, with Monado unchanged:

| New frames a second: mean (least of 2 s) | Before, 1 | Before, 2 | Now, 1 | Now, 2 |
| --- | ---: | ---: | ---: | ---: |
| Menu closed | 103.7 (103.4) | 103.8 (103.7) | 103.7 (103.7) | 103.7 (103.7) |
| Steam's page, still | 101.0 (97.6) | 102.7 (101.7) | 102.6 (100.3) | 103.0 (101.7) |
| Steam's page, used | 99.6 (94.8) | 101.9 (98.8) | 101.6 (96.2) | 101.5 (97.3) |
| ... again | 99.4 (82.7) | 88.2 (76.8) | 100.4 (88.8) | 98.3 (80.8) |
| SteamVR's settings, scrolled | 79.3 (73.4) | 77.8 (73.4) | **88.3 (83.8)** | **83.0 (78.8)** |
| ... again | 79.7 (73.3) | 74.7 (63.4) | **87.3 (81.8)** | **84.3 (77.3)** |

SteamVR's settings gain 8 frames a second on average, and none of the four runs with the change is below one without it. Steam's page in use is 97 before and 100 now, but its runs overlap: no loss, and a gain that is not shown. **The settings are
still far under the rate**, and Steam's page in use falls to 81 in its worst 2 s.

An earlier bench of the evening gave more (settings 86.5 and 94.9): its layer allowed 3 pixels and read opaque panels in Monado, and its head was 0.6 m above the floor, where the floor moves twice as fast. It is not the code here.

Scenes measured each from another part of the recording gave 86 to 92 for the same layer: a comparison starts each of them at the same second.

**Tried, not kept: the desktop's panel read by Monado.** It is opaque and said nothing of its alpha, so the layer drew it itself. With it left to Monado: 95, 84 and 80 frames a second for 89, 92 and 86. No gain shown.

## 2026-12-25 (night): the walls over a stream cost their pixels, not their pass

With the room view and Steam's page, the stream's copy has the play area's walls drawn over it in 0.4 to 1.65 ms of GPU, 104 times a second, on the ring that Monado's warp needs.
The guess was that the pass loads and stores the whole picture, 1024x4096, whatever the walls touch. A probe in the layer, by turns of 4.5 s over a simulated stream (`tools/headset-dev/streamsim.cpp`):

| The walls' pass | Windows of 1 s | GPU, ms |
| --- | ---: | ---: |
| As it is | 25 | 0.74 (0.40 to 1.24) |
| Begun and ended, nothing drawn | 5 | 0.00 |
| All meshes, each with one pixel at most | 5 | 0.06 |
| Over no more than what the walls touch | 10 | 0.52 (0.28 to 0.77); as it is, right beside: 0.41 to 0.88 |

So it is the pixels. SteamVR's lines are bands of some pixels in the middle of wider quads, and `walls.frag` throws the others away one by one.

**Tried, not kept: strips only as wide as the bands** (2026-12-26, branch perf/walls-strips), made in a vertex shader from the same meshes, one quad an instance; on a PC's software driver the picture was the same to 1 of 255, and a snapshot of the panels had the
walls. By turns of 4 s over a simulated stream they gained nothing that shows: 0.82 ms with strips and 0.78 with whole quads while 59 meshes were in view, 1.00 and 1.13 with 78. A quad is 4 cm wide, 12 pixels at 2 m, and 6 to 7 of these are kept: what costs is the pixels that are drawn.

Found on the way, why the bands of 2026-12-16 drew nothing ([streaming.md](streaming.md), "The play area's bounds are SteamVR's again"): they took corners 0 and 1 of a quad for one end of a line. In SteamVR's meshes 0 and 2 are (276 of 276 in the largest, read on the headset),
so their shader divided by nothing.

## 2026-12-25 (evening): Steam's page at 1280x720

The owner, worn: Steam is too slow "above all while the headset does something else". Over a stream at 104 Hz with Steam's page in use the GPU is full: Monado's warp, the stream's copy
and the walls take 64 % of it, vrcompositor 13, Steam's pages get 17 to 20 (11 with the room view). They get it in holes of 0.5 to 2 ms: a page frame that needs 12 ms takes 85 to 90 until it is done.
So what a page frame costs decides how many there are.

**Steam draws the dashboard's page at 1920x1080**, 1280x720 CSS pixels at a scale of 1.5. Measured in Monado's warp, that is 1.95 to 2.1 texels for each pixel of the panels. Its scripts open the
window with creation flags, and one of them, `DisableDPIScale`, is what they use themselves for the friends' remote video. `q1-steamui-patch` adds it for this window: the same layout, 1.4 texels a
pixel. Until today the notes here said that it could not be changed, or that it would show.

The library moved at each of the page's own frames, as a thumbstick held does (`scrollTop` from `requestAnimationFrame`), 10 to 15 s a run, one boot, stream at 104 Hz over Wi-Fi, walls shown, recorded head, in this
order; a page frame is a batch of Steam's GPU process of 2 ms or more in kgsl's trace:

| | 720p | 720p | 1080p | 1080p | 720p |
| --- | ---: | ---: | ---: | ---: | ---: |
| Page's own frames a second | 15.9 | 15.2 | 9.7 | 10.1 | 15.7 |
| ... in the worst 5 s | 15.4 | 13.4 | 8.6 | 9.6 | 14.4 |
| GPU for one, ms | 6.3 | 6.4 | 12.6 | 12.4 | 6.3 |
| From its start to its end, ms | 31 | 30 | 90 | 85 | 26 |
| GPU busy | 94 % | 94 % | 99 % | 99 % | 93 % |

The stream's pictures: 101 to 104 a second in all. vrcompositor's own frames (controllers, laser): 35 in all, by its rule for a full GPU; this changes nothing for them.

**Turns of the wheel say nothing of this**: `accept.py`'s and `pages.py`'s wait for the page's answer to each (40 to 100 ms), so 8 to 11 frames a second come out at either size.

Checked on the headset, nobody wearing it:
- **The pointer**: a test controller aimed at 43 places of the page, 2 to 95 % of its width and 1 to 89 % of its height, the head held still. The page's own mouse events are the same at both sizes: 0.9 and 1.1 CSS
  pixels apart on average, 8 and 5 at most (the aim moves between two reads). A trigger pull arrives where the laser is.
- **The text**: Monado's own output beside each other, still head: the library, the home and a game's page. The smallest text is as readable, its edges a little softer.
- The VR keyboard types into the page; the quick menu opens and closes; both are windows of their own and stay as they were.
- **The start**: the wrapper was there 7 to 9 s before the window opened at the three starts of Steam where both times were read, and 5.5 s before when the page of its scripts was loaded again. A service started after the window left it
  alone and said so. With a flag of another name (made up in the service) Steam opened its 1920x1080 page, and the journal had the line that says why.

**What holds the page back now**: at 16 frames a second the main thread of Steam's GPU process runs 50 % of the time and waits for a CPU another 36 %. CPU 7 for it too: 16.4 instead of 16.3, no gain. Open.

**Tried, not kept: the last pass of each page frame, whose picture nobody seems to read** (docs/steam-gpu.md, 2026-12-23), left out by the Vulkan shim. By turns, 12 s each: 5.6 and 5.5 ms of GPU a page frame
without, 5.2 and 5.5 with. No proven gain, and whether the pass was left out at all was not seen in the log.

**2026-12-26, worn: that flag broke the web pages in this window**, Meta's sign-in and Steam's own store: far too large, only their bottom left part to be seen. Steam draws a web page inside its
window (a BrowserView) at 1.5 whatever the window's scale (read in steamwebhelper: a VR view's scale is a constant unless its own flag says otherwise, and nothing gives a view that flag), and copies it as if it had the
window's. Smaller bounds made it worse: the copy then took rows of 853 pixels from a picture of 1280. The flag and its wrapper are gone. Steam has an option for all of it, `-disablehighdpi` ("disables high-DPI
support in CEF"): every window and view has a scale of 1. SteamVR sizes the bar, the menus and the keyboard by their pixels, with one number for all (`m_fVRGamepadUI_MetersPerPixel`, 0.167 m for the
bar's 120 rows); they came out a third smaller, and `holo-steamvr.sh` makes that number 0.167 m for 80. Read on the headset with it: 1280x720 as vrcompositor gets the page's texture. SteamVR's guided tour gives a few
offsets in those pixels: its hints stand up to half as far again from what they point at.

Until then, still at a scale of 1.5: the bar (1200x80 CSS pixels), its popups (300x1024), the frame's menu (300x800), the notifications (340x80), the keyboard (854x279), the footer (600x40), tooltips (400x40), the volume (250x100).
In texels, all of them together 2.4 times the page's at 1280x720; the bar and the frame's menu, which are open beside it, 0.8. What they cost the GPU was not measured: they are
drawn when they change.

## 2026-12-25 (evening): the controllers and their laser at the panels' rate over a stream

**Worn, 13:09 to 13:39, on a system whose bench said "104 holds".** The owner saw stutter as soon as a menu was open over a stream, more so with the room view or the spectator. They
had no counter and went by how smoothly the controllers moved. The logs agree: at 90 Hz the stream's pictures held 89 a second and vrcompositor made 30, one frame every three
vblanks, rendered 15 to 57 ms after its present. The stream's pictures, Steam's page and the walls go to Monado by themselves; what was left in vrcompositor's frames is what somebody in a menu
moves and looks at: the controllers, the laser and its dot. `accept.py` printed that rate and did not judge it.

**Why trimming alone does not do it.** The GPU's trace with Steam's page in use at 104 Hz (100 % busy): Monado's warp 42 % of it, the stream's copy with its walls 23, Steam 17 to 20, vrcompositor 13.
That is 135 ms a second for 34.6 frames, 3.9 ms each; 104 of them would take 400, and some 150 were left to share with Steam. With the room view the warp alone is 50 %.
(Looked for in the same traces and not there: `kernel/kgsl-starve.patch` taking 6 ms from vrcompositor. Lower rings ran inside its jobs for 12, 3 and 0 ms of three traced seconds, 2.8 ms at most.)

**Now the layer draws them itself, at each vsync, with the newest pose** (`src/vklayer-steamvr/quest1_ctrls.c` says when, `quest1_ctrls_draw.c` how, `quest1_ctrls_fit.h` where):

1. vrcompositor's draws of them are noted as it records them, and left out of the eyes. The controllers' models are known by their texture's mip bias, which SteamVR gives to nothing else; the
   laser is one of these, a cylinder as long as the way to the panel; its dot is the small quad that lies where the laser ends.
2. driver_quest1 writes each pose it gives SteamVR into a page of shared memory, and each frame's head pose (`src/steamvr-quest1/quest1_ctrl_pose.h`). From these the layer works out where a part
   sits in the hand: exactly while the hand is still, and it keeps the frame that knew it best. The poses are now made just before they are looked at: 90 a second, by a clock of their own, had
   left one picture in eight of 104 without a new one.
3. A thread draws the parts before each of Monado's ticks, for the moment the panels will show them, with the same meshes, textures and size of the eyes. The laser is as long as it is from there, and the
   dot is where it ends. Only the squares they cover are cleared, drawn and blended. Nothing is drawn when none is in view.
4. Monado puts that picture over everything else in the warp's own pass (`quest1_ctrls.h`), turned from the head it was drawn for, and into the spectator's.

vrcompositor draws them as before whenever something is not as known (another shader, no pose, an older Monado), and when a panel lies in front of a controller: a picture over the whole
frame cannot be hidden by it. Tracked hands are an overlay of ours and stay in vrcompositor's frames.

**Measured over a real stream** (2026-12-26, Wi-Fi, 104 Hz, walls shown, the recorded head, two hands that move, Steam's page used, 15 s a window, the layer's and vrcompositor's by turns in one stream, nobody wearing it):

| | The stream, mean (least of 2 s) | The controllers, mean (worst 5 s) |
| --- | ---: | ---: |
| The layer's | 102.7 (101.3), 102.2 (99.3), 102.0 (95.8) | **101.8 (98.4), 103.4 (103.2), 102.0 (100.1)** |
| vrcompositor's | 102.8 (101.7), 103.7 (103.2), 103.0 (102.2) | 35.3 (34.6), 52.3 (51.7), 34.6 (34.6) |
| The layer's, room view | 95.1 (93.1), 95.8 (91.8) | 25.4 (24.4), 25.6 (24.7) |
| vrcompositor's, room view | 98.0 (90.8), 96.0 (94.8) | 28.9 (25.4), 26.5 (25.6) |

So a menu over a stream has them at the panels' rate, for 0.9 of the stream's 103 pictures. **With the room view they gain nothing**: the GPU is full there, the layer finds no room for them and gives them back, and its looking for some
costs a picture a second or two. Over a simulated stream the same: 83 with, 82 without, three turns each.

## 2026-12-25 (noon): SteamVR's settings scrolled over a stream at 104 Hz

The one kind of scene that `accept.py` still failed: 98 to 99.5 pictures a second with the dashboard, 90 to 95 with the room view, with or without a spectator, and 50 to 750
late commits in 9 s. Four causes, in the order found, each from the GPU's own trace (kgsl) or Monado's "late commit" lines, on one boot and by turns.

**1. The panel went back and forth between vrcompositor and Monado.** One turn of the wheel: Monado's warp 3.2 ms, 5.4 for a little more than 0.1 s, 3.2 again, 16 times
of 16. A big panel is left out of vrcompositor's eyes and read by Monado (`quest1_pagecut.c`), which has to know the texture of the draw by its descriptor set. The sets were in
a table of 1024 places, one a set. The set of a panel that stands still is written once, and any other that fell on its place took it: the settings were vrcompositor's again until their next
picture. It costs 2 ms of warp or 4 to 10 of vrcompositor's jobs, and the panel's text changed its sharpness each time. The table grows now (`struct q1_sizes`).

**2. Read by Monado, the page's full size is twice what the panels show.** 1860x2048 texels, not compressed, 2.05 for each pixel: three reads a pixel that lie apart in memory, in
the one job that has a deadline. vrcompositor makes the half size of each of these pictures anyway, in the same memory. The warp reads that one when there are 1.72 texels a pixel or more
(back at 1.6): 6.6 -> 5.6 ms at rest with the room view, 5.4 -> 4.5 without.

It is also the closer picture. Bilinear reads at 2 texels a pixel leave texels out: thin strokes flicker as the head moves. Simulated against the same text
filtered as it should be (error of 255, and sharpness, 1 = the ideal's):

| Texels a pixel | Full size | Half size | As vrcompositor draws it |
| --- | --- | --- | --- |
| 1.5 | 9.3, 1.17 | 13.2, 0.80 | |
| 1.87 | 12.9, 1.21 | 11.0, 0.85 | 26.2, 0.46 |
| 2.4 | 17.6 | 9.1, 0.93 | |

**Only when the half size holds the same picture** (`quest1_page_ring.h`). Steam's page has as many texels, 1.95 to 2.1 a pixel, but it is one texture that Steam draws into again and again without a word to
vrcompositor: no level was made in 500 passes while the library scrolled. The half size would be an old picture. SteamVR's own pages have two textures in
turn, each with its levels made before it is shown; the layer counts that and says so with each frame (`q1d_page::levels`).

**3. The half size was one draw of 2.6 to 4 ms, and the GPU cannot be taken from a draw.** Monado's warps that came at the start of such a batch began 1.9 to 4 ms after they were
asked for. It is drawn in eight strips now, a render pass each (`quest1_strips.h`): nothing of vrcompositor's holds a warp for more than 1.7 ms any more.

**4. With the GPU full, a period is too short for the warps that take the longest.** At 104 Hz the tick comes right after a vsync and the commit has to be there before the next: 9.6 ms for a
mesh (0.9), the wait for the GPU (0.3 to 1.5) and the warp (5.3). Now and then the mesh takes 2 ms, or all of them are long at once, and the commit is 0.1 to 1 ms late. That one costs three: it
shows a vsync late, the next commit waits for it in the kernel, and the tick after has nothing to do. So after a commit that took all but 1.3 ms of the period the ticks come 1 ms *before* the
vsync, for 2 s after the last such one (`q1_tick_early`): a warp then has 10.6 ms. The head's pose is 1.3 ms older meanwhile; with nothing close to its limit all is as before.

Room view, settings scrolled, 6 s each, one boot, in this order:

| | Pictures a second | Late | Warp, ms |
| --- | ---: | ---: | ---: |
| before | 88.0 | 366 | 6.96 |
| all four | 103.0 | 0 | 5.28 |
| without the early ticks | 99.8 | 25 | 5.25 |
| all four | 102.0 | 0 | 5.35 |
| before | 90.6 | 541 | 6.64 |

`accept.py`'s four scenes, 9 s each, two runs of the final builds (Linux 4.4.302, 31 % of battery). Before: two runs of the same day; the second may have had a spectator in all of its scenes (below):

| Settings scrolled | Before: stream's pictures a second | Late | Now | Late | Warp now, ms | vrcompositor now, frames a second | Spectator now |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Dashboard | 99.5, 98.2 | 55, 91 | 103.2, (103.7: the page stood still) | 0, 0 | 4.1 | 34.6 | |
| Room view | 90.2, 93.3 | 751, 497 | 101.6, 99.7 | 0, 64 | 5.4, 5.6 | 33, 30 | |
| Dashboard, spectator | 91.7, 95.7 | | 103.0, 103.4 | 0, 0 | 3.9, 4.0 | 34.5 | 34.3, 34.2 |
| Room view, spectator | 91.2, 91.4 | | 101.6 (the room view went off meanwhile), 94.7 | 41, 5 | 4.2, 5.5 | 32.5, 26.3 | -, 13.6 |

**The dashboard's two hold, the room view's two do not every time**: the GPU is full there, not only its deadlines missed. And the stream's pictures are not all that is seen: vrcompositor's own frames, with the
controllers and the laser in them, stay at 26 to 35 a second in all four, by its rule for a full GPU (`q1_load_frame`).

The other scenes without a spectator, 6 s, one run: menu closed 103.7, Steam used 103.3, the dashboard opened and closed 103.6, the room view alone 103.2; the room view with Steam used 100.8, under the limit of
101.6. "The PC's page" could not be set up. Not run: the same with a spectator.

Looked at in Monado's own output with the head held still by a replayed pose: the settings read at their full and at their half size cannot be told apart but for the smallest text, which is cleaner at half size; no seam
where the strips meet. Nobody has worn it.

**Dead ends.** The panel always drawn by vrcompositor ("drawpage"): 102.7 with the dashboard, but 94.3 with the room view, and text at half the sharpness. An opaque panel taken for one without
reading its alpha: 0.3 ms at most. The web page's own GPU work is 0.05 to 0.2 ms a vsync, and three CPUs of arithmetic beside it change nothing; memory traffic of 2 GB/s adds 0.4 to 0.5 ms to the warp.

**The bench left a spectator behind**: the test encoder, stopped by a signal, leaves its request, and Monado went on making the spectator's picture. Scenes said to be without one, in every
run after the first, had it. `accept.py` takes the request away now.

## 2026-12-25: a full GPU that made itself slower

Worn at 104 Hz, just after the numbers below: better than ever, and fragile. The dashboard in use over a stream fell to 35 to 50 frames a second, more so with Remote Play's
spectator, the room view with the dashboard was "2 fps", and the spectator showed Steam's blue for 5 to 10 s before its first picture. The bench had all scenes at 104.

**What the bench had missed.** Its scenes "tabs changed" called a command with names it does not know, so no page ever changed. During a stream the dashboard shows the PC's
Steam, not the headset's (`FrameStore`'s remote frame), so nothing of the headset's own page was seen either. There were no controllers, SteamVR's settings were never opened,
and vrcompositor's own rate and the spectator's were printed but not judged. The scenes now switch the dashboard's window as its bar does
(`Dashboard.switchToFrameInternal`), go from home to the library and back, scroll, move the pointer and open the quick settings through Steam's own page, and have two
controllers. The owner's numbers came out at once: vrcompositor at 34 to 45, the spectator at 12.

**What it was**, in the order found, from the GPU's own trace (kgsl's `adreno_cmdbatch_retired`, each job's time without what a higher ring took from it):

- **A job taken off the GPU for a higher ring's costs 0.5 ms more each time**, whatever its size and in both of the driver's render modes (the same job stopped 0, 1, 2 and 3
  times: 4.4, 4.9, 5.4, 5.9 ms). At 104 Hz Monado's warp and the stream's copy come 104 times a second, so everything below them pays.
- **The cameras' picture was two rings below** (`q1-ptprovider`): each of its 2.5 ms jobs was stopped 5 to 9 times. 11 pictures a second of the cameras' 25 with the menu closed, 5
  to 7 with the dashboard and a spectator: the "2 fps". On vrcompositor's ring now (`quest1_gpu_ring.h`): 25, for less GPU than the 11 took.
- **An image that did not come free in 60 ms sent the frame the long way** (`qs_reserve`): both eyes whole into vrcompositor's own images, the room view at full size in them, and
  a copy, 17 to 25 ms of GPU for the 4 of the frame before. The next frame waited for that, and went the same way: every other one, for as long as the dashboard was used. It
  is waited for now (250 ms), and a frame that still goes that way says so in the log.
- **The walls came back to vrcompositor when its frames were late** (more than 100 ms apart), which made them later still. They are given up after a frame without them, not
  after a late one (`q1w_known`).
- **The spectator's picture composed four pixels in one**, to have few of them: 1.4 ms with a picture under the overlays, but 4.5 with the room view, as the four copies of
  that shader leave the Adreno few registers to run pixels side by side with. Composed in RGB first, then made NV12: 0.8 and 1.1 ms (each scene timed on the headset with
  `test_spect_gpu.c`'s own scenes at full size). The room view behind a picture is now also blended as Monado's warp does it.
- **A render pass costs 0.05 ms with nothing in it.** The walls had twelve a picture (0.56 of their 0.92 ms), the stream's copy eight, both cut up so that the warp could come in
  between, on a ring where nothing does. One each.
- **SteamVR's settings let a little through everywhere**: over the room view each of their pixels had the whole work of the key, the room and the colours (`quest1_page_spv.h`, `BAKED`).
  Timed on the headset over a whole eye: 5.1 -> 2.8 ms, and 1.4 -> 1.1 for an opaque panel. The scene without a spectator: 92 -> 98.8 pictures a second.

**And when the GPU is full all the same**, vrcompositor gets every other vblank, or every third (`q1_load_frame`, `quest1_vblank_phase.h`), as long as its frames are not rendered within the time
they have. Its frames hold the panels' frames, the laser and the controllers; the stream's pictures and Steam's page are Monado's and keep the panels' rate. Without it, it began 104 a second,
finished 30 to 80, uneven and up to 95 ms old, and the spectator and the cameras went without.

| 104 Hz, two controllers, Steam in use | Stream, before | now | Spectator, before | now | vrcompositor, before | now |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Dashboard, spectator | 101.3 | 103.4 | 24 to 17 | 34.6 | 44.8 | 60.4 |
| Dashboard opened and closed, spectator | 101.5 | 103.0 | 23.7 | 34.2 | 60.9 | 45.0 |
| SteamVR's settings scrolled, spectator | 99.3 | 102.8 | 14 | 32.5 | 34.7 | 34.6 |
| Room view, menu closed, spectator | 103.2 | 103.4 | 24.4 | 33.7 | 52.1 | 34.6 |
| Room view, dashboard, spectator | 85 to 99 | 101.7 | 9 to 13 | 17.5 | 21 to 34 | 33.6 |
| Room view, SteamVR's settings, spectator | 92.4 | 95.5 | 11.5 | 15.6 | 24.1 | 31.4 |

**The bench did not really scroll the settings** (found later the same day): it opened the page that was there, 105 px longer than its window, and only sent the wheel down, so the
page stood still after a second. `accept.py` opens the longest page and goes up and down since, and fails when it did not move. Really scrolled, 9 s a scene, two runs: 99.5 and 98.2 pictures a
second, with the room view 90.2 and 93.3, with the spectator 91.7 and 95.7, with both 91.2 and 91.4. Not held; open.

Seven seconds a scene. The last two are not held: the GPU has 5.5 to 6.5 ms of warp there and 2.3 of the stream's copy in each 9.64 ms. The spectator's first picture and the
refresh rate that went missing: docs/streaming.md and docs/direct-scanout.md, the same day.

## 2026-12-24 (evening): SteamVR's settings: one copy of 4 ms for each of their pictures

"VR settings" made the whole headset lag (issue #34; the section of 2026-12-23 below had only read the code). Measured with `vrsettings.py tour`
beside vrcompositor's and Monado's own figures: 104 Hz, panels lit and nobody wearing it, no stream, 6 s a page. Slots of one evening, each with its
own scene behind the panel, which changes what Monado's warp costs:

| | Warp, ms | vrcompositor, fps | Late commits in 6 s | GPU busy | The page's pictures a second |
| --- | ---: | ---: | ---: | ---: | ---: |
| **SteamVR's home (23:00), one scene throughout** | | | | | |
| The settings open, nothing moves | 5.25 | 103.7 | 2 | 94 % | 0 |
| Scrolling, twice | 6.26, 6.17 | 99.2, 97.2 | 330, 382 | 97, 98 % | 21.7, 21.2 |
| Camera test, twice | 6.00, 5.95 | 99.7, 98.6 | 160, 140 | 92, 93 % | 9.0, 9.8 |
| **The room view on (22:58)** | | | | | |
| Scrolling, twice | 2.87, 2.86 | 103.8, 103.8 | 14, 11 | 95, 93 % | 25.5, 25.8 |
| Camera test, twice | 2.81, 2.74 | 103.7, 103.7 | 2, 14 | 81, 83 % | 7.8, 12.8 |
| **19:41, the scene not held: the warp went from 2.4 to 5.3 ms from one row to the next** | | | | | |
| Nothing moves | 3.93 | 100.9 | 9 | 93 % | 0 |
| Another page every 1.5 s (its picture 219 ms after the click) | 3.52 | 103.7 | 4 | 92 % | 0.5 |
| Scrolling, twice | 4.43, 3.97 | 86.2, 85.8 | 206, 183 | 99 % | 21.7, 20.3 |
| Camera test | 4.15 | 91.1 | 190 | 97 % | 9.0 |
| Test Controller, a stick and a trigger moving | 2.35 | 78.9 | 63 | 99 % | 1.7 |

**The cause.** For each picture of a page vrwebhelper has the whole page, 1860x2048, copied on the GPU into the texture shared with vrcompositor, in one
batch of 4.09 ms (kgsl's trace), whatever changed. The GPU gives way between two batches, not within one. A vsync at 104 Hz has 9.62 ms: a warp of
5.3 ms that waits for such a copy to end is late, one of 2.5 ms mostly is not. That is what the first two scenes show, with the same copies in both.
It is what Steam's page did before its copy was cut in strips (above), with twice the pixels.

The page's own work is large too, on the CPUs: in the camera test 71 % of a core goes to Chromium's software compositor, 79 ms a picture, which redraws
the dimmed page behind it. In Test Controller the messages come 38 to 50 times a second, with 42 to 44 % of their values unchanged. Its low frame rate is
not explained: hardly any copy, a cheap warp, and 63 late commits.

**The copy in pieces, and only of what changed** (`src/vklayer-steamvr/quest1_webcopy.c`, its reasons at the top). What vrclient records was traced on the
headset; the layer cuts that copy, in vrwebhelper only. On the PC the whole layer runs on Mesa under a program that records the same commands
(`test_webcopy_gpu.c`): 60 pictures of two pages read back the same pixel for pixel, 8.2 % of the pixels copied.

**On the headset** (2026-12-25, 04:00; 104 Hz, no stream, one scene, the old copy and the new twice each in turn, 6 s):

| | Late commits, old | new | New frames a second, old | new | The web helper's GPU, ms a second, old | new |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Scrolling | 204, 217 | 63, 62 | 87.6, 86.5 | 93.5, 92.6 | 76, 89 | 32, 34 |
| Camera test | 55, 84 | 55, 31 | 91.5, 90.8 | 92.2, 94.8 | 29, 32 | 4, 5 |
| Nothing moves | 0, 0 | 1, 0 | 103.5, 103.3 | 103.5, 103.7 | 0 | 0 |

Its batches: 3.6 ms in the median, 4.6 at most -> 0.5 and 0.9. Two earlier slots said nothing.

The first version took part in the slot of 23:00 and did nothing there: it left alone every texture with more than one mip level, and these have 11.
The second ran there on 2026-12-25 (00:37) and cut what there was, "8 copies in 5.1 s, 34 pieces, 68.0% of the pixels", but the figures of that slot say
nothing: the settings were not the page on show, so nothing scrolled and there was no camera test, for the old copy and the new alike. The settings are a
page of Steam's window in the dashboard, not an overlay, and `vrdash settings` opens Steam's page (it knows no such word); in the slots before, that window
had been left on them. `vrsettings.py tour` now opens them as their menu entry does, and stops when they are not on show, when the page did not scroll or
when the camera test's picture did not change.

**Tried and left:**

- **SteamVR's own switch for drawing these pages on the GPU**, `steamvr.forceCEFMode` = "gpu" (vrclient reads it; without it Linux gets "cpu"). The
  figures were splendid, 103.6 fps and no late commit on every page, because there was no page: Chromium's GPU process came up on the Adreno, but
  not one picture reached the overlay (0 paints, no GPU work of vrwebhelper's). Its program expects its Chromium to hand over a GPU buffer behind a
  mark in the picture's memory (0xcafeb33f, a process id and a file descriptor), and this `libcef.so` does not hold that mark. The same with the GBM
  stand-in of the Flatpak browser (`src/vaapi/quest1_gbm.c`). A bench without a look at the picture would have shipped a blank panel.

**Tried, and not settled**: one run each, in the slot whose scene was not held, so the frame rates and the late commits say nothing. The page's own
pictures a second went down in both, which is why neither was kept:

- **Pictures at every other vblank** (vrwebhelper asks Chromium for one at each: `IVROverlay::WaitFrameSync`, then an external begin frame): 18.7 pictures
  a second while scrolling for 21.7. At rest SteamVR's web UI took 15 % of a core for 20.
- **The CPUs 0 to 6 for vrwebhelper**, as Steam's pages have them since today: 15.2 pictures a second for 20.3. Its compositor thread waited for a CPU
  23.6 % of the time for 14.0.

## 2026-12-24 (evening): 104 pictures a second with the play area's walls, the room view and Steam's page

Worn at 104 Hz, a stream lagged nearly all the time, and with the room view on it was "10 fps". The bench had said 104. It had the walls of the
play area off, no room view, and a head that did not move. `accept.py` now goes through what a person does (menu closed, Steam's page, its tabs, the
dashboard opened and closed, the room view with each; all of it again with Remote Play's spectator), with the walls as set, a recorded head and a real
stream. (The tabs never changed, and the page was the PC's: see above.) A scene that cannot be set up fails too: a double press sent by two programs came 0.6 s apart under load, SteamVR took it for two presses, and
three "ok" were of a room view that was never on.

At 104 Hz a frame has 9.64 ms of GPU, for Monado's warp and vrcompositor's frame together.

| Stream pictures a second (104 Hz, walls shown) | 17:00 | Before the last step | Now | Now, with a spectator |
| --- | ---: | ---: | ---: | ---: |
| Menu closed | 103.7 | 103.7 | 103.5 | 103.7 |
| Steam's page, just opened | 66 | 68 | 103.7 | 103.7 |
| Its tabs | 92 | 92 | 103.4 | 103.6 |
| The dashboard opened and closed, over and over | 87 | 88 | 103.0 | 100.5 |
| Room view, menu closed | 55 | 103.8 | 103.7 | 103.4 |
| Room view, Steam's page | 40 | 75 | 103.3 | 101.2 |
| Room view, its tabs | 63 | 90 | 103.2 | 102.0 |

Four seconds a scene. vrcompositor's own frames (the dashboard, the laser, the controllers), which had the stream's rate until then, are 91 a second in the last but
one, 75 in the last, and **50 with a spectator**: its picture is composed a second time, 6.8 ms of GPU, on vrcompositor's ring. An earlier note of the day that
a spectator costs next to nothing was wrong: the bench's client could not start (`/root` is closed to other users), and nothing said so. A bench that lacks a part of
its scene now fails.

What each step was:

- **The room view in a picture of its own** (`quest1_roomview.c`), half as large as the eyes: vrcompositor filled both eyes with it, and Monado read the
  whole of them.
- **The PC's key colour taken out as the picture is copied** (`nv12_key.frag`): once a picture, a texel each, instead of for every pixel of the panels at
  every refresh in the warp (1.2 ms).
- **The walls into the stream's picture** (docs/streaming.md, "Over a stream they go with its picture").
- **The cells wholly in the sharp inset read it alone** (`CORE` in quest1_compose_spv.h, bit 5 of `q1_soa_inner`): the wide picture and the inset were read
  and mixed wherever the inset is, though it is alone up to 80 % of its half size. The warp with the room view: 5.4 -> 4.3 ms.
- **The stream's pictures by themselves**, whatever vrcompositor does (docs/streaming.md, "the stream's pictures go to Monado by themselves").
- **The spectator's picture in smaller bands**: the warp waited 1 to 1.5 ms for the end of one.

**Every other vblank while there is nothing to draw.** With the pictures by themselves and no menu open, vrcompositor drew 104 empty frames a second. After a hundred in a row it
now gets every other vblank (`quest1_vblank_phase.h`, `q1_vblank_every`); the first frame with something in it brings them all back. 104 Hz, menu closed: 51.9 frames a second of
vrcompositor's, 103.7 pictures of the stream's, and its process takes 36 % of a CPU core instead of 88.

**A second run of all scenes** (22:30, the head rule of docs/streaming.md in it): 101.1 to 103.7 in all 14, twelve of them over 101.7. The weakest are the dashboard opened and closed over
and over (101.2) and Steam's page as it comes over the room view (101.1).

**On an installed system, with the binaries made on GitHub** (2026-12-25, 00:35, version a5a85f3 taken by an update from Steam's settings, walls, recorded head):
102.5 to 103.8 in all 15 scenes, the spectator's included. The very first seconds of a stream are lower (100.7, 45 commits late): measured again
once it ran, 103.6 and none late.

**During a stream the PC's refresh rate decides**, not the headset's setting: with the PC's SteamVR at 104 Hz, a start at 90 goes to 104 as the stream begins.

## 2026-12-24 (evening): what Steam weighs at rest; an image that moves where nothing shows it

Panels on, nobody wearing the headset (a recorded head motion replayed), dashboard shown, no stream, 72 Hz, 30 s with
`tools/headset-dev/steamweight.py`. In % of one core, 327 in all: Meta's trackingservice 97-99, vrcompositor 53,
Steam's web processes 41 (renderers 23, browser 10.5, GPU process 7.5) and the client 5, SteamVR's web processes 28,
Monado 27, vrserver 18. GPU 64 % busy. Memory: MemAvailable 1.07 GB, 0.56 GB swapped; PSS of Steam's renderers 261 MB
(79 swapped), of SteamVR's 189; held in the GPU driver, vrcompositor 361 MB, Steam's browser 301, SteamVR's browser 287,
Steam's GPU process 173.

**The thread that costs most in Steam** is its renderer's compositor thread: 20 % of a core with a still page. A CEF trace
shows 60 begin frames a second and, 31 times a second, an image animation
(`ImageAnimationController::AnimateImagesForSyncTree`, infinite, two drivers) that ends each time in
`EmptyDamageRect` / `EarlyOut_NoDamage`: something moves that nothing shows. It is in the 1280x720 main VR page: with
`document.documentElement.style.display='none'` there the thread goes to 0.0 %, and **stays there once the page is shown
again** (19.5 -> 0.0, and after a restart of Steam 12.2 -> 0.0). Not identified: no animated GIF, APNG, WebP or AVIF was
found in that page's elements, backgrounds or masks, so the compositor likely keeps an image that the DOM no longer has
(Steam's start-up is the suspect, not checked). The likely one, read in Steam's web files (the PC client's) and not yet
checked on the headset: `images/steam_spinner.png`, an APNG of 180 frames at 60 a second that repeats for ever (the
loading spinner, also preloaded by the start-up movie's page). No such image was in the page's DOM while the thread
was busy.

**On the headset** (the same evening): that spinner shown costs 11-12 % of a core and nothing once removed, and the
animation is back after some starts of Steam only (2 restarts of 3 and one first start). Tried on a busy page, in this
order: a repaint, a new layer, the spinner shown off screen and removed, a hidden image's source taken away: nothing.
**The page one pixel taller for 0.3 s** (`Emulation.setDeviceMetricsOverride`, then cleared): 15.5 % -> 0.0 %, still
0.0 % 10 s later, gamepad focus and scroll positions as before. `q1qamd` does it once for each new main window, when no
moving image has been on screen for 30 s (`unstickImages` in src/q1qam/inject.js; the images are told by their bytes,
nothing is named). Not checked: whether the nudge can be seen with the headset worn, the fix as installed, and the
figure with the dashboard hidden.

The dashboard hidden was not measured: without a scene application SteamVR's home keeps it open (`vrdash hide`).

## 2026-12-24 (morning): a stream that started while memory was short took the whole headset down

The headset restarted by itself during a bench, 0.9 s after the log's first complaint (`/sys/fs/pstore/dmesg-ramoops-0`, which survives a panic):

1. `V4L2MediaThread: page allocation failure: order:0`: Steam had just been restarted and the stream started. The decoder's driver maps its output buffers for
   the SMMU, whose page tables are allocated under a spinlock from what is free at that very moment: nothing, with 430 MB of file cache about to be given back.
2. `msm_vidc: Failed to allocate output memory`, and the driver's way out (`set_output_buffers`) freed `binfo`. When it is not the first buffer that fails, that
   is **the buffer before it, still in the list**.
3. `msm_comm_release_output_buffers` walked the list into freed memory: a kernel fault with the driver's lock held. The kernel's own free
   lists were spoilt too: two more faults in `kmalloc` within a second, then the watchdog.

It is the driver's fault as Qualcomm wrote it (the function for the scratch buffers next to it has its labels in the right order), and any headset has it.
`kernel/vidc-output-buffers.patch` puts the labels right, and tries again for up to 0.2 s when there is no memory at that moment, so that the stream
starts all the same. `tests/test_vidc_buffers.py` plays each failure.

With that kernel on the headset, six streams were started while a program took ~1 GB and read files: up to 20 failed allocations and 6 of the decoder's
errors in a run, the very lines that came before the panic. No kernel fault, and all six streams started.

After a restart that nobody asked for, look there first: `androidboot.bootreason=kernel_panic` in `/proc/cmdline`, then `/sys/fs/pstore`.

## 2026-12-24 (night): frames that reached the panels late at 104 Hz, with Steam's pages at work

The section below gave Steam's pages their GPU time, and a first long run showed what it cost: 300 to 880 frames a minute committed after the
panels had started to read them (Monado's `late`), while vrcompositor's own count said 103.7. Each is a picture shown a vsync late. Even
without the page there had been ~13 a minute.

At 104 Hz the display wants its commit 6.8 ms after the vsync. Monado's part went: 1.2 ms of waiting after the vsync, 1.9 ms making the meshes
on the CPU, up to 2.8 ms until the GPU left another program's work, 4 ms of warp. The GPU stops a lower ring's work **between two draws or
passes, never inside one**. By ring, the delay from Monado's submit to its start (kgsl trace): 2.8 ms behind Steam's browser process, 1.8 behind
vrcompositor's copy of the stream's picture, 0.3 to 0.7 behind the rest.

| Change | Before | Now |
| --- | ---: | ---: |
| Steam's browser copies a page in 6 strips (`src/v4l2shim/quest1_strips.h`), delay behind it, ms | 2.8 | 0.75 at most |
| the stream's picture copied in passes of 512 rows (`quest1_modifier_record.c`), delay behind it, ms | 1.8 | 0.75 at most |
| the warp's meshes: four vertices at a time (`quest1_warp_soa.h`), and an eye on each of two threads, ms | 1.9 | 1.0 |
| the tick after the vsync when the GPU is shared (`quest1_tick_lead.h`), ms; a game alone keeps 1.2 | 1.2 | 0.3 |

And the page's shader leaves early where a pixel is wholly the page's, or not at all. Measured over the stream at 104 Hz with the
home, the library, long scrolls and the quick settings one after the other for 50 s: **no late frame**, at rest nor at work (before: 300 to 880 a
minute, ~13 without the page), the warp 4.05 ms.

Two things to know:
- The vertex buffer is write-combined memory: single floats written straight into it were slower than the old code. The rows are made in
  plain memory and copied whole.
- `QUEST1_WARP_USAGE=0`, which snapshots of the panels need, takes the compression off the warp's target: 6 ms instead of 4, and 1,400 late frames a
  minute. Take it out again before measuring anything.

## 2026-12-26: the desktop weighed as much as what is worn

Issue #208. The owner, worn: a stream at 90 Hz, the desktop with Discover and Chromium's three tabs; Steam's interface broke as the dashboard was opened and its
tab changed, and came back by itself.

**The load again, on the bench** (panels lit, nobody wearing it): the stream simulator at 90 Hz, the desktop, Discover, Chromium with three heavy pages, and every
10 s the dashboard's other tab. No program ended in 4 runs, so the crash itself was not seen again. But Steam's page did not answer for up to a minute, and the stream
showed 1 to 19 pictures a second. The GPU was 33 % busy; all eight CPUs were full, and 3000 to 9000 pages a second came back from zram while 600 MB
counted as available.

**The weight.** The kernel shares a CPU between sessions, and each application that Plasma starts is one: the desktop's nice 10 counted inside each only. Plasma,
Chromium and Discover were three services against SteamVR and the stream's client. The desktop now has a CPU group with a quarter of a service's weight, which
its start script enters (`device/holo-cpuset.sh`). By turns of 13 s, two each, on one boot:

| | Stream, pictures a second | Steam's page answers, median | at worst | the stream's client waits for a CPU |
| --- | ---: | ---: | ---: | ---: |
| before | 18.3, 18.6 | 73 ms | 4.3 s | 105 % |
| the desktop's group | 28.2, 22.5 | 53 ms | 1.4 s | 76 % |
| `vm.swappiness` 100 for 160 | 12.7, 11.8 | 178 ms | 6.4 s | 109 % |
| both | 16.7, 20.4 | 77 ms | 1.1 s | 100 % |

(The waits are of all its threads together. The simulator's threads are ordinary ones; vrlink's own are realtime, so a real stream suffers less.) A swappiness of 100 makes it
worse and stays out.

Left: it is still far from a smooth stream. All of this does not fit in 4 GB, and what comes back from zram takes its CPU time in every program.

## 2026-12-26: a thin dark rectangle on Steam's page, that moved with the head

The owner, worn: a very thin black rectangle on the dashboard, that moves as the head does. A picture of the panels
(`/tmp/quest1-snap-monado`, `QUEST1_WARP_USAGE=0`) had it: a line one pixel wide, about 10 % darker than the page (27 for 30, 38 for 42), where the page's
edge, drawn by vrcompositor, ends and its inside, read by Monado, begins (2026-12-24, below). That place is an upright rectangle of the eye's buffer, so it
goes with the head and not with the page.

**Cause.** The frame's buffer holds stored (sRGB) values, and the warp's tap between its last pixel of the page and the empty one beside it is half
of the stored value: in linear light much less than half, while the page's own texture gives exactly the other half. **Fix**, in the page's shader, just for the cells across the
rectangle and the pixels at that place: the stored value is taken whole, then its part of the light. `test_lift_shaders.c` draws an even gray panel over the join: 58
variants, one gray everywhere, where the shader before gave a darker line.

Left: the picture for the PC (the spectator's shader) joins the two in the same way, at a smaller size. And a part of the line, found on 2026-12-30 (above).

## 2026-12-24 (night): Steam's page over a 104 Hz stream: read by Monado itself, cleared where drawn, and CPUs to run on

The owner, that night: Steam is "horribly slow" over a stream at 104 Hz, 15 s to the library; it has to be quick **and** the stream at 104 frames
a second. Measured by what a person does (`SteamUIStore`'s own navigation, wheel events, by CDP), nobody wearing the headset.

**Where the GPU went.** A frame has 9.64 ms. A test layer that left out one draw or one clear at a time (kgsl trace, exclusive times):

| vrcompositor, ms a frame | |
| --- | ---: |
| the stream's picture copied (NV12 to RGBA) | 1.5-1.7 |
| the eyes' depth cleared / their colour | 0.8 / 0.5 |
| Steam's page drawn into both eyes | 1.3 |
| the dashboard's bar and its reflections | 1.25 |
| the rest | 0.3 |
| and Monado's warp, with the picture and the page | 3.8 |

All of it is memory traffic: with RenderMode=Direct a blended pixel is read and written in memory, and so is a cleared one. The GPU's clock and the
memory's are at their highest already.

**The page is read by Monado** (`src/vklayer-steamvr/quest1_pagecut.c`, `src/monado/.../quest1_page.h`; the reasons are at their top). vrcompositor
drew 1920 texels into ~750 pixels of the eye, which the warp spread again over ~1100 of the panel. Now the layer leaves the inside of the page out,
and Monado, which writes each pixel of the panel anyway, reads the page's own texture there, bent as SteamVR's shader bends it. The rest of the
frame lies over it as before. What the layer does not know for sure is drawn as SteamVR does. The page is **sharper** too: in snapshots of the
panels, one beside the other, its smallest texts can be read, which they could not.

**Clears where something is drawn** (`quest1_eyerect.c`): cells of 32 pixels instead of one rectangle around everything. The eye's pass clears
nothing; the colour goes where the buffer still held something, the depth just before a draw. With the page empty inside, that is 26 % of the
eye instead of 62-70. On the way: a panel's box left out the mesh's own transform, and the dashboard's bar, 0.13 high, counted as 1
(`qbd_bend`): Monado read the frame over half of the view for it.

| Steam's page at rest over the stream | Before | Now |
| --- | ---: | ---: |
| GPU busy | 98-100 % | 72 % |
| vrcompositor, ms of GPU a frame | 5.8 | 2.8 |
| Monado's warp, ms | 3.8 | 4.0 |
| vrcompositor's frames a second | 98-103 | 103.8 |

**That alone changed nothing for the hand**: the library still took 6 s. CPUs 4-6 were 98 % busy, and Steam's GPU process waited three times as
long as it ran. Its pages' threads may use the tracking's CPUs now (`device/holo-cpuset.sh`, why it is safe today).

**A link that is gone** took half of a big core: vrlink keeps a thread for each network the PC was seen on, and with the USB cable's network down
it sent the same datagram again 250,000 times a second. It waits now (`quest1_dead_link.h`). With the cable *in*, the USB controller's own thread
(`dwc_bh_worker`) takes 69 % of a CPU for the stream's second link: open.

| Over the stream at 104 Hz, no USB network | Evening | Page and clears | and the CPUs |
| --- | ---: | ---: | ---: |
| to the library: settled, s | 6.4 (USB) | 3.4 | 2.5-2.6 |
| to the home: settled, s | 5.5 (USB) | 3.8 | 2.6-2.9 |
| a long scroll of the library, 32 turns of the wheel, s | 15 (USB) | 12.0 | 8.5 |
| page frames a second in it | 8 | 11 | 15-17 |
| vrcompositor, frames a second meanwhile | 101 | 103.4 | 103.6 |

Tried, and no gain:
- **The depth not stored** at the end of an eye's pass: nothing, as RenderMode=Direct has no tile memory to store from.
- **The blob's tiled rendering** again, with one pass an eye, part of it, and no depth stored: 7.6-7.8 ms (at 72 Hz's scale) against 6.5.
- **glibc built for this CPU.** A trace put 0.77 of a core in "atomics the kernel emulates", most of it in libc. It was the end of ordinary
  system calls (`_raw_spin_unlock_irq`, where a timer's sample lands): the instructions at those places are `svc`. The real ones, 190,000 a second,
  are ~4 % of a core.

Left: the copy of the picture (Monado could read the decoder's buffer itself, if vrlink's shim held it that long); 1.9 s of Steam's own
JavaScript as the home opens.

## 2026-12-24: Steam's page over a stream at 104 Hz: half an eye, a vblank answered in time, and a GPU that is shared

A real stream over Wi-Fi at 104 Hz (a light game, nobody wearing the headset, the play area's walls hidden), the headset's own Steam page
open over it. A frame has 9.64 ms for everything; vrcompositor took 5.7 to 6.2 of them, Monado 3.4.

**The eyes are cleared and stored where something is drawn.** With a picture of Monado's under it (a stream's, or the home's surroundings) an
eye's buffer holds the panels, the controllers and the laser, on nothing. Skipping every draw changed nothing (4.7 -> 4.9 ms); a
render area of a quarter of the eye took it to 2.2: the cost was 5 million pixels of colour and depth cleared and stored. Now
(`src/vklayer-steamvr/quest1_eyerect.c`, rules in `quest1_eyerect.h`, `test_eyerect.c`) an eye's pass covers what the last frame drew, 32 pixels more
and twice the way its edges moved, and what that buffer still holds from its own last frame, so that everything around is transparent as it
is. A draw that does not fit makes the pass the whole eye's before it is recorded: the picture is the one SteamVR meant, always. Monado gets the
places of the draws too, and reads only the stream's picture elsewhere. The same goes for the home.

**A vblank answered in time.** One frame a second was missing whenever the dashboard was over a stream (102.5 of 103.7). vrcompositor's vblank
thread sleeps 97 % of a period from one vblank to the next: at 104 Hz it comes to wait 0.29 ms before the tick, and now and then just
after it. Such a wait went to the fence itself, whose empty submission stands in the GPU's queue behind the frame being rendered: 5 to 8 ms, and
vrcompositor started its next frame a period later. It is answered at once now (`q1_tick_at_once`), or at the next tick when that is nearer.

| 104 Hz, Steam's page over a stream | Before | Now |
| --- | ---: | ---: |
| vrcompositor's frames a second, at rest / the wheel | 101.3 / 101.4 | 103.8 / 103.8 |
| new pictures on the panels a second | 100.6 / 101.7 | 103.6 / 103.2 |
| from its present to its picture done, ms | 12.1 / 12.8 | 7.7 / 7.7 |
| GPU busy at rest | 98 % | 83 % |
| GPU Steam's pages got with the wheel, ms a second | 10 | 158 |
| the longest of 300 frames, from the tick to the present, ms | 12.8 | 7.4 |

The game alone, the dashboard closed: 103.7 a second, the GPU busy 53 %, vrcompositor 1.2 ms a frame. **The play area's walls** cost ~3 ms a frame
of vrcompositor's while they show (90 Hz: 1.1 -> 4.4 ms, 45 small draws an eye over all of it): still open (#105). They also spoil a bench:
`collisionBounds/CollisionBoundsFadeDistance` at 0 hides them.

**The picture froze for good.** The same evening, with SteamVR's home at full load as Steam started: `warp: vkQueueSubmit: -4` at every frame.
docs/steam-gpu.md (2026-12-15) has the mechanism: kgsl always runs the highest ring that has work, so with Monado and vrcompositor taking all
of the GPU the rings below get nothing; a program of Steam's that ended then waited 30 s for its last commands
(`adreno_drawctxt_detach`), kgsl reset the GPU on that timeout, and gave up the context that was running: Monado's, which had done
nothing. Two answers:

- Monado ends when its context is gone, and systemd starts it anew, and SteamVR after it. Seen with a Monado ended by hand: a picture again
  after 12 s, everything as before after 18.
- `kernel/kgsl-starve.patch`: a ring that has waited 50 ms goes before vrcompositor's for 6 ms, never before Monado's. So the wait that
  led there ends, and Steam's pages move even when SteamVR takes all it can get. **Not run on the headset yet.**

## 2026-12-24: 104 frames a second with Steam's pages at work: a GPU ring each, and the vblanks that ran round

With the surroundings drawn less often (next section) Steam's pages had their GPU time, and vrcompositor's frames came late: while the page
scrolled at 104 Hz, 5 to 25 % of them after Monado's tick, frames shown a period later and then not, and the poses' prediction changed
14 to 16 times in 12 s by 5 to 6 ms: a tremble of whatever moves with the hands. Two causes.

**One page copy at vrcompositor's own priority.** kgsl has four rings; a batch gives way to one of a higher ring only. By context
(`/sys/kernel/debug/kgsl/kgsl-3d0/ctx`), Monado was on ring 1, vrcompositor on 2, Steam's GPU process on 3, and Steam's browser process, which
copies each page into the texture it shares, next to vrcompositor on 2 (since 2026-12-15: on 3 it hung the GPU, docs/steam-gpu.md). Its
batches were 3.6 ms in the median and 12 a second then; at 104 Hz with pages that move more, 3.4 ms, 7.7 at most, each one in the way.

Meta's kernel has what Horizon OS used for this: `IOCTL_KGSL_ALLOW_TID_MAXIMUM_PRIORITY` puts the high-priority contexts of one thread on
ring 0. Monado asks for it around the making of its device (`gpu_top_ring`, comp_window_mdp.c), and vrcompositor takes ring 1
(`q1_high_ring_process`): the driver gives `VK_QUEUE_GLOBAL_PRIORITY_HIGH` to who has `CAP_SYS_NICE`, which `steamvr-q1` gives it; only
REALTIME is refused to everybody. The two Steam processes stay where they were, on rings 2 and 3, apart from each other.

**The vblanks ran round the period.** The layer moves vrcompositor's vblanks so that its frames are ready 2.5 ms before Monado takes one
(2026-12-22 below), and took a frame ready more than half a period before a tick for one that had missed the tick before. At 104 Hz one frame
in three is ready 8 ms before its tick, because the GPU rendered it between two warps instead of around one. Each was answered by earlier
vblanks, for ever: round the period every ~64 frames, a frame too many each time (104.5 a second against panels at 103.7), one skipped,
the poses' times off by up to a period. Now a frame is late when a tick went by without one (`quest1_vblank_phase.h`), and
`test_vblank_phase.c` has that pattern.

Monado's rule for a frame left waiting changed its mind too (`quest1_frame_queue.h`): one limit, one late frame in ten, for keeping the queue and
for emptying it. With 5 to 15 % of them late, a model of it gives 164 changes a minute; with 6 % to begin and 2 % to end, under one.

| 104 Hz, dashboard in view, nobody wearing it | Before that night | Surroundings alone | With all of it |
| --- | ---: | ---: | ---: |
| new frames a second, the pointer over the tiles | 101.6 | 98-99.5 | 103.7 |
| ... the wheel | 101.7 | 96.5-98 | 102.9 |
| frames shown a period late in 12 s of the wheel | 0 | ~400 | 0 |
| changes of the poses' prediction in the same 12 s | 0 | 16 | 0 |
| GPU Steam's pages got, ms a second: pointer, wheel | under 5, 18 | 179, 150 | 199, 162 |
| from vrcompositor's present to its picture done, ms | 11.5-12.4 | 9.0 | 8.1-8.4 |

Tried and dropped: a margin that grows with each late frame (up to 5.5 ms: the frames did not come sooner, the vblanks ran round faster);
vblanks held while the frame before is still being rendered (no change).

`-lm` was missing from the layer's link since the surroundings: a program that had not loaded libm itself could not load it. The build now
refuses unresolved symbols (`-Wl,-z,defs`).

## 2026-12-24: the surroundings of SteamVR's home drawn every other frame

At 104 Hz with the dashboard open the GPU had nothing left: 98-99 % busy, vrcompositor 7.2 ms of the 9.6 ms of each frame, Monado's
warp 2.3, and Steam's pages, which come last, got 18 to 50 ms of GPU a second (about 290 at 72 Hz). They moved in jerks while
vrcompositor held its 103 frames a second.

By fragment shader, 4.6 ms of vrcompositor's frame are the surroundings: sky, aurora, floor. They are drawn first in each eye, by
shaders of their own, write no depth, and from one frame to the next change by the head's turn, which Monado's warp corrects
anyway, and by the aurora's slow drift.

**Now** (`src/vklayer-steamvr/quest1_backdrop.c`, rules in `quest1_backdrop.h`) each eye's are drawn into a buffer of their own and shown
for two frames: the left eye's in one frame, the right eye's in the next. The frame's buffer holds what is drawn over them, on nothing,
and Monado puts the two together in the pass it runs anyway, as it does with Steam Link VR's picture. Nothing is drawn at a lower
resolution, and nothing is sampled twice.

- **Where they lie.** The older picture is turned to the new frame's camera exactly. What the head *moved* since shows on the floor under it
  by 1.5 pixels at most: beyond that they are drawn again, and into the frame as before when the head moves fast (more than 1.5 pixels or
  2 degrees a frame).
- **What Monado reads.** The layer works out which parts of each eye the rest covers (each draw's box through its uniforms, at most four
  rectangles). A cell of the warp beside them reads the surroundings alone (`quest1_warp_cover.h`).
- **When too much is covered**, over 80 % of an eye, the surroundings are drawn into the frame again. The first version did not do that, and
  its owner felt it while scrolling: with the play area's walls over the whole view, both pictures were read everywhere, the warp took 5 to 6 ms
  and missed the vsync. Measured by calling every draw a full cover: 6.4 ms, 65 late commits a second, 69 fps. Opaque things cost
  little: the shader does not read what lies under them.
- **Every other frame, not every third.** With three frames at 104 Hz (one eye, the other, none) the frames' lengths differed by 2 ms and
  one in ten missed the time Monado takes them at. Alternating, 196 of 207 arrive within the same 2 ms.

| 104 Hz, same boot, dashboard in view, nobody wearing it | Before | Now |
| --- | ---: | ---: |
| At rest: GPU busy | 98 % | 92 % |
| vrcompositor, ms of GPU a frame | 7.2 | 5.7 |
| Monado's warp, ms | 2.27 | 3.20 |
| from vrcompositor's present to its picture done, ms | 11.0 | 8.9 |
| new frames a second at rest | 103.5 | 103.7 |
| The pointer over the tiles: moves Steam's page took in 9 s | 58 | 138 |
| ... GPU its pages got, ms a second | under 5 | 179 |
| ... new frames a second | 101.6 | 99.5 |
| The wheel: GPU the pages got, ms a second | 18 | 150 |
| ... new frames a second | 101.7 | 96.5 |

The frames lost with the page at work are the price of the GPU time it now gets: its batches are preempted only at their end. The warp still
runs at each vsync, with no late commit.

Checked: pictures of the panels with and without it, side by side and at SteamVR's start; a head turning by `fake-motion-monado.patch`, with
the surroundings frozen on purpose for the whole run: over a turn of 131 pixels they lie within one pixel of SteamVR's own, but at the
view's edge, where the turn uncovers what the older picture does not hold (with two frames instead of a run, a fraction of a degree);
fast and slow turns, no late commit. `test_backdrop.c` and `test_warp_cover.c` check the rules on the PC. "nobackdrop" in
`/tmp/quest1-layer` turns it off, to compare. Not judged worn yet.

A larger margin before Monado takes a frame (3.3 and 4.2 ms for 2.5) changed nothing beyond the runs' spread. Not kept.

## 2026-12-23 (night): Steam's client, the dashboard, the keyboard and the VR settings: prepared without the headset

Read in the pages' scripts (the PC's Steam client of 2026-12-22 and SteamVR 2.19.3, the same page code) and tried in headless Chrome.
**Nothing here was measured on the headset**, and Chrome on a PC says which work is done twice, not how long it takes there.

**The VR settings' modals draw the page behind them again and again.** The camera test and Test Controller are both a modal over the
settings, dimmed by `.FadedForModal {filter: saturate(50%) brightness(30%)}`. These pages are drawn on the CPU, and modal and page
share a layer: each camera picture (10 a second) and each widget that moves runs the filter again over what lies behind it. A page
made up for this (1904x985, software drawing, two cores at idle priority; three rounds, their order turning), CPU in ms/s,
renderer + compositor:

| | as SteamVR has it | no dimming at all | the picture, or the modal, in a layer of its own |
| --- | --- | --- | --- |
| a camera picture 10 times a second | 68+14, 81+19, 80+19 | 40+14, 50+20, 51+20 | 32+18, 37+27, 37+25 |
| small widgets 60 times a second | 126+59, 128+61, 137+75 | 87+54, 100+60, 101+75 | 71+73, 82+84, 76+78 |

`.CameraTest img {will-change: transform}` left the picture as it was (221 pixels of 1.9 million changed, by 2 levels of 255 at most).
`.Modal {will-change: transform}` helps both pages, but turned the sub-pixel smoothing of the modal's text into the plain one
(307106 pixels): to look at on the headset, whose off-screen pages may have the plain one already. The background in a layer of its
own is the wrong way round: the filter then runs in the compositor, 146-188 ms/s. Neither rule is installed: nothing of ours puts a
style into SteamVR's pages, and that is worth making only if the headset shows the same. `vrsettings.py page 10 --rounds 3 --camera
--style '.CameraTest img{will-change:transform}'` compares them there.

**Steam's bar took all its device listeners back at each render** (the `unregister` of 2026-12-21, 23 ms a click). Its hook gives
`RegisterForDevicePropertyChange` a new callback at every render. `q1-steamui-patch` now keeps one native listener for a device's
property behind all of them, and asks for it anew 2 s after the last change, one a task, in case a SteamVR restart ends the old ones.
In the test, 5 renders of 18 hooks make 90 + 90 native calls without it, none with it, and a change is heard once by the last
render's callback either way (`tests/test_steamui_patch.py`). Each render still reads the values.

**The keyboard, never measured.** Its page is 854x279 CSS pixels, about a quarter of the main page's. Read in its code: with the laser
a letter is typed when the trigger is released, not when it is pressed (a long press opens the accents); the press and the release each draw all the
keys anew in React; the pressed key has a 0.3 s animation, every frame of it a frame of the whole page on the GPU; and the click sound
opens an audio context when none has played for 10 s. `tools/headset-dev/panels.py keyboard` times these; `panels.py dashboard`
the dashboard at rest and as it opens. Both flows were run on the PC against made-up pages: they gave back the 25 ms of script and
the 30 ms of delay built into those, and left nothing behind.

**Looked at and left:**
- The quick menu tab's scan of Steam's page every 10 s (`rescan`, src/q1qam): 0.5 ms for 10000 React nodes, 4 ms for 40000 on the PC.
- The hook that read every scroll ancestor's style (140-280 ms a click on 2026-12-05): `library.js` has no `getComputedStyle` any more
  and only one other chunk still holds such a loop (`FindScrollableAncestors`; whether the VR pages use it is not known). That
  profile may be out of date: `jsprof.py` again before any work on it.
- An audio context kept open for the click sound: it would keep PipeWire running all the time.

## 2026-12-23: SteamVR's settings slow, most on Test Controller and the camera test (read; measured since, at the top)

User: VR Settings are slow for such a simple page, and lag on "Test Controller" and on the camera test. Read in the
page's code (dashboard `chunk~8012d0c89.js` of SteamVR; the snippets named here are the same in the headset's 2.19.3)
and in the running processes. Nothing was benchmarked: the headset was in use.

**The page is drawn on the CPU.** `vrwebhelper` runs with `-forceOnPaint=cpu` (vrclient starts it so) and its
compositor process (the one with `VizCompositorThread`) maps no GPU library and no KGSL memory: raster and composite
are software. The browser process then writes what changed into a linear Vulkan image (`CCefClientVk`, a memcpy a row), which
vrclient copies whole for the overlay. Steam's GL swizzle fix (below, 2026-12-03) does not apply to it. So every
repaint costs CPU, and what repaints often lags. Not checked: why the GPU is off (`disable-gpu` is a switch the
binary can add itself), which `vrsettings.py page` prints as the GPU feature status.

**Test Controller.** The page asks for the input state of every device and gets `update_component_states` messages on
its websocket to vrserver. Each widget calls `setState` for each value it is given, equal or not (`x` and `y` are two
renders), and `componentDidUpdate` then reads the layout twice (`getBoundingClientRect`) and rewrites the three SVG
attributes of its leader line. Not known: how often vrserver sends, and whether it repeats unchanged values.

**Camera test.** Every 100 ms the page calls `GetCameraTestFrame`: our shim (`libq1trackedcam.so`) makes the 256x192
picture, vrwebhelper PNG-encodes it into a data URL, the page decodes it, scales it up and repaints in software, under
a modal that dims the page behind it with a CSS filter. Ten pictures a second is Valve's rate. The shim's own part
(1.2 million pixels read a picture) is small beside this as far as reading says; not timed. Opening the Camera page
also turns the room view on when `VRHTML.IsSteamFrame()` says yes (printed by the bench).

**Ruled out, read in our code:**
- The driver does not send unchanged inputs: booleans and scalars only on change (`Set`), the hand skeleton only when
  a finger's curl moves by 0.01, battery and IPD properties only on change. A stick at rest reads its exact centre.
- vrwebhelper's `nice 15` (5 from the unit, 10 from `vrwebhelper.sh`) costs nothing against other services: its
  processes are alone in their autogroup, and nice only orders threads inside one.
- No endless animation or backdrop filter in the settings pages' style sheets (spinners and the streaming notice
  aside).

**Prepared, to measure.** `tools/headset-dev/vrsettings.py` (CPU and wait per thread; frames, OnPaint, messages,
message-to-paint latency, layout and script time) and `vrfilter.js`, a filter for the page's message listener that
leaves out unchanged values (all again every 0.5 s) and hands the rest over once a frame, without hiding a press
shorter than a frame. It is test-only: keeping it needs a service holding vrwebhelper's debugging port open, worth
it only if the A/B shows the gain. The bench's `page` flow was run on the PC against headless Edge and a made-up
mailbox server (not the headset, not CEF, so no OnPaint): the filter attached to the live socket, the page got 12
messages a second instead of 90 and did 11 layouts a second instead of 87, and both came back when it was taken off.
Those figures are the made-up traffic's, not a gain. Other leads, by what the numbers say: the GPU for vrwebhelper (it would compete
with Steam's pages on a GPU that is already the limit), the renderer's main thread on CPU 7 as Steam's
(`q1-cpuset`) if it waits for a CPU.

## 2026-12-23: Steam's VR UI timed action by action; two scheduler leads closed

Measured from the input to the frames that show it, as uploaded into the page's overlay (`tools/headset-dev/uibench.py`), panels on
at brightness 2, nobody wearing the headset, Steam up for 20 minutes, medians:

| | first frame, ms | last, ms | frames a second between them | big cores busy |
| --- | ---: | ---: | ---: | ---: |
| the pointer to another tile (12) | 176 | 890 | 22.4 | 48 % |
| the wheel, down / up (4 each) | 125 / 83 | 1752 / 2388 | 22.5 / 23.0 | 67 / 73 % |
| quick settings opened / closed (4 each) | 58 / 180 | 1324 / 733 | 19.9 / 50.8 | 68 / 50 % |

vrcompositor 71.6 fps meanwhile. The renderer's main thread waits 5-33 ms for a CPU in all, and the big cores have room: what is left
is the page's own work and its frames on the GPU.

That it is the GPU was measured that night: 98-100 % busy while the page moves. A frame of the page takes 11.3 ms of it instead of 13.8
since then (docs/steam-gpu.md, 2026-12-23).

- **`lsof` at Steam's start.** Steam's page waits 0.5-1.5 s for its local web socket (`webhelper_js.txt`, "Client transport") while the
  client runs `lsof` on it twice: 110 ms a call, and a program that looks for these sockets alone took 115-122. Not the cause.
- **Threads put behind a busy one while a big core was idle** (`sched_cluster_wake_up_idle` 1 for CPUs 4-7 and
  `sched_select_prev_cpu_us` 0). The kernel's HMP placement breaks ties in favour of the CPU a thread had, busy or not: in 0.6 s of
  scrolling, 62 of 1108 wake-ups it searched a CPU for went so, 2 of 950 with the setting. No difference beyond the runs' spread
  in the table above (hover 22.4 / 22.2 fps, wheel 22.5 / 22.4 and 23.0 / 23.0, quick settings 19.9 / 20.0). Not kept.
- **`HRTICK`** (time slices ended by a precise timer instead of the 10 ms tick), switched on live in
  `/sys/kernel/debug/sched_features`: vrserver's ThreadWatchdog aborted 1-2 s later and SteamVR restarted. One occurrence, the cause
  not proven, nothing measured. Do not switch it on.

## 2026-12-22 (evening): one late frame made a streamed game late for a second

Worn, some 40 s of Steam Link VR on that afternoon's build: "sharpness definitively better, performance still a bit average, the latency
a bit too high". Monado's reports of that session: 40 to 138 pictures of 144 shown a period (13.9 ms) late, where the benches
with nobody wearing the headset had 0.

Cause: 2 to 5 frames of 144 came late there (a heavier GPU frame, 7-11 ms for the usual 4.5-5.8, makes vrcompositor miss its start; it lands
4-6 ms after Monado's tick). One is enough to fill the queue (2026-12-21 below), and the rule of that afternoon emptied it only after 12
steady frames, then up to 96. A model of the rule gives the same: with one late frame in 280 a third of all pictures were late,
with one in 29, 97 %.

Now the waiting frame is skipped at once while late frames are rare: less than one tick in ten without a new frame, as a mean over some
two seconds (`quest1_frame_queue.h`, `test_frame_queue.c`). Beyond that the frames straddle the tick, and the queue stays:
it is what makes the motion regular.

| 48 s bench, simulated stream, panels on, same boot | Before | Now |
| --- | ---: | ---: |
| Dashboard used, no stream: pictures late, of 144 | 22.7 | 0.0 |
| Stream alone | 0.2 | 0.0 |
| Stream, dashboard used | 37.4 | 5.6 |
| ... frames skipped a second | 0.21 | 2.21 |
| ... late commits | 3 | 0 |

The cost: each late frame now makes one irregular step (a picture held, then one skipped) instead of a second of latency.
To judge worn. Fewer late frames at the source is the next step.

## 2026-12-22: the headset stuttered while a stream started

Worn, on that night's build, after a 12 s sleep: random jumps with the dashboard open, then everything slow while Steam
Link VR connected: the controllers, the PC's buttons late, a freeze as they appeared, the tracking stopped (dark blue)
for a moment. The logs of that session:

- 507 MB available before the stream, 425 during it, with 9-16 MB/s written to zram and 9-15 read back, averaged over
  a minute; load 21; Wi-Fi buffers refused (`NBUF alloc failed`, 75 times). Poses held 440-530 ms four times, 23 vsyncs
  missed once, one `Meta tracking stopped`.
- Steam's browser process held 764 MB of GPU memory (~300 fresh; why: the next section), which
  cannot go to swap. q1qamd ends that
  process when nobody looks, but only after two minutes, and past 700 MB: the bench of the hours before had kept the
  headset "worn". It did so between that stream and the next one: 900 MB available, 70-72 fps, no hold over 40 ms.
- The dashboard hides as a stream starts, and ten seconds later, in the middle of the start, q1-memguard compressed the
  web UIs (the limit of 2026-12-21, below), SteamVR's included, which draws the PC's buttons.

The sequence played again unworn (panels on, the dashboard, a real stream, the dashboard's button three times) shows it
second by second: the UIs pushed out at up to 68 MB/s, then read back at 23 MB/s as the dashboard opened, while the
write to `memory.high` was still reclaiming, CPUs 4-7 at 97-99 %. Changed:

- **The web UIs are trimmed only when memory is short** (`q1_webtrim.h`): under 300 MB available, less than a stream
  leaves, 30 s after the dashboard was hidden, 32 MB a second, with no limit left behind.
- **SteamVR's web UI is protected again.** On this kernel a cgroup is protected only if it and every ancestor are under
  their own `memory.low`; the `main` and `webui` subgroups of 2026-12-21 had 0, so the unit's 400 MB protected nothing.
  And vrwebhelper is started by the first OpenVR client that needs it, q1apps half of the time: it then stayed in
  quest1-apps.service. The subgroups have their own values now (the web UI's while the dashboard is shown) and
  vrwebhelper is taken from both units.
- **Steam's leaking browser is ended after 20 s unworn** instead of 120, from 500 MB instead of 700 (`q1qamd`).

The sequence with 460 MB locked by a test program, as Steam's leak does, ran at 70.5-71.6 fps in four runs with this and
71.2-71.6 in the one with the q1-memguard of before: the frame rate does not tell them apart. What changed is the second
by second picture above, and what the PC's buttons wait for.

Worn on the build of c592079 (a sleep, then Steam Link VR over Wi-Fi with the controllers, Beat Saber, 4 min): better than that
morning (the user), 71.8 fps in the game. Its latency was still too high for Beat Saber (the next section).

Not kept: the same protection for Steam's web UI (450 MB). With 860 MB held by the test, everything else went to swap
and back at 80 MB/s each way and the headset hardly answered for a minute.

## 2026-12-22: vrcompositor ran at 74 Hz against panels at 71.8 (issue #161)

From that worn session, Monado's reports every 2 s, 144 pictures each: in the game 18-38 were shown a refresh period (13.9 ms)
late, as many came early as late, and in the minute after the wake most of them were late. The frame rate said nothing of it.

**The cause.** vrcompositor times its frames with a thread that sleeps 97 % of a period, then waits for the next vblank
(`vkWaitForFences` on a display event, 50 ms at most) and starts again from there. Meta's driver answers "timed out" at once for a
fence nothing was submitted with yet, and our layer, which makes those fences, had been doing the same since November. So the
thread never waited: a frame every 13.50 ms (97 % of 13.92), each 0.42 ms sooner against the panels, until vrcompositor noticed
and lost one frame or waited 6 ms more; then again. Traced on the render thread, in a stream: 32 frames 13.5 ms apart, then
17.8 and 22.6; without a stream, 13 of them, then 19.5. It was in everything vrcompositor shows, since the start. The PC of a
stream followed: it made 74 pictures a second, and its guess of when each would be seen was wrong for nearly all of them.

**Now:**
- the layer's fence wait is a real one, answered at the tick (`qd_event_wait_pending`, quest1_display_vblank.c). Answered once the
  GPU had come to the fence, behind the frames in flight, it was 60 fps;
- the vblanks are put where the frames need them (`quest1_vblank_phase.h`). In step with the panels, but on the vsync itself,
  a light frame (3.5 ms, a game in a stream) was ready right as Monado took the one before, and all of them waited a period more.
  The layer moves the vblanks so that frames are ready 2.5 ms before Monado takes one, whatever they cost: earlier by up to
  0.15 ms a frame when one comes too close, later fifteen times more slowly. `test_vblank_phase.c` runs it against a model of
  vrcompositor from any start, at any load;
- Monado lets go of a frame left waiting when the others come up to 0.6 ms before its tick (it was 1.4), and after 12 steady ones,
  not 72: they no longer slide, and what is left, a single frame lost every ~10 s, put the whole second after it a period late.
  That wait doubled with each frame lost soon after, up to a minute: 1.3 s at most now (simulated stream, dashboard closed: 45-103
  pictures late of 144 -> 0).

| Same boot, panels on, nobody wearing it | Before | Now |
| --- | ---: | ---: |
| Time between two frames, ms | 13.5, then 17.8 + 22.6 or 19.5 | 13.9 +- 0.3 |
| Home, dashboard shown: pictures a period late, of 144 | 128-143, 19 once | 0, but for ~1 s after a frame is lost |
| Beat Saber's menu in a stream: the same | 22-30 | 0 most of the time |
| The PC's pictures "Mispredicted", of ~1100 in 15 s | 1050-1069 (worn that day) | 26-36 |
| "NotDisplayed" | 36-40 | 3-6 |

To judge worn: the latency in Beat Saber, and anything that moves in the dashboard.

## 2026-12-22: systemd reloaded itself at every boot

`perf` on PID 1 during a boot: 45 % of its CPU time in `manager_reload`, 1.3 s at 7-8 s of uptime, when it can start nothing else.
The reload was `holo-android-tracking setup`'s, meant for a change of the v72 hands' drop-in only (2026-12-18). That drop-in was
written in `/run`, which a shutdown empties, so it had changed at every boot since the v72 hands are installed. It is in `/etc` now,
still compared, and rewritten or removed, at each boot.

Steam's VR page after the kernel's start: 26.1-29.6 s, 27.7 on average, in 20 boots before; 26.0, 25.5 and 25.9 s after (the first
boot, which writes the file, 28.1).

## 2026-12-22: the picture and the tracking stopped behind a thread that freed memory

The worst of what was seen worn that morning (the picture held for half a second and more, the tracking stopped, dark blue
panels) happens with a stream and little memory left, as the controllers first appear. Made to happen without a PC: the stream
simulator (`streamsim.cpp`), Steam and SteamVR restarted, memory locked by a test program until ~300 MB are available, the
controllers connected and the dashboard's button pressed three times. A sampler noted the kernel stack of every thread of
SteamVR, Monado and the tracking that stood still for over 40 ms, and what the others of its process were doing.

Always the same chain. A page fault takes the process's `mmap_sem` and keeps it while the kernel finds a page. With no page free
the thread frees memory itself. vrcompositor's `RenderModel::Loader` did so for up to 702 ms; its render thread, real-time, wanted
the same lock (`mmap` or `mprotect`, from a `malloc`) and waited all that time. In trackingservice it was `Mapper`, with the camera
threads (`IOTcam`, `IOTmotion`) behind it. Why it took so long:

- **Linux 4.4 walks every cgroup before it stops**, ~60 here, also when it has long had what it needs. Linux 6.11 stops as soon
  as there is enough, the next one going on from there. `kernel/reclaim-latency.patch` does the same.
- **Nobody hurried the thread that held the lock.** The same patch lets a thread whose `mmap_sem` is waited for take a page from
  the reserve, down to half of the min watermark; below it is for the real-time threads (`rt-reserve.patch`).
- **Freeing a symbolic link's inode waited for ext4's journal**, so for the disk: 297 ms. Fixed in Linux 4.13;
  `kernel/ext4-evict-nowait.patch` is that fix.

And vrcompositor's render thread writes lines of SteamVR's logs itself: 425 ms once, for the journal again, to note the file's
new date. SteamVR's logs are in memory now (`/tmp/steamvr/logs`, set in `openvrpaths.vrpath` by `quest1-frame-settings`), and the
root and the userdata it is in are mounted with `lazytime`, which keeps such dates in memory.

| the same run | before (9; the last 7 with the logs in memory) | after (4) |
| --- | --- | --- |
| tracking stopped | in 4 of them, up to 494 ms | none; longest gap 88 ms |
| the picture held, worst of each run | 136, 193, 197, 241, 305, 424, 586, 603, 708 ms | 23, 30, 71, 120 ms |
| the render thread stuck in the kernel | up to 702 ms | never over 40 ms |
| frame rate | 64.8-67.5 fps | 66.9-71.5 |

With less still (Steam restarted with 185-225 MB available): no process ended, no tracking stop, 204 MB at the least where the old
kernel went down to 52-154.

22 minutes of everything at once on that kernel (the simulated stream, YouTube at 1080p60 in Chromium, the dashboard's button every
25 s, Steam restarted four times): 69.1-71.8 fps in each minute, no picture held over 38 ms, no tracking stop, nothing ended.

## 2026-12-22: the poses 13 ms off for eight seconds, after each change of load

Seen in eight wakes out of eight, 12-14 s after the button, with the headset still: vrcompositor's frames begin to reach the panels
a refresh period (13.9 ms) late. Two things then took long to settle, and a moving head sees both: the head's pose is predicted
for the wrong moment (the warp makes up for the turn, not for what the movement shifts, nor for the controllers), and every frame
is a period older.

- **The prediction.** driver_quest1 corrected it by half of a 2 s average: 13 ms off, then 7, then 4, and the same again the
  other way once the frames were back on time. Monado now tells it as soon as 12 frames in a row average over 5 ms, leaves out
  those already on their way, and the driver takes such a report whole (`quest1_pose_age.h`, `test_pose_age.c`, which plays both
  sides). Averages of the 2 s windows after the slip: 1.2-3.1 ms, then under 1 (was 9.6-13.0, 6.7-11.6, 3.1-6.7, 1.3-4.0).
- **The queue.** The waiting frame is skipped after 72 steady frames, but steady meant "less than 11 ms after the tick, all
  72 in a row", and vrcompositor's frames come at 10 +- 1 ms: in 2 wakes of 5 it never happened while they were recorded (24 s).
  The limit is 12.5 ms now and an odd frame takes back 24 of those counted instead of all. In five wakes after that: back on
  time 8 to 10 s after the slip, each time.

What makes the frames slip is SteamVR's play area bounds, which fade in at that moment with the headset next to an edge of the
area: 55 more render passes and 6.0 -> 8.0 ms of GPU a frame (the cost known from issue #105), so the frames cross Monado's
tick. Any change of load of that size does the same. Whether this is the trembling seen worn after a wake is not known: it
was not reproduced with the headset still.

## 2026-12-22: vrcompositor waited for vrserver, a normal process

As the controllers first appear after a SteamVR start, vrcompositor's render thread loads their models itself: ~100 parts and
files, and for each one a question to vrserver over their socket, answered before it goes on. With a stream and the dashboard
open the three big cores left to normal threads are full (below), so vrserver, a normal process, was in line behind Steam and
the web pages while a real-time thread waited for it. Traced call by call (`sched_switch`, `raw_syscalls`), SteamVR and
Steam restarted before each run, the two alternated:

| | the picture held | questions, in all | the longest |
| --- | ---: | ---: | ---: |
| before | 179, 193 ms | 213, 223 ms | 20, 24 ms |
| vrserver's scheduling group at nice -10 | 85, 87 ms | 107, 81 ms | 39, 10 ms |

The unit does it at each start (`ExecStartPost`, `/proc/PID/autogroup`; `holo-frame-mode.sh`), with `Type=exec`: with systemd's
default the command came before the process had its own group in one boot of four. A `cpu` cgroup with a high weight
gave the same, but a thread in one cannot be made real-time on this kernel (no `rt_runtime`), and vrserver has four. The weight
holds for every question vrcompositor asks, not only these. With 330 MB available: 67 and 83 ms. What is left is the models'
own cost: two 2048x2048 textures with their mip levels (22.5 MB each, zeroed and flushed by the kernel, ~15 ms) and their files.

Once, at the fifth SteamVR restart in a row and 300 MB available, the same moment went much worse: 904 ms held and the tracking
stopped for 312 ms (dark blue), what was seen worn that morning. The render thread slept 706 ms in `mmap` and 370 ms in
`mprotect`: another thread of vrcompositor held the process's memory lock while it freed memory (made to happen again and fixed
later the same day, above).

**Where that memory had gone.** Steam's browser process held 841 MB of GPU memory after 25 minutes. It does not grow with
time: 30 minutes with a stream and 60 presses of the dashboard's button, 432 MB all along. It keeps 9 buffers of 3.93 MB, 35 MB,
at each restart of SteamVR (117 of them after ~13 restarts), and `kernel` in its KGSL folder counts vrclient's 256 MB upload
ring, of which only the used part is there. So the 764 MB of the section above were those of a night of benches, which restart
SteamVR all the time: a headset that was just started has ~400 MB more. **For a bench: restart Steam too** before comparing
anything that memory changes.

## 2026-12-22: Steam's popups during a stream: no lever found

Steam's quick settings open in 0.65-0.7 s during a stream and 0.43 s without (`popuplat.py`, the same page and process). CPUs
4-6 are then full: 57 % for the real-time threads (vrcompositor's render thread 51-55 % of a core, vrlink's two receiving threads
47 %, its EventsThread 13 %, Monado's vsync 11 %), the rest shared by Steam's and SteamVR's pages; the GPU is 65-69 % busy and
Steam's part of it is under 1 %. Tried live, alternated, no difference beyond the runs' spread: Steam's other threads on CPUs 4-7
instead of 4-6; its IO and raster threads, then also its compositor threads, on the little cores with the least weight (half
idle with the headset on a table, but worn they are the tracking's); SteamVR's web pages, which answer Steam's as a popup
opens, at nice -10 or in a cgroup of the weight of Steam's UI. A pitfall: with another popup of the bar already open, a click
closes one and opens the other, 1.4-3.5 s, which looked like the stream's fault for an hour.

## 2026-12-22: the buffers of the volume and the notifications given back

The first overlay fixed to the head (the volume, a notification) has 8 buffers made for such overlays, ~80 MB, and they stayed
until SteamVR stopped. They go now once no such overlay was drawn for 10 s, here and in Monado (a `Q1D_BUFFER` of width 0, as for
the stream's pictures), and are asked for again at the next one, by a thread. Three times in a row with a test build that takes a
still overlay for a head-locked one: made, 14 s later freed, 80-100 MB more available after each, 71.8 fps all along.

Found on the way: Monado's descriptor pool for these buffers holds one set of them, and what a freed buffer had taken never went
back (4 a stream, 16 a volume, of 30). The Adreno driver had let it pass so far. They go back now.

## 2026-12-22: thirteen programs a second, all day

The kernel's `sched_process_exec` events, each traced back to the service it came from (Steam, SteamVR and a stream running):
12.8 programs started a second, 2.9 of them by the test itself. A start costs a fork, an exec and its page faults on the
big cores, next to what draws the picture, and with little memory left each one waits for some to be freed: these same
services were at the top of the list of those that wait (below).

| Service | Before, programs a second | What it did | Now |
| --- | ---: | --- | --- |
| q1-battery | 4.8 | `cat`, `grep`, `awk` each second for values used every 5 s; UPower asked every 5 s | the shell's `read`; UPower every 30 s and as the charger comes or goes |
| q1anchord | 2.1 | `unshare`, `sh`, `mount`, `env`, `service` and `pidof` every 3 s to ask the engine which map it is in | asked every 15 s while the saved map tracks and the engine's log says nothing else; every 3 s otherwise |
| q1-wifipower | 1.5 | `cat` twice every 2 s | `read` |
| q1-pairing | 0.6 | `sh` and `pgrep` every 3 s to see SteamVR | the known process's name read in `/proc` |

With them installed: 3.3 programs a second, 1.4 of them the test's.

q1-hangwatch, realtime, read the state of ~1100 threads in one go every 5 s: 30-60 ms during which nothing else ran on its
CPU. It pauses 3 ms every 48 files now.

## 2026-12-22: the display's own threads made to free memory

With little memory left, Monado's vsync thread and the display's commit held pictures for 130 to 1800 ms, vsyncs missed,
while everything the thread times (tick, mesh, GPU, commit) was on time: `late commit, done at vsync + 1807.44 ms: ... 6.86
committed`. After the commit it only sends a 40-byte message to the layer (`MSG_DONTWAIT`): the kernel allocates it, and an
allocation that finds memory under its watermark reclaims some first, in the thread that asked, whatever its priority. The
reclaim's tracepoints show it (`Quest1 vsync`: 4 times in 60 s, 12.5 ms the longest, in a run with `commit ioctl` 11-13
ms; Meta's threads up to 52 ms).

Linux 4.4 already lets realtime threads go below the watermark by a quarter. `kernel/rt-reserve.patch` lets them down to
3/8 of it (with `vm.min_free_kbytes` 48 MB, 18 MB stay for the reclaim itself): kswapd has started 96 MB earlier, and has
time. With 460 MB locked, a stream started and the dashboard opened twice (three runs): no reclaim by a display or tracking
thread, 71.0-71.7 fps, no picture held but as SteamVR itself starts.

Kept from zram as well (`device/holo-perf.sh`, `q1_webtrim.h`): PipeWire and its Pulse server (15 MB that had been read back
100000 times in an evening), the journal, that Monado's and SteamVR's threads wait for as they log, and Steam Link VR's
client, now in a cgroup of its own. In the same runs 16-21 MB came back from swap, 83-234 before.

When memory runs out all the same, q1-memguard ends Steam's web UI whole instead of one of its pages: 860 MB back at once,
a stream goes on, Steam starts it again. A page ended alone made SteamVR 2.19.3 crash 5 times in ~26 (issue #12: this is a
way to reproduce it).

The layer held a picture too: the first head-locked overlay (the volume, a notification) had its 8 buffers, ~80 MB, made
by vrcompositor's render thread, 442 ms in the worn session, just after the headset was put on. A thread makes them now
(`qh_ready`, quest1_hud.c) and the overlay stays in the frame until they are there, ~40 ms later. Alternated, 420 MB
available, a still overlay taken for a head-locked one by a test build: 54 and 236 ms held before, 24 ms at most now.

Left: the first dashboard and controllers shown after a start of SteamVR hold a picture 270 ms, with memory to spare.

## 2026-12-22: a stream after a stream was slower each time

The render pass merge (`src/vklayer-steamvr/quest1_rpmerge.c`) copies descriptor sets and looks their layouts up in a
table of the last 256 made. vrcompositor makes ~25 layouts with each stream, and its frames go on with the ones it made
first. After a few streams (465 layouts) those had been written over: no set could be copied, and every draw ended its
render pass and began it again. Same boot, dashboard shown over a stream:

| Merged passes in 5 s | Descriptor sets copied | Splits | vrcompositor |
| ---: | ---: | ---: | --- |
| 39600 (first stream) | 39600 | 0 | 71.8 fps, 8 ms from present to rendered |
| 35900 (several streams later) | 544 | 34272 | 50-56 fps, 16-19 ms |

Only a restart of SteamVR brought it back. `quest1_layouts.h` keeps every layout until it is destroyed, and one that a
known set was made with even longer: a set may outlive its layout, its copy needs one (`test_layouts.c`). Seven streams in
a row, then three with little memory left: 242 layouts, 0 splits, 70-72 fps.

**The sets had the same fault, later** (2026-12-24, found by reading, not seen on the headset). Their table had 4096 entries, 16
places for each, and none was ever taken out: sets of streams long over filled it until a new one took the place of one that every
frame uses, and its draws then split their pass. In a model with 25 sets a stream that comes after 70 to 130 streams, with 100
after 20 to 40. Those sets also kept their layouts alive, ~18 more after each stream. `quest1_sets.h`: the table grows, and a set
leaves it with `vkFreeDescriptorSets` or its pool's reset or end, its layout too when it was the last one that kept it
(`test_sets.c`). To check on the headset: "render pass merge" still says 0 splits and as many copies, before, during and after a
stream.

## 2026-12-22: what the controllers cost, and other closed leads

- **The two controllers drawn cost 0.7-0.8 ms of GPU a vsync**, not the ~2 ms noted before (issue #56): both held
  connected, the model replaced by one with 64x64 textures, by a tiny one, by the real one, alternated on one boot. Two
  thirds of it are the reads of their 2048x2048 textures, which have their mips, UBWC and 16x anisotropy already:
  nothing to take there without a softer picture.
- **kswapd on the big cores** (it may run on CPUs 0-3 only, with the tracking): no difference in two pairs of runs of the
  stream's start with 460 MB locked.
- **zram's compression.** 6000 pages of the web UIs, one big core, user space: zstd at its level 3 takes 58 us a page for
  5.5x, 19 us to read back; level 1 50 us for 5.3x; lz4 15 us for 3.6x, 5 us back. lz4 would cost 70-100 MB of RAM for
  what is swapped in an evening. Kept.
- **YouTube without the copy out of the decoder's buffers** (a test driver that skips it): H.264 1080p60 dropped 30 and
  24 % of its frames against 43 and 35 % with it. Most of the drops are elsewhere (GPU and big cores busy).

## 2026-12-22: the GPU driver's idle pages given back; the size of memory pages, no lever

**KGSL's page pools (`kernel/kgsl-pools.patch`).** The GPU driver keeps pools of pages for its buffers. Two of the four,
64 KB (16 MB) and 1 MB (32 MB), were filled at boot and never gave anything back: without `qcom,mempool-allocate` the
driver's shrinker skips them. Only a buffer that asks for such an alignment takes from them, and the Vulkan driver asks
for less: ~5 of the 48 MB were in use. The two others (4 and 8 KB) kept every freed page until memory ran short. Now the
1 MB pool is gone from the device tree, 64 KB pages are taken when a buffer asks for them and given back like the others,
and the pools keep 32 MB at most (`qcom,mempool-max-pages`, a limit the driver already had; live in
`/sys/module/msm_kgsl_core/parameters/pool_max_pages`, 0 for none). Fresh boots, 100 s after the kernel's start, "kept"
being the driver's memory that is in no buffer:

| | Kept, MB | Kept after an app that took and freed 160 MB | MemAvailable after that app |
| --- | ---: | ---: | ---: |
| before | 126 | 224 | 986 |
| now | 48 | 56 | 1181 |

A texture test takes the same GPU time on both kernels. Steam's page animated (`pagebench.sh`, panels on, a fresh boot
each, six runs): 26.9-29.1 fps, mean 27.7, against 26.9-29.4, mean 28.0. Three runs a boot are not enough for a difference
of 5 %: a first round of three gave 27.8 against 29.3 for kernels that six runs could not tell apart.

**Measured on a test kernel, not kept.** The GPU's page tables hold blocks of 4 KB or 2 MB, and Steam's and
vrcompositor's textures are made of 4 and 8 KB pages. The test kernel gave buffers 2 MB pages, then 64 KB ones with the
page table's contiguous bit (16 entries read as one, which this GPU honours), switched live, every process started again:

- a compute shader that reads four 2048x2048 textures at random places: 53 -> 40 ms with 64 KB pages and the bit, 32 with
  2 MB ones; reading them across their rows: 6.7 -> 3.5 ms;
- the same place of eight textures read in step: 2.0 -> 4.0 ms (1 or 2 textures: no change, 4: +15 %). Likely the DRAM's
  banks, all textures now starting at the same offset in one;
- Steam's page animated, panels on, same boot, two to four runs a mode: 27.9-29.4 fps with all of it, 27.7-30.4 without;
  GPU per vsync the same within the noise (vrcompositor and the layer 7.1 ms, Monado 2.4, Steam 3.5-3.8), ~100 MB more
  memory in use. What is drawn here is read in order: the address translation does not limit it.
- *Transparent huge pages* for the CPU (`always`, 72 MB of them in use): no gain seen (27.5-27.9 fps, 29.4-29.5
  without; two runs each).
- *The interrupt latency tracer* built in Meta's configuration: 0.03 % of the samples of a whole-system profile; SELinux 0.4 %.
- *Texture compression:* vrcompositor's eye images already have it (10.28 MB each for 9.98 of pixels), and its
  environment's textures are small.

## 2026-12-21 (late): the dashboard ~7 s sooner at the boot: the Wi-Fi's two waits, the largest files read ahead

Seconds since the kernel's start, the same headset and network, nobody wearing it, cold boots by `fastboot boot`:

| | before (5 boots) | after (3 boots) |
| --- | --- | --- |
| `wlan0` there | 18.3 | 13.8-14.4 |
| network up (DHCP done) | 22.3 | 16.5-18.5 |
| Steam's "System startup time" over | 23.0-24.1 | 19.7-20.9 |
| dashboard shown | 35.3-37.1 | 28.1-29.4 |

What held it back, found by following one boot second by second (the logs of Steam and SteamVR merged on the monotonic
clock, and CPU time, major faults and time blocked on storage of every process twice a second):

- **The Wi-Fi came 7 s late, and Steam's start ends with its login.** Two waits for nothing, one after the other.
  *The modem's debug policy*: `msadp` is an empty file in Meta's image. The kernel's firmware loader refuses it, then
  asks user space, where nobody answers (Android's ueventd does), for the whole timeout: 2 s. A udev rule now refuses
  such requests at once (`device/holo-android-blobs.sh`). *Android's peripheral manager*: Meta's cnss-daemon looks for it
  before it sends the Wi-Fi firmware its board data, and libbinder looks for a missing vendor service for 5 s. It does not
  run here (it could stop the modem, which hangs the SoC), and cnss-daemon goes on without it. A preloaded function gives
  it the same answer at once (`src/q1pmclient`). What is left, from the board data to `wlan0`, is the firmware's own 2.5 s.
- **Steam quit once when the network came sooner: the real cause of #1.** Steam quits when VR connects while its UI is
  still starting after the login (`SteamApp Init - After Login total time` in `webhelper_js.txt`). `quest1-wait-steam`
  waited for "System startup time", which came 1 s before that line only because the login was last. With the network up
  sooner it came 3 s before, VR connected in between, and Steam quit. The script waits for the UI's line now, and 5 s after
  the startup time when nobody is logged in.
- **A fixed 5 s before vrdashboard**, to let the compositor settle: gone. `vrdash` looks for Steam's page and for the open
  dashboard every 50 ms instead of every second.
- **Page by page reads.** SteamVR's web UI spent ~2 s of its start blocked on ~1000 major faults in its 218 MB
  `libcef.so`, Steam's about as much in its own copy. Read in one go the file takes 0.45 s. `quest1-prefetch.service`
  (`device/holo-perf.sh`) reads the largest files of both (780 MB) as soon as the modem's daemons are up. The same boot
  without it: 33.4 s.

Not kept: a read-ahead of 1 MiB during the boot (a cold Steam start alone gained 1.3 s with it, the boot nothing, 5 boots);
Steam started before the sound card, PipeWire waiting for the card instead (Steam 1 s earlier, the dashboard no sooner:
5 boots with the slow Wi-Fi, one with the fast one).

## 2026-12-21 (night): every frame a period late for minutes; geometry written again each frame

Panels on at brightness 2, nobody wearing the headset, dashboard shown, no stream.

**The frames' queue never emptied.** Monado may keep one of vrcompositor's frames waiting behind a newer one (2026-11-09
below): each is then shown once, a period late, instead of one skipped and one shown twice. The queue only emptied when
vrcompositor missed a vsync. It hardly misses one any more, so one late frame left all those after it 13.9 ms late: of
the 1645 two-second reports of the boot, 1018 had (nearly) every frame `shown a period late (queued)`, in runs of
minutes, and the reports before and after had the same arrival times (6 to 10 ms after the tick, where nothing needs a
queue). The warp hides it from the view itself, not from what moves in it: the controllers, the laser, the picture of a
stream. Now the waiting frame is skipped once 72 frames in a row came 2 to 11 ms after the tick
(`quest1_frame_queue.h`, `test_frame_queue.c`): one frame lost, the ones after it on time. If a queue comes back within
ten seconds the next skip waits twice as long, up to about a minute, so a loaded headset keeps its queue. Monado's line
counts these skips (`never shown N (M of them to catch up)`). After it: 37 reports in 74 s, two episodes of 2 to 7 s,
the rest at 0. Steam's page animating (frames up to the next tick) keeps the queue, as before. Not judged worn yet.

**Geometry that does not change, written every frame.** At the start of each frame vrcompositor writes ~40 vertex
buffers (800 bytes) and ~40 index buffers (120 bytes) of its overlay quads again, with the bytes they already hold (22356
of 22392 updates in 10 s), each between two barriers. The layer leaves an update out when the buffer is sure to hold
those bytes, with its two barriers (`quest1_sameupdate.c`, its rules in `quest1_sameupdate.h`, `test_sameupdate.c`): ~28500
left out in 5 s, 0 recorded. A/B switched live, Steam's page animated, 4 rounds: vrcompositor's render thread 5.39 -> 4.88
ms of CPU a frame (3.59 -> 3.31 with the page still); its GPU time 0.1 ms less at most: the driver already made little of
those barriers. Same picture (snapshot).

**Measured, nothing to win or not kept:**

- *Half precision in SteamVR's shaders.* None of its 150 fragment shaders marks anything RelaxedPrecision. A SPIR-V pass
  marked what comes from texels only (positions, texture coordinates and derivatives left alone); twin pipelines
  switched live: 6.90 against 6.95 ms of GPU a frame. The draws are bound by memory, not by the shader cores.
- *Where vrcompositor's GPU goes, by shader* (both eyes, ms a frame): `distort_geom_floor_auroralit_aa` (the near floor's
  tiles, 28,938 triangles) 1.46, `aurora_horizon_sky` 1.29 (with the pass's clears), the dashboard's panels 0.94,
  `aurora_sky` 0.58, `aurora_floor` 0.49, `aurora_horizon_floor` 0.42, `fresnel` 0.30. The environment is opaque and drawn
  once: no blending to save. The dashboard's panel covers 13 % of an eye: leaving out what is behind it is worth ~0.4 ms.
- *Fragment density map* (the blob keeps the extension on the A540): the eye's render has at most ~1.3 times the panels'
  pixels at the lens' edge, and the first step is 2: it would show.
- *A higher GPU clock* (#68): 596 -> 710 MHz (+19 %) takes 7.45 -> 6.9 ms; 750 MHz would give ~2 %. The limiter does not
  throttle it (`kgsl_clock_throttling`: ~1000 cycles a frame). The big cores are at the top of their fused speed bin
  (`perfcl speed bin 1`: 2304 MHz).
- *Memory latency is what Steam's JS waits for.* Its renderer's main thread runs 0.11-0.26 instructions a cycle during
  clicks; a pointer chase takes 14 ns in the L2, 160-240 ns in DRAM (BIMC measured at its top, 902 MHz). So the big cores
  held at 2.3 GHz from the press change nothing: quick settings drawn at 735 ms as shipped, 778 with the boost (medians of
  5, interleaved). The -14 % of the section below came from the slower pulse.
- *Android's scheduler values* (latency 10 ms and wake-up granularity 2 ms; ours are the kernel's 24 and 4): vrserver's
  threads wait 15 % less for a CPU, vrwebhelper's 20-30 %, Steam's page and its popups no faster.
- *Chromium's `AllowUndamagedNonrootRenderPassToSkip`* (in Valve's CEF 126, off by default), given to Steam's browser: it
  reaches the GPU process, and the page still draws its 12 passes a frame.
- *Filters of Steam's page that show nothing* (a full-screen backdrop filter with neutral values, 19 pills at opacity 0 with
  a 100 px blur): switched off over CDP while the page animates, 28.7 -> 30.2 fps and 8.7 -> 8.1 ms of GPU a page frame
  over 7 interleaved rounds that spread more than that (23-36 fps). Not worth rewriting Steam's style rules.
- *Meta's bus and idle settings* (`bw_hwmon` on `soc:qcom,cpubw`, deep idle: `lpm_levels.sleep_disabled` N; ours keep the bus
  vote at its top and the cores in WFI): 3.62 -> 3.39 W (6 rounds of 6), the frames 0.4 ms later. Not taken while worn.

## 2026-12-21: a click in Steam's VR bar, profiled again (#47; nothing kept yet)

Panels on, nobody wearing the headset, quick settings opened from Steam's VR bar (`popuplat.py 796`) with the
upload probe (`tools/headset-dev/upload-probe-memtrim.patch`): the popup reaches its overlay 574-1219 ms after the
click, median ~900 ms (closing: ~100 ms). The renderer's main thread on one click (Chromium trace over CDP with
`devtools.timeline`, its top-level tasks from the mousedown on):

| ms after the click | renderer main thread |
| --- | --- |
| 3-154 | the mousedown's handler: 135 ms of React's render (library.js), 23 ms of `unregister` |
| 157-300 | small tasks (a GC, timers, the click sound's fetch); first frame at 302 |
| 315-400 | two window messages, 23 and 58 ms (the popup's window) |
| 438 | the compositor thread draws the popup (41 ms); the overlay gets it ~300-450 ms later |

- **The focused tile's pulse.** After every focus change Steam's main VR page is redrawn whole 21 times a second for
  24 s (Valve's `1.2s ease-in-out 0.4s 20` animations of the outline's alpha and of `::after` opacities): 506 main
  page uploads against 29 for the popup over 12 clicks. The same keyframes and eased curve sampled in steps (CSS over
  CDP, test only, `pulseab2.py`): 15.2 page frames a second at 15 Hz, 10.3 at 10 Hz. Quick settings, same boot, four
  clicks each: as shipped 742-949 / 834-1372 ms; 10 Hz 645-797; no pulse at all 655-994. The pulse is not what
  delays a click most.
- **The big cores' clock.** During a click they spent half the time at Monado's 1.65 GHz floor (interactive governor,
  its `boostpulse` only reaches 1.57 GHz). Held at 2.30 GHz: median 908 -> 807 ms. With the 15 Hz pulse too: median
  ~915 -> ~783 ms (-14 %), two rounds each on one boot.
- **Only the rows that changed, uploaded** (a wrapper of Steam's `glTexSubImage2D` in memtrim, test build): the pulse's
  frames came down to 424 of 1080 rows, but each upload took longer (16.2 against 13.0 ms: the comparison costs ~3
  ms, ANGLE's call is ~13 ms whatever the size) and the clicks were no faster. The browser's main thread is mostly
  idle in its event loop (ppoll); ANGLE submits from another thread; no kgsl wait on it. Dropped.
- **`unregister`, 23 ms a click:** the native `SteamClient.OpenVR.DeviceProperties` listeners of Valve's hook `M5`
  (chunk~5ad53110ba.js). Its callback is a new function at each render, so each render of the bar unregisters and
  registers every device property listener again through the Steam client. Valve's bug; a few % of a click.
- `AudioContext` per click (the click sound): 18 ms. V8 runs with its JIT (no `--js-flags`, no `--jitless`).
  What is left of a click is Valve's JS (~300 ms of the main thread) and the off-screen page pipeline (each frame
  rendered whole, read back, copied and uploaded).

Also seen: Steam's browser process keeps ANGLE staging blocks of ~4 MB after each SteamVR restart or crash (44 of
them, 173 MB of GPU memory, after an evening of restarts; 0 on a fresh Steam, 1 after three dashboard cycles).

## 2026-12-21: Steam's web UI in zram while the dashboard is hidden

The user wants as much free memory as possible for standalone games (FEX, Lepton). Idle, dashboard shown, panels on:
MemAvailable 822-945 MB of 3.8 GB. Processes (PSS): Steam's web processes (steamwebhelper, 10) 787 MB, SteamVR's
(vrwebhelper, 8, in quest1-frame-dashboard.service) 282 MB, the Steam client 205 MB; then KGSL 440 MB, ION 348 MB, slab
154 MB. In Steam's UI renderer, 150 MB is V8's (`[anon:v8]`): the JS heap is 61 MB used of 64 MB
(`Runtime.getHeapUsage`), the rest Blink's DOM (14 documents, 7275 nodes), which Oilpan keeps in V8's cage. That is
Valve's live state. What did not help:

- Chromium's memory pressure over CDP (`Memory.simulatePressureNotification` critical, browser and every page):
  10 MB. `Memory.forciblyPurgeJavaScriptMemory` must never be used: it is Chromium's OOM intervention and wiped the JS
  of every Steam page (Steam's UI dead until Steam was restarted).
- vm settings: already swappiness 100 and zram zstd (3 GB, priority over the swap file).
- The kernel has no per-process reclaim (`CONFIG_PROCESS_RECLAIM` off).

**What does: a memory.high on the web UIs while the dashboard is hidden.** Nobody sees them then, but the kernel
reclaims them only once memory runs out, together with everything else. A cgroup v2 `memory.high` under their usage
makes the kernel compress theirs into zram first. Test by hand on all of steam.service, dashboard hidden, the limit
lowered to 450 MB: Steam's cgroup 841 -> 314 MB, MemAvailable 699 -> 1077 MB, zram 445 MB held in 108 MB. The
dashboard opened again, the quick settings popup (`popuplat.py 796`, six clicks) came in 340-590 ms against 560-1070
ms before (no slower), with 91 MB read back from zram, and 277 MB were still more available than before afterwards.

As shipped (q1-memguard, `src/memguard/q1_webtrim.h`; since 2026-12-22 only when memory is short, see above):

- steam.service and quest1-frame-dashboard.service delegate their cgroup (`Delegate=memory`, `DelegateSubgroup=main`):
  their processes run in `main` (and systemd's `.control` for ExecStartPre/Post, where the dashboard unit's
  `vrdash show` starts vrwebhelper). The games Steam starts stay in `main`, never limited.
- Each second q1-memguard moves the web processes (steamwebhelper, vrwebhelper) into a `webui` subgroup. Memory is
  charged to the cgroup of the process that touches it first and stays there when a process moves, so they must move
  as soon as they appear: after a Steam restart, 755 of Steam's ~770 MB was charged in `webui`.
- The SteamVR driver keeps `/run/user/1000/quest1-dashboard-hidden` while the dashboard is hidden
  (`VREvent_DashboardDeactivated` / `Activated`; removed when the driver starts and stops). Hidden 10 s: `webui`'s
  `memory.high` is 300 MB for Steam, 200 MB for SteamVR; shown: `max` at once.
- On this kernel a write of `memory.high` under the usage reclaims there and then, in the writer (519 -> 275 MB in one
  write), and afterwards only the group's own allocations do, which a hidden UI hardly makes (578 -> 526 MB in 45 s
  with one write). So the limit is written again every 5 s while the usage stays 16 MB over it, by a child at nice 10:
  q1-memguard is real time, and a reclaim costs its writer ~0.5 s of CPU.
- The sleep's app freeze (`app_process`, holo-frame-mode.sh) takes the units' subgroups too.

Measured with it installed (dashboard hidden by the controller's system button through the driver, panels on, a
warm Steam): 10 s after hiding, Steam's web UI 330 -> 263 MB, MemAvailable 948 -> 1007 MB; shown again, the limit
lifted within 0.5 s, quick settings in 343-711 ms (26 MB read back from zram over six clicks). After a SteamVR restart
(vrwebhelper in `webui` from its start, 162 MB charged there), the whole cycle on the same boot:

| | dashboard shown | hidden, 18 s | hidden, 30-42 s | shown again, 3 clicks |
| --- | --- | --- | --- | --- |
| MemAvailable | 1075 MB | 893 MB | 1082-1090 MB | 866 MB |
| Steam's web processes (PSS) | 539 MB | 506 MB | 354-360 MB | 562 MB |
| SteamVR's web processes (PSS) | 266 MB | 404 MB | 288-303 MB | 309 MB |

Without the limit the same hidden dashboard left 681-699 MB available (the test by hand above): ~390 MB more for a
game. Hiding the dashboard makes vrwebhelper grow by ~140 MB (and KGSL by 36 MB, ION by 69 MB): SteamVR loads
something for the hidden state, not looked into yet. Quick settings after the dashboard came back: 350-576 ms.

**In a game, the dashboard opened at once** (the user's worry: the dashboard must stay responsive). `gamesim` (a test
program: 800 MB of random, incompressible memory, every page touched again twice a second, in a unit of its own),
started 25 s after the dashboard was hidden, the dashboard opened 30 s later, then quick settings clicked three
times; panels on, same boot, the limit taken away (the flag removed) for the run without it:

| | without the limit | with it |
| --- | --- | --- |
| MemAvailable, hidden, before the game | 887 MB | 1230 MB |
| MemAvailable with the game | 209 MB | 426 MB |
| quick settings after the dashboard opened | 900, 373, 376 ms | 657, 453, 372 ms |
| vrcompositor while it opened (layer's `display:` lines) | 71.5-71.9 fps | 71.6-71.9 fps |
| read back from zram meanwhile | 11 MB | 137 MB |

A game gets ~220 MB more, and the dashboard comes back as fast, the view at 72. A heavier load first (1500 MB, past
what was available either way: 134 and 163 MB left) ended in vrcompositor crashing twice, `tcache_thread_shutdown():
unaligned tcache chunk detected` then a segfault, both in a "Connection" thread: the double release of #12. The first
came in the run without the limit; the second after q1-memguard's last resort ended Steam's UI renderer (the test
program is not an "app" to it, so the renderer went first), whose overlays Steam then made again. Neither comes from
the limit, which only reclaims. For FEX/Lepton games: q1-memguard has to know their processes as apps (their
executable is FEX's or Lepton's, not under `steamapps/`), or a game that runs the memory out ends Steam's renderer
instead, and with it vrcompositor.

## 2026-12-23: the same exit at the very first start, and a welcome movie that played twice

On a fresh install the owner heard the setup's movie over the boot animation, then saw it again. Steam had started twice
(`NRestarts=1`): at 31 s, quit at 57 s, and at 58.5 s. Nobody is logged in during the first-boot setup, so neither line
that `quest1-wait-steam` looks for is ever written: it gave up after its 20 s, vrcmd started vrcompositor, and `Connected to
Steam, calling StartVRDashboard` (12:49:16.9) made Steam quit 1.8 s later, as in #156. No wait is long enough: that start
of Steam's ends with the login. The second start stays because SteamVR is up before it.

So while `/etc/steamos-oobe-image` exists, SteamVR does not wait for Steam and Steam (`steam-q1`) waits for vrcompositor, 30 s
at most. From the next start on, with a login, everything is as before. `tests/test_vrsession_wait.py`; to be checked on
the next fresh install.

The same evening, on the owner's third installation: Steam's welcome restarts the headset **before** the login, and
`q1-oobe-done` removes that file then. Each start until the login had the old order again (`NRestarts=1`, Steam gone at 33 s, 1 to
2 s after `StartVRDashboard`). What counts is whether someone is logged in: both waits now look at Steam's `loginusers.vdf` too.

## 2026-12-21: Steam's exit at every boot was q1-handviz starting vrcompositor (#156)

Steam's first start quit cleanly at every boot (`NRestarts=1`, 8 boots on 2026-12-21) although vrcmd waits for
Steam's "System startup time" line (`quest1-wait-steam`, 2026-12-18/19). vrserver.txt of one such boot: q1-handviz
connected at 15:19:50.13 (`VRApplication_Background`), its `VRMsg_StartVRCompositor` started vrcompositor, and
`Connected to Steam, calling StartVRDashboard` followed at 51.16; Steam's paint was at 49, its "System startup time" at
53, its exit at 54.4, vrcmd's connect only at 55.2. The wait held vrcmd back, but every other OpenVR client started
with `quest1-steamvr.service` was ordered after SteamVR alone: q1-handviz reached vrserver first. The boots of
2026-12-18 that kept Steam had `StartVRDashboard` after that line, the failing ones before it.

q1-handviz, q1-camoverlay, q1-ptprovider, quest1-apps and q1-perfhud now start after `quest1-vrsession.service`, whose
`ExecStartPre` is the wait, as quest1-frame-dashboard already did (q1-pairing, a Utility client that starts no
compositor, stays early). `tests/test_vrsession_wait.py` checks it for every unit the device scripts hang on
`quest1-steamvr.service`. Two boots: `NRestarts=0`, vrcmd then vrcompositor connecting ~1.5 s after "System startup
time", `StartVRDashboard` ~2 s after it. Steam's UI is up once, ~15 s sooner than through the restart.

## 2026-12-20: the big cores at 1651 MHz at least while the panels are on, as Meta's VR mode

Panels on (nobody wearing it), dashboard, no stream. A system-wide `simpleperf` sample (3 s) put Monado's vsync thread
(the warp and the commit) at ~18 % of a big core, 41 % of it in `warp_build_mesh`; Monado's own line said `mesh
1.15-1.47` ms of its `cpu 4.9` ms a tick. The same function, built from the same source as a bench on the headset,
took 0.23 ms called back to back on an A73 but 1.2 ms (p90 3.0) after a 13 ms sleep: the clock, not the code. The big
cluster's `time_in_state` showed it at 300-500 MHz most of the time: the interactive governor samples every 20 ms and
sees the 72 Hz bursts of the warp, vrcompositor's render thread and the layer's submit thread as a light load.

Meta's power HAL on the same headset (`/vendor/etc/powerhint.json`) pins the big cluster in VR (`VR_MODE_CPU_0..4`:
979 to 2304 MHz, min = max), with DDR bandwidth floors and a fixed GPU clock. Monado already set the GPU's governor to
`performance` while the panels are on; it now also raises the big cluster's `scaling_min_freq` to 1651.2 MHz
(`VR_MODE_CPU_2`) then, and puts back `cpuinfo_min_freq` when they go off (and in the unit's `ExecStopPost`):
`quest1_cpu_floor.h`, `test_cpu_floor.c`. A floor only: the governor still goes higher, and the thermal limits (which
lower `scaling_max_freq`) still win.

Same boot, 20 s windows, the floor written by hand (governor / floor / floor + DDR floors / governor):

| | governor | floor | + DDR floors | governor |
| --- | --- | --- | --- | --- |
| Monado's CPU a tick (mesh) | 5.29 (1.38) ms | 3.66 (0.44) | 3.58 (0.40) | 5.21 (1.32) |
| its GPU wait, commit | 3.25, 0.13 ms | 2.86, 0.08 | 2.83, 0.08 | 3.24, 0.13 |
| vrcompositor frames reaching the tick 10 ms or more after it | 235 | 3 | 1 | 197 |
| frames shown a period late (queued) | 0 | 0 | 0 | 615 |
| vrcompositor's present-to-rendered | 7.36 ms | 6.97 | ~6.9 | 7.26 |

The DDR floors added nothing measurable, so they are not set. Battery current drifted between the windows
(-159 / -175 / -172 / -180 mA, the last one without the floor): 20 s windows cannot resolve the power cost.

## 2026-12-19: one process scan when q1-memguard needs to reclaim memory

At SCHED_FIFO priority the guard read every process's status up to three times looking for an app child,
then an app, then a Steam UI renderer. It now ranks those candidates during one scan, comparing resident
size within each group. The pressure thresholds and cooldown are unchanged.

Linux PC, read-only selector built with gcc -O2, 21 calls per run, old/new/new/old. With app lookup
forced to miss to exercise the renderer fallback, the median call read 1284 status files before and 427–428
after, taking 4.79/4.51 ms before and 1.83/1.72 ms after. With an app child, both read 424 and took about
6.9 ms. The two selectors agreed on 1000 generated process lists. No signal was sent.

**Quest 1, 2026-12-20.** Compiled the old and new selectors together with gcc -O2 and counted
status reads. Six rounds of old/new/new/old on the same boot with Steam and SteamVR running, 18 ms
between calls. The fallback to a Steam renderer took three passes before and one after. The median
of 12 calls per version went from 1800 to 600 status reads, 59.65 to 25.00 ms of CPU time and 62.88
to 26.12 ms of elapsed time. Both versions selected the same process in all 12 pairs. The harness ran
at nice 15 and only read the live process list. The running guard was left alone. No pressure was
induced, so these numbers measure the decision only.

## 2026-12-15 (evening): Steam's browser process on ANGLE, its GPU work next to vrcompositor's

Steam's browser process (steamwebhelper without `--type=`, which hands each paint of the VR pages to SteamVR) draws with
ANGLE on the Adreno instead of Mesa llvmpipe, and its GPU work runs at vrcompositor's priority while Steam's GPU process
stays on the ring below. Same boot, panels on, page animated: the browser 47-50 -> 26-28 % of a core, the GPU process
64-70 -> 58-63 %, the page 21.6-24.6 -> 21.8-24.9 fps, vrcompositor 71.4-71.7 -> 71.6-71.8 fps. With both Steam
processes on the low ring, the GPU process's batches took up to seconds of that ring's time and kgsl once reset the GPU
(Monado lost its device). The traces, what was ruled out and the shared texture's layout: docs/steam-gpu.md, "The
browser process on ANGLE, shipped".

## 2026-12-15: Steam's bar popups, and the kernel's autogroups

The user: every click in Steam's VR UI waits more than a second, even the small popups of its bar (quick settings,
streaming), and it gets much worse with an app open or a stream. Those popups are windows of SharedJSContext (CDP:
`valve.steam.gamepadui.barpopup.*`), drawn by the same renderer main thread as the library.

**The test** (`tools/headset-dev/popuplat.py X`, panels on at brightness 2, nobody wearing the headset, dashboard
shown): a click on Steam's VR bar at CSS x=X over CDP (796: quick settings, 693: streaming, 580: playspace, 372:
launch an app), then per click the DOM changes of every Steam VR window, "popup drawn" (two animation frames after
the popup's last change), the schedstat run and run-queue wait of the renderer's main thread and of its compositor
thread, and, with the overlay upload probe (`tools/headset-dev/upload-probe-memtrim.patch`, a test build of
src/memtrim that logs each `glTexSubImage2D` of Steam's browser process into an overlay texture while `/tmp/q1-upl`
exists), when the popup's frames reached its overlay texture: the first of them is when it shows in the headset.
Load: 3 busy loops in a unit of their own (an app), or the stream simulator (`streamsim.cpp`).

Opening quick settings without load: the renderer's main thread runs 0.6-0.9 s (the click handler alone ~300 ms of
Valve's React, then style, layout and paint of the windows), and **waits 0.25-0.9 s for a CPU**, although CPU 7 is
its own (2026-12-12). Its compositor thread waits 0.3-1 s more on 4-6. With the load: 0.7-1.8 s of wait.
`sched_switch` on CPU 7 during clicks (`tools/headset-dev/cpu7.sh`): vrwebhelper, vrserver, our driver's controller
thread, the Steam client, vrcompositor's normal threads... ran there too. The renderer main thread at nice -10
instead of -1 changed nothing (A/B, 12 clicks).

**The cause: autogroups.** The kernel runs with `sched_autogroup_enabled=1`: every session, so every systemd service
(and every app), is a scheduling group of its own, and the groups share a CPU equally whatever the nice values of
their threads (nice only orders threads inside their group). The renderer's main thread competed on CPU 7 as part of
one group against each other service's group. Setting the autogroup of Steam's webhelpers to nice -10
(`/proc/PID/autogroup`) brought its wait down (A/B with the load: 0.7-1.3 s -> 0.1-0.2 s a click), but it would raise
all of Steam's threads above the driver's on 4-6. Kept instead: **the threads of the click's path in cpu cgroups of
their own** (cgroup v1 `cpu` controller on /run/q1cpu, `q1-cpuset`, device/holo-cpuset.sh; a task in a cpu cgroup
leaves its autogroup), `cpu.shares` 4096 each (four ordinary sessions; ksoftirqd/7 at nice -10 still goes first):
`steamui-main` with the renderers' main threads, `steamui` with their compositor threads, the GPU process's main and
viz compositor threads and the browser's main thread (its upload into the overlay). Two groups, because a group's
weight is split between CPUs by its load there: with all in one, the main thread on CPU 7 kept about a third of it
and still waited 0.4-0.8 s under load.

A/B on one boot, `q1-cpuset`'s groups emptied (off) or filled (on), clicks interleaved, medians (ms after the click):

| quick settings | n | popup drawn | in the overlay (first frame) | last frame | main thread wait |
| --- | --- | --- | --- | --- | --- |
| no load, off | 8 | 1068 | 1336 | 1549 | 484 |
| no load, on | 8 | 838 | 1064 | 1304 | 122 |
| app load, off | 12 | 1454 | 1788 | 1984 | 1099 |
| app load, on | 12 | 987 | 1505 | 1714 | 170 |
| stream simulator, off | 8 | 712 | 1058 | 1480 | 160 |
| stream simulator, on | 8 | 547 | 864 | 1228 | 42 |

vrcompositor stayed at 71.6-71.9 fps in the first four; with the stream simulator, 71.0-71.8 off and 70.0-71.9 on
(two readings of 70.0 and 70.2 right after clicks: the frame path's threads take their CPU sooner, a small cost to
watch worn). On average the popup shows 0.2-0.3 s sooner: -16 to -20 %. What is left: the main thread's own 0.6-0.8 s (Valve's JS and Blink,
measured by V8's profiler: React's work loop, `getBoundingClientRect`, an `AudioContext` made per click for the click
sound), and ~0.3-0.5 s between the renderer's frame and its upload into the overlay (the GPU process, its readback,
the browser's OnPaint).
No iowait nor major fault on the main thread during clicks: memory is not part of it.

**What else costs a click: the focused tile's pulse.** Turning off every CSS animation in Steam's VR windows (a
temporary style over CDP, test only) brought quick settings into its overlay at 690 instead of 1075 ms; transitions
alone changed nothing, and of the windows only the main one ("SteamVR") mattered. There, Valve's rule
`.BasicUI .<tile>.Focusable:focus` runs `animation: ... 1.2s ease-in-out 0.4s 20 ...`: the focused tile's 2 px white
outline pulses between alpha 0.6 and 0.24, twenty times, 24 s after every focus change (a hover with the laser, a
popup closed). Each of its frames is a whole frame of the 1920x1080 page: the GPU process redraws it all (a capture
of the root pass makes viz draw it in full), reads it back, the browser copies it into its llvmpipe texture and
vrclient reads it back and uploads it. Measured over 6 s while it pulses, against one pulse only (a temporary
`animation-iteration-count: 1`): ~19 page frames a second into the overlay (155 in 8 s, against 0); Steam's GPU process
80-82 % of a core (5 %), the browser 53-54 % (10 %), the renderers 41-46 % (7 %), vrcompositor 58 % (48 %); GPU
(`vrgpu.sh`): Steam's GPU process 49 % in 13.7 ms batches, vrcompositor 44 %, Monado 19 % (one pulse: 41 % and 17 %).
The user keeps the animation as it is (2026-12-15) and asks for it to be smooth instead: that needs each page frame
far cheaper on the GPU (~11 ms now; 30 fps needs < 7 ms, docs/steam-gpu.md), or a path without the whole-page copy
(the Frame composites Steam's VR pages through gamescope instead).

## 2026-12-12 (afternoon): the freezes were holo.img's loop device waiting on itself

Worst cases with apps, over a stream: Chromium with five YouTube tabs (`tabs.sh`), the same with Steam's dashboard
shown first and clicked (`tabs2.sh dashfirst`), or with Steam restarted over the tabs and the stream started again
(`tabs2.sh steam`). On the lazy-trim kernel two of about five runs froze the headset (12:57, 13:37): ping answered,
SSH and the serial shell did not, and only the power button helped.

**What the freeze looked like.** A small daemon (mlocked, SCHED_FIFO) copied the kernel log and one line of
counters a second to the USB serial console, read by the PC, so the record survives the freeze. At 13:37 the memory
had already come back (q1-memguard had ended a Chrome process: 180-290 MB free, 226 MB available, no direct reclaim
any more), yet from 13:37:04 not one read from storage completed and the blocked tasks went from 14 to 92. The
tasks waited for a request tag (`bt_get`, readahead into ext4), for a page (`wait_on_page_bit_killable`) and for
the ext4 journal (`do_get_write_access` from `file_update_time` and `fdatasync`): the signature of the 2026-12-01
freeze too. Memory was the trigger, not the state the headset stayed in: the block path stopped.

**The cause.** On the development headset the root is `holo.img`, a file on `/userdata`'s ext4 seen through
`/dev/loop0`. All of loop0's I/O is done by one kernel thread, `loop0`, which reads and writes the backing file
(direct I/O). Its allocations there are `GFP_KERNEL`; under memory pressure one goes into direct reclaim, and with
`__GFP_FS` reclaim may shrink the inode cache of the file system *on loop0*: evicting an inode can start a journal
handle on holo.img's ext4, which waits for a journal commit, which needs loop0's I/O, which only this thread does.
The thread waits on itself; everything that reads the root waits on it; the tags run out. Linux fixed this upstream
("loop: set PF_MEMALLOC_NOIO for the worker thread", 4.18, and "loop: Add PF_LESS_THROTTLE to block/loop device
thread", 4.14); Meta's 4.4 has neither. `kernel/loop-worker-noio.patch` sets both flags on the worker:
`memalloc_noio_flags()` then clears `__GFP_IO`/`__GFP_FS` for all its allocations, direct reclaim included
(`try_to_free_pages`), so it never waits on a file system's I/O. A flashed install boots `userdata` as the root
without a loop device and does not have this cycle; the development layout does, and the image build runs there.

**Checked** (kernel `boot-noio`, `/proc/<loop0>/stat` flags 0x388040: both set): the three worst cases, five runs
in a row with the stream up (`tabs2.sh steam` twice more, `tabs.sh 5`, `tabs2.sh dashfirst`), plus one run before
them. No freeze. Blocked tasks at most 14 (92 at the freeze), loop0's and sda's in-flight requests moving every
second, MemAvailable down to 59-89 MB, swap up to 1.8 GB, major faults up to 76,000 a second (zram's). q1-memguard
ended 2 Chrome processes in most runs (130-243 MB each); Chromium's tab pages stayed open, Steam was active, the
stream and vrcompositor (the same process all along) ran on, 71.7 fps at the end, no new core dump in the tests.

**Also kept, for the memory side.** `vm.extra_free_kbytes=98304` (device/holo-perf.sh): kswapd starts ~96 MB
earlier and keeps ~160 MB free, so the GPU bursts of Steam's dashboard over the tabs find free pages instead of
sending SteamVR's real-time threads into direct reclaim (before it, free memory sat at the low watermark for
minutes before the 12:57 freeze). MemAvailable reads ~96 MB lower for it; an everyday stream with the dashboard then
dips to 156-161 MB, so q1-memguard's pressure line needs under 150 MB (or under 400 MB with 350 storage faults a
second). And the user's `app.slice` (Flatpak apps) has `MemoryHigh=768M`, `MemoryMax=1G`: it never triggered in
these tests (swapped pages leave the cgroup's charge, Chromium stayed under 700 MB resident), a bound for an app
that keeps its memory resident.

The serial logger now also asks the kernel for the blocked tasks' stacks (sysrq `w`, at most three times) when 30
tasks are blocked, so a freeze of another kind would leave its stacks on the PC.

## 2026-12-12: the headset froze with Steam, SteamVR and a stream only: memory given back, a last resort

The user used the headset's Steam during a Steam Link VR stream, a few minutes after Steam had restarted, while a
bench clicked in Steam's VR window; the headset stopped answering (ping fine, SSH's banner timing out) and only the
power button helped. No app was open: q1-memguard had nothing it was allowed to end. User: memory freezes must be fixed
before any release, and not only with a guard. Nothing of that boot's logs survived (the journal is in RAM; Android's
boot overwrote pstore before anyone read it).

**Margin test** (`margin.sh`, 0.5 s samples of MemAvailable, swap, major faults, KGSL): with SteamVR running, Steam
restarted, then the stream started, then the dashboard shown with Steam's page animated (CDP) and 6 library/back
clicks. Before: MemAvailable down to 186 MB as the stream started, major faults up to 2288 a second, 7 samples over
1000, swap up to 425 MB, KGSL up to 888 MB.

**What was pinned for nothing.** Fresh boot, Steam and SteamVR idle: KGSL held 670-700 MB, of which vrclient's
256 MB upload rings (see 2026-12-05 below) were 221 MB resident in Steam's browser process, 51 MB in vrcompositor,
27 MB in the dashboard's vrwebhelper. A lazy ring kept whatever its biggest burst had touched (Steam's start paints
every window through it) until its process ended: the take from behind only moves pages to where the writer goes
next. GPU memory is never swapped.

(2026-12-26: four seconds, and the second of the take from behind, are too short for vrcompositor. Worn, on a fresh installation: the left Touch
controller had holes and see-through triangles, more or fewer with the distance and the angle, with the layer's drawing of the controllers and with
vrcompositor's own; its model and texture files were whole, its geometry and colours in the layer's copy too. That is one level of its texture read as zeros. The
log of that start has the GPU's queue standing still from 18:46:40.1 to 42.9, just as the controllers' textures were written: longer than the second after
which a new run takes the pages of one 32 MB behind. The same had happened on 2026-12-05, when the take had no age at all. vrcompositor now asks for ten
seconds for both (`take_ms`, the ioctl's old pad; `lazy_trim_times`); Steam's browser keeps the short times, it goes round its ring all the time. The cause is
read from the logs and the code; it was not reproduced, and the fix has not been seen on a headset yet.)

**IOCTL_KGSL_LAZY_TRIM** (kernel/kgsl-lazy.patch) gives the idle part back. In the calling process's lazy rings, a
1 MiB run the CPU has not touched for `age_ms` loses its CPU mapping (its pages stay); a CPU touch maps the same pages
back through the lazy fault path, which marks the run in use; a run still unmapped `age_ms` later goes back to the
scratch page for the GPU and its pages are freed. Its last CPU write is then over twice `age_ms` old (the layer asks
2 s: 4 s), long consumed by the GPU (the take from behind relies on 1 s). Every lazy fault now takes
`kgsl_lazy_mutex` and the page's reference under it, also for a page that is already backed, so no fault can map a
page the trim frees (before, a backed page was read without the lock, which raced with the take from behind too). The
layer (quest1_compat_ring.c) starts one thread, `q1-lazytrim`, in each process where it marked a ring lazy; it calls
the ioctl once a second (SCHED_OTHER, not the real-time policy of the thread that allocated the ring) and stops if the
kernel does not know the ioctl.

| fresh boot, Steam and SteamVR idle | before | trim |
| --- | --- | --- |
| KGSL total | 702 MB | 439 MB |
| MemAvailable | 603 MB | 886 MB |
| ring resident, Steam's browser process | 219 MB | 8 MB (0 after 20 s on Steam's page) |
| ring resident, vrcompositor | 52 MB | 5 MB |

The margin test on the trim kernel: MemAvailable down to 264-327 MB (186 before), major faults at most 478 a second
(2288), no sample over 1000 (7), swap up to 139 MB (425). The KGSL peak (828 MB) is the burst of Steam's start itself,
given back within seconds. Checked panels on (snapshots, cropped, deleted): Steam's VR page whole after 20 s idle with
its ring at 0 MB, and whole while animated (the ring back to 158 MB); the skybox and a controller whole. vrcompositor
71.6-71.7 fps during the test. The GPU page faults in steamwebhelper at the address 0x5CF978A00 came only as SteamVR or
Steam restarted, outside any ring: the ones seen before this change.

**The last resort: Steam's UI renderer** (src/memguard). Killing the biggest steamwebhelper renderer by hand during a
stream: Steam loaded it again by itself, its VR windows were back in 2 s, the clicks worked, the stream went on, and
~470 MB came back until the renderer grew again (357 MB 20 s later). q1-memguard now ends, when no app is left to end,
the biggest steamwebhelper process that Chromium marks as the one to end first (`oom_score_adj` 300 and up: its
renderers; the browser is 0, its GPU and utility processes 200). Its thrash test also changed: the major faults are
averaged over the last 3 s instead of every 0.5 s sample having to reach 2000 a second, since a thrash comes in bursts
and one quieter sample reset the timer. And while memory is short (under 200 MB available, or 500 major faults a
second; see below) it writes one line every 10 s to the kernel log, so that a freeze leaves its history in pstore. Checked with a
test build that always found memory low: it ended the renderer (349 MB), Steam's UI answered CDP again, MemAvailable
went from 420 to 1365 MB.

**Three stress cycles** (Steam restarted, a stream started, Steam's VR window animated and clicked for ~3 min, each
cycle; the trim kernel and the new q1-memguard): MemAvailable never under 259 / 287 / 303 MB, major faults at most
524 / 940 / 996 a second (the peaks come within 8 s of Steam's start), never a sample over 1000, the stream up after
every cycle, no new core dump. Swap (zram only, the file swap stayed at 0) went 232 → 298 → 369 MB across the
cycles: cold pages of SteamVR's vrwebhelpers (55 MB for the biggest), which live on while only Steam restarts, not
a leak. From these numbers q1-memguard's thrash rate went from 2000 to 1000 major faults a second (still held 3 s
and under 200 MB): the freeze's own peak was 2288 with 186 MB left, a normal load now stays under 1000 with 259 MB
or more. Its pressure line now needs under 200 MB, or under 400 MB with 500 faults a second: a Steam restart alone
gives 500-700 a second with 1.5 GB free, which is not worth a line.

**With apps: Chromium on YouTube** (asked by the user: "launch apps on the headset, like Chromium going to
youtube.com, to really test the RAM"). Five rounds with the stream on: the Flatpak Chromium started on a YouTube
video (13 processes, 420-690 MB resident), Steam's VR window shown, animated and clicked over it, every other round
YouTube's home page loaded and scrolled, Chromium closed at the end of each round. No freeze, the stream up and
vrcompositor the same process through all five, no core dump, Chromium's processes all gone after each round,
71.8 fps at the end. MemAvailable down to 227 / 209 / 191 / 219 / 230 MB, swap (zram) up to 1.17 GB, and the major
faults up to 14,350 a second. The memory logger (`swpin` next to `majflt`) showed that 90-99 % of those faults were
zram's: at the worst 2 s, 7372 faults of which 7270 from zram, 102 from storage; storage never over ~870 in 2 s.
zram decompresses in memory: that is swap doing its job, not the freeze of this morning (threads waiting on
storage). So q1-memguard now counts **storage faults**: major faults less the reads of `/sys/block/zram*/stat`
(exact with `vm.page-cluster` 0, a swap fault is one zram read; a swap-in from the swap file stays counted). Its
thrash rate is 700 a second (3 s average, under 200 MB): past the ~450 a second the heaviest healthy load gave.
Checked: idle 0-2 a second; a Chromium start on YouTube 333 a second at its peak, out of 10,164 major faults in all.
The two dips of the display to 25-27 fps in that hour came with the stream's buffers being imported again (a stream
reconfiguration), not with the memory peaks.

## 2026-12-12: a click in Steam's VR window: CPU 7 for the renderers' main threads

Goal (user): Steam twice as responsive, nothing visible changed, nothing that a Steam update breaks. Measured panels on
(brightness minimum), nobody wearing the headset, with a click timed from inside the page (`clicklat.js`: the click,
the first animation frame after it, the last DOM change before 800 ms of quiet, long tasks) plus the renderer main
thread's run and wait (`schedstat`). Home -> library ("View more in your Library") settles in 1.6-2.0 s, back to the
home in 2.0-2.9 s; the main thread runs 1.5-2.4 s of it.

Where it goes (Chromium trace and V8 CPU profile of SharedJSContext, whose renderer main thread hosts every Steam
window): React's work loop 1.5-1.9 s inclusive (Valve's components, `libraries~*.js` / `sp.js`), style recalcs ~0.5 s
on a back click (17-26 recalcs of a ~1,000-element page), V8 GC ~0.15 s, layout ~0.1 s, `getBoundingClientRect`
forcing layout 0.14-0.2 s. The DOM calls themselves (setAttribute, append/remove, listeners), wrapped and timed:
~0.25 s. Not levers, measured:

- **CPU clock**: the big cores pinned at their top (2.30 GHz) through two rounds: the same times. They already run
  there during a click.
- **V8 flags** (`--js-flags`, added to the browser process's command line by a test preload; renderers inherit it):
  `--jitless` made clicks ~40 % slower (so the flags arrive); `--always-sparkplug` and with
  `--no-lazy-feedback-allocation` 0-5 % faster, within the run-to-run spread. Not shipped.
- **Valve's `:root:has()` accent rules** rewritten in the VR window (docs 2026-12-05): no change of the settle time.
- **Accessibility** (Steam passes `--valve-enable-accessibility`): 1 ms a click in the trace.
- **LSE traps**: 3 of ~2,900 samples of Steam's main thread; the big cores 51-69 % busy over two clicks (not saturated).
- **Major page faults**: 0-3 a click once Steam has settled.

**What helped: the wait.** The main thread waited 350-820 ms a click for a CPU, behind Steam's own GPU process,
browser, compositor and raster threads (all on 4-7) and vrcompositor's real-time render thread (4-6). Interleaved A/B,
two rounds of two clicks per placement:

| renderer main thread / other webhelper threads | main thread wait a click | library | back |
| --- | --- | --- | --- |
| 4-7 / 4-7 (before) | 345-817 ms | 1.91-2.02 s | 2.21-2.89 s |
| 4-7 / 4-6 | 216-368 ms | 1.80-1.94 s | 2.03-2.18 s |
| 7 / 4-6 (kept) | 145-289 ms | 1.80-1.85 s | 1.89-2.07 s |

An animated box on Steam's VR page: 22.1-24.4 fps in both placements, vrcompositor 71.7-71.8 fps in both.
`q1-cpuset` (device/holo-cpuset.sh) now gives CPU 7 to each Chromium renderer's main thread and 4-6 to every other
webhelper thread; a renderer is recognised by its `Compositor` thread, and with none found (a later Chromium) all go
back to 4-7. Installed and checked again: wait 178-263 ms, library 1.79-2.01 s, back 1.89-2.06 s.

What is left is Valve's React on one A73 core at 2.3 GHz: halving it needs less work in Valve's code (not ours to
change) or a faster core.

## 2026-12-04 (evening): the GPU per frame, with 90 Hz in mind

At 90 Hz a frame has 11.1 ms instead of 13.9, so every fixed cost counts 1.25 times more.

- **Steam Link VR in a game (dashboard closed): GPU 54 -> 30 % busy.** The frames with no eye pass are composited by
  Monado too (docs/streaming.md, "The picture composited by Monado"): vrcompositor 4.87 -> 1.24 ms a frame, Monado's
  warp 2.70 -> 3.0 (3.67 at first; the cells below, then its inner cells drawn with the picture's taps alone).
- **Monado's warp skips the cells that show nothing.** ~16 % of each panel lies beyond the eye's render (the corners,
  past the lens' field): the warp read only its sampler's black border there, at full cost. The cells whose corners
  all lie beyond one edge of the frame's buffer for every channel (and of the head-locked overlays' when they show) are
  left out of the draw (185 of 1600 a half), and the pass clears to black: no stream 2.55 -> 2.50 ms a vsync, stream
  with the dashboard closed 3.67 -> 3.43, open 4.95 -> 4.83. Snapshots: the corners black as before (347.9k of 361.2k
  px in each, the rest the picture's own dark pixels), nothing left from earlier frames there.
- **The stream buffers packed: 64 -> 50 MB.** Composited all the time now, the four stream buffers (1024x4096, 16 MB
  each) stayed for the whole stream, where before they went 10 s after the dashboard closed. They hold only the rows
  the copy writes now (1024x3200: each inset's view holds just its tile): 14 MB less, the same GPU time (30 % busy in
  a game, the simulator) and 0 frames without a picture. Three buffers are not enough (docs/streaming.md).
- **Hidden area (open):** SteamVR's hidden area mesh (`HiddenArea(0.00%)` in both vrcompositor logs: the headset's and
  the PC's for the vrlink headset) would let vrcompositor, and maybe the PC's games through vrlink, skip what can't be
  seen through the lens. With the lens model, the eye's render lies wholly within r = 1.0 (tangent units, before the
  lens' scale: the end of its distortion table); only a visible field smaller than that would leave anything to skip
  (r = 0.8: 27 % of the render). How far the eye sees is for a worn test (docs/todo.md, `q1rings`). A test driver that
  declared four corner triangles (4.5 %): the headset's vrcompositor took them (`HiddenArea(4.50%)`), the PC's SteamVR
  still said `HiddenArea(0.00%)` for the vrlink headset in a real stream: vrlink does not pass it on, so only the
  headset's own passes could gain from one.

## 2026-12-04: a profile without a stream, and two of our own services

Panels on (IGNORE_PROX drop-in, brightness 2), nobody wearing the headset, GPU at 710 MHz, the dashboard shown and
still, no stream. GPU 65 % busy: vrcompositor 6.4 ms a frame, Monado's warp 2.55. CPU 38 % of the 8 cores: Meta's
trackingservice 124 % of a core (IOTcam 73 %, CtrllrCam 19 %), vrcompositor 78 % (its RenderThread 57 %: ~7.9 ms a
frame), monado-service 25 % (its warp thread 12 %), vrserver 20 %. Memory: 878 MB available, Steam's three
steamwebhelpers 405 + 303 + 135 MB (PSS), vrcompositor 171, SteamVR's vrwebhelpers 230 in all.

- **q1-hangwatch held 48 MB of locked RAM.** It locks its memory (`mlockall`, current and future) so it still runs
  when the disk stalls. `/proc/<pid>/smaps`: two 8 MB thread stacks and an 8.3 MB one (the readers of kernel stacks:
  glibc's default stacks, all faulted in by MCL_FUTURE, and kept by glibc for the next thread) and a 9 MB malloc
  arena. The readers get 256 KiB stacks and malloc one arena: 14.9 MB locked after a restart.
- **fakelogd took 4.8 % of a core** (`/proc/<pid>/schedstat`) for ~180 log lines a second (most of them the
  controllers' tracking errors while they are off), at ~9 us of work a line measured in a loop: woken for each line,
  it ran cold each time. Reading the socket in batches 20 times a second: 2.3 %; 5 times a second: 1.6 % (the lines
  reach the journal up to 0.2 s later; the queue, `net.unix.max_dgram_qlen` 512 on this kernel, holds far more). The
  map events' regular expression (24 us a line) now runs only on lines that hold one of its words.

## 2026-12-05: two whole-system freezes under a heavy desktop load

User, worn, twice that morning: desktop mode with Konsole, KDE's System Monitor, Steam's pages browsed, the room view
on; the headset lifted onto the forehead and put back: the dark blue of a stopped tracking (trackingservice froze at
11:20:26, Monado logged "Meta tracking stopped") and no recovery, ssh gone; a hold of the power button brought Meta's
system back. After the reboots the same load (both apps, Steam, the room view, a stream) did not freeze again, but
the headset was slow, with micro-freezes of trackingservice and now and then vrcompositor.

What the memory log shows of such a load: it thrashes at ~300 MB available (MemAvailable 283-350 MB, major faults
and direct reclaim climbing) for minutes without falling further, so q1-memguard (which ends the biggest app at
80 MB available, or 200 MB with 2000 major faults a second) never acts. The user does not want apps killed earlier:
the load has to hold. Not found yet: what the last seconds before the freeze looked like (the capture of that boot
was not running; one runs on `/userdata` during tests since, docs/todo.md).

## 2026-12-05: a click in Steam's VR window, where the time goes; Steam's webhelpers on CPU 7 too

The user: changing tabs in Steam or opening the quick menu is "just too slow". Measured on Steam's VR window, a click
from its home to the library ("View more in your Library") and back, sent over CDP; per click, the renderer's main
thread (it runs the JS and the layout of every Steam window), its CPU and run-queue wait from `schedstat`, the most
stable measure found (the time to the first new frame swings 0.7-1.9 s from one click to the next):

- **Panels on, the main thread runs 1.5-2.3 s and waits 0.5-1 s a click** (panels off: 1.3-1.8 s and 0.2-0.3 s: the
  test without the panels on underestimates both). Big cores at 2.0-2.3 GHz on average over the click.
- Where its time goes (Chromium trace, 1.5 s after a click): JS ~0.8 s of self time (Valve's React; V8's compiler only
  ~28 ms, so not bytecode flushing), style 0.27-0.38 s, layout and paint ~0.1 s, GC ~60 ms, script source
  decompression (`ParkableStringImpl::Decompress`) ~80 ms. Only the VR window restyles; the bar, footer and menus
  stay idle.
- In the JS (V8 sampling profile): the library's hook that collects every scroll ancestor of an element and reads
  `getComputedStyle` twice for each (library.js) 140-280 ms, the collection filter (`MatchesImpl`) 50-70 ms,
  `getBoundingClientRect` forcing layout in React's commit ~100 ms. Valve's code: nothing to change from outside.
- **Valve's 70 `:root:has(...)` rules** (the accent colours of sp.css: `:root:has(.<theme box> > div[data-accent-color=
  ...])`) make every style recalc, even of 7-70 elements, cost 15-75 ms: rewritten in place as `:root[data-q1hN]`
  with the attribute kept by script, those recalcs take 4-8 ms and a click's style time drops ~30 %. **Not shipped:**
  sp.css (21.5k rules) is shared by every Steam window, and editing its rules in one window makes Blink copy them for
  that window: +5-9 MB of Blink heap per window (memory-infra dumps), ~10 windows. To do it without the copies, sp.css
  would have to be rewritten once where it is loaded (docs/todo.md).
- **The click sound costs the audio path ~0.5-0.65 s of a big core**: PipeWire's data thread, 68 % of it in WebRTC's
  echo canceller (`perf`). The canceller runs whenever anything plays, recorded or not: in monitor mode the module
  runs it as soon as its capture and reference streams both get data, and their passive links still run whenever
  the output plays for someone else (PipeWire 1.4.9's module-echo-cancel.c; unlinking the microphone did not stop it).
  The same holds for a game's sound during a stream. Since then the canceller runs only while something records the
  microphone (`quest1-aecgate`, docs/audio.md): 769 -> 113 ms of PipeWire's data thread for a click.
- **Who takes the CPU from the main thread:** vrcompositor's real-time render thread (~80 % of a core during a click),
  Monado's vsync thread, PipeWire, Steam's own GPU process and browser (0.4-0.9 s each a click, for the frames of the
  transition), all on CPUs 4-6 that Valve's `taskset 0x7c` leaves Steam. **Steam's webhelpers now get CPU 7 too**
  (`device/holo-cpuset.sh`): A/B interleaved, 8 clicks each, the main thread 2.09 s run + 0.67 s wait -> 1.96 + 0.50
  a click (-0.3 s, -11 %), Steam's GPU process waiting less too; ksoftirqd/7 (the Wi-Fi's receive work) at nice -10
  so Steam does not delay it. nice -10 on the main thread on top: ~0.05 s less wait, not kept (what is left of the wait
  is real-time threads, which nice does not touch).

## 2026-12-20: move Steam's sign-in background without repainting it

The full-screen background described below also costs CPU with the dashboard open. On the sign-in
page, Steam animates the background position of a 1280×720 section, alternating direction every
60 s. Chromium repaints it as the position changes. With the panels off and the dashboard visible
to CEF, letting that animation run took 222 and 234 % of one core across the web helpers. Moving
a separate layer instead took 159 and 169 % (development build, two seconds each).

`src/q1qam/inject.js` checks the main overlay on its existing rescan. For that animation, with
the 1920×1080 image at 160 % and an unused `::before`, it puts the same background on the
pseudo-element and changes the effect on Steam's animation. The travel of 768×432 CSS pixels is
37.5 % of the 2048×1152 layer. The clock, direction and off-head hold stay on the original
animation. Reinjection restores the original effect.

Quest 1, same Steam session, dashboard open, no stream, panels on at brightness 2 via the volatile
Monado bench override. Ran the injector's pan functions over CDP, switching back to the original
between samples. One A/B/B/A close to Steam startup, 1.25 s settle then 3 s of Chromium tracing
(`cef,viz,gpu.capture`, as in tools/headset-dev/cdptrace.py) each. Paint rate and spacing use the
ends of all CEF `CefRenderWidgetHostViewOSR::OnPaint` events. CPU is the sum of web-helper ticks
over elapsed time and GPU is the whole device's `gpu_clock_stats` delta.

| | Original | Transform | Transform | Original |
| --- | ---: | ---: | ---: | ---: |
| Web helpers, % of one core | 178.5 | 149.6 | 150.6 | 173.8 |
| CEF paints/s | 32.78 | 36.32 | 36.03 | 33.14 |
| Paint interval p50, ms | 28.64 | 26.66 | 26.31 | 27.39 |
| Paint interval p95, ms | 50.33 | 43.63 | 44.18 | 51.15 |
| GPU busy, % | 62.0 | 67.5 | 69.5 | 60.6 |

GPU busy rose as more paints completed. Across the window Monado reported 71.8 fresh frames/s,
zero late commits and zero never shown, with 1538 queued. This does not measure input latency,
individual overlay presentations, sustained power or performance in the signed-in library.

Compared the page at 0, 30, 60 and 105 s on the sign-in error screen, panels off, with the
off-head hold active. Compared every seventh RGBA byte of decoded 1920×1080 CDP captures on the
headset. Maximum absolute difference 2/255, mean 0.060–0.071 levels. No captures saved. No
in-headset visual check. After removing the bench override, SteamVR hit its service start limit
on restart and was started through the shared lock after clearing that failure.

## 2026-12-20: Steam kept painting its background with the panels off

On a Quest 1 left on the offline Steam page after setup, `steamwebhelper` took nearly two cores
while `vrcompositor` took 3 % of one. Steam's main VR window still counted as visible to Chromium.
Its one animation moved the background of a 1280x720 section in a 60 s loop. Holding that animation
alone over CEF took the web helpers from 186 % of a core to 21 %, then back to 187 % on release.

`q1qamd` uses its existing connection to Steam's shared UI context. While Monado reports both
unworn and panels off, and there is no spectator or active stream, `inject.js` sets that animation's
playback rate to zero. It matches the main overlay, a full-window section, the duration, infinite
repeat and only background position keyframes. No CSS names to track across updates. It checks for
put-on every 100 ms while holding the background and renews the hold every 2 s. The page releases it
on its own after 5 s without a renewal.

Same boot, same Steam and SteamVR processes, no stream, panels off throughout. Three 3 s intervals
per version. Sum of user and system ticks from `/proc/PID/stat` for all steamwebhelper processes
and busy ticks from `/proc/stat` (excluding idle and I/O wait), divided by elapsed time. Only
the quick-menu helper was restarted.

| Measurement | Original | With the hold |
| --- | --- | --- |
| Steam web helpers, CPU ms/s | 1903, 1877, 1866 | 204, 212, 201 |
| Whole system, busy cores | 3.68, 3.49, 3.57 | 2.26, 2.30, 2.19 |

Cross-check using a private panel flag for the helper only: the animation advanced again within
15, 28 and 85 ms of clearing it. The web helpers went back to 1881–1948 CPU ms/s. The big cluster
averaged 434–635 MHz while held and 1847–1868 MHz when released in two short pairs. Some processes
took more CPU time at the lower clocks (`vrserver` about 15 % against 7 %). Stopping the helper
restored playback in 4.94 s. The installed helper's main thread used 5 ms/s over 4.56 s and its RSS
stayed at 20776 KiB. No worn, stream or battery-life measurement. A page without this animation is
left alone.

## 2026-12-05: idle, our services: q1apps, q1-ptprovider, q1-pairing, q1-hangwatch

`q1apps` (the overlays of the apps Steam starts, src/q1desktop) took 2.8 % of a core with no app open: its loop ran
every 16 ms, and each round polls SteamVR through vrclient's IPC, whose atomics the kernel emulates (2026-11-30
section). It now waits 100 ms a round while no app is open and no Remote Play session runs (X events still wake it
at once): 0.4 % of a core. Checked: a window opened on Steam's display (`xmessage`) was shown as its overlay at once
and the loop went back to 60 rounds a second while it was open. Later the same night, measured with `schedstat`
(exact, where the first figures were scheduler ticks): 10 rounds a second still cost 12 ms of CPU a second, 1.1 ms a
round, nearly all of it in SteamVR's IPC (a `PollNextEvent` round traps ~600 atomics). With no app a round only drains
SteamVR's events (a quit, the parked overlays') and looks for a Remote Play session once a second, so it now waits
500 ms: 2.0 ms a second. Checked again: an `xmessage` on Steam's display shown as its overlay 13 ms after it mapped,
~74 rounds a second while open, ~3 after it closed.

`q1-ptprovider` (the room view's camera frames, src/camtap) took 4.6 % of a big core with the room view off: to keep a
recent frame ready for when it turns on, it replaced it twice a second, each time with the whole composite (`perf`:
`RenderComposite` + `DynRun` 88 % of its samples). Now every 1.5 s (still under the 2 s after which it disables the
room view's data), and a round whose frame could not be written is tried again at the next frame set instead of 1.5 s
later: 1.8 % of a core. Checked: no disable/enable in its log; the room view turned on took its frames at once (the
provider back to a composite per frame set, 39 % of a core while shown). The ready frame is up to 1.5 s old instead of
0.5 when the room view turns on, for the frame or two before the next one.

`q1-pairing` (Steam's Add controllers page, src/q1pairing) read its SteamVR mailbox 20 times a second, ~0.27 ms of CPU
a round (SteamVR's IPC): 6.0 ms a second. Now 10 times: 3.3 ms; a request sent with `vrmailbox` was answered as before.
It also resent its unchanged state every 5 s and logged it each time (12 journal lines a minute): only changes and
failed sends are logged now.

`q1-hangwatch` scans the stat file of every thread (~1070) every 5 s at SCHED_FIFO 1, so the whole scan is time taken
from every normal thread at once. It now keeps the files as bytes and parses only the threads its checks use (D and
real-time threads): 15.3 -> 11.7 ms of CPU a second (schedstat, 60 s each, same boot), a scan ~76 -> ~58 ms with the
cores at idle clocks.

## 2026-12-05: the driver's two loops slowed: its controller thread while not worn, its frame loop always

With the headset put down (panels off, controllers asleep), `thr.py` over 20 s: the driver's controller thread
(`quest1 ctrl`, src/steamvr-quest1/controllers.cpp) 7.8 % of a core, and Monado's busiest thread 12.6 %: an IPC
client thread (`perf`: `ipc_server_client_thread`, nearly all socket syscalls and epoll), serving the controller
thread's ~5 IPC calls a tick at 90 ticks a second for nobody. The thread now ticks 10 times a second while Monado's
`/tmp/quest1-unworn` exists (the proximity sensor uncovered; never with `QUEST1_IGNORE_PROX`), and its periodic jobs
(knobs, calibration, simulated presses, the profile log) go by time instead of tick counts. Put down: `quest1 ctrl` 7.8
-> 1.1-1.2 %, Monado's IPC thread 12.6 -> 7.7-8.1 %. The flag removed by hand (as Monado does at a put-on): back to 8.3 %
and 13 % at once, the driver logging `proximity: worn`; put back, 1.1 % again. A put-on reaches the thread within its
0.1 s sleep, while the panels are still powering up.

The driver's OpenXR frame loop (`quest1 frames`, driver_quest1.cpp) went on at 72 Hz too: `strace` of the thread, ~12
IPC round trips to Monado a frame (wait, begin, end and their replies: 835 `sendmsg` a second), 715 context switches a
second, 5.8 % of a core, for 0 frames through it (vrcompositor reaches Monado through the direct path, at the 9 fps the
layer holds it to). With Monado's `/tmp/quest1-panels-off` there and no stream (the layer's `/tmp/quest1-streaming`
older than 3 s) it now sleeps 7 refresh periods after each frame: one frame every 8, as the layer and Monado do then.
Put down: `quest1 frames` 5.8 -> 0.9 % and Monado's IPC thread 7.7 -> 2.9 %, vrcompositor still 9.0 frames a second
in Monado's log. With `/tmp/quest1-streaming` touched every second (as the layer does during a stream) the loop went
back to 72 frames a second (711 slices a second against 106), and down again 3 s after the last touch. Together with
the controller thread, 22 % of a core less with the headset put down.

Worn it is the same loop for nothing: with direct scanout (the default) vrcompositor's frames reach Monado through the
compat layer, and the driver logs `0.0 SteamVR frames/s shown` with the panels on and vrcompositor at 71.8 fps. So
the loop now also takes one frame in 8 after a second without a frame through it; a frame that comes (no direct path)
brings it back to every period at once. Panels on (IGNORE_PROX, brightness 2), dashboard shown, same boot: the loop
739 -> 107 slices a second, Monado's IPC thread 7.4 -> 5.4 % of a core, `quest1 frames` 3.7 % -> out of the top list;
vrcompositor 71.8 fps and Monado 71.8 warped in both, no late commit, the controllers' input focused (xrSyncActions
0) after the start as before. Stream simulator (45 s, dashboard shown, three runs new and one old): 71.4-71.9 fps in
all; frames shown a period late 35 / 18 / 105 against 128, packet stalls 145 / 78 / 7 against 82: run-to-run noise.

The other idle costs looked at the same night, left as they are: Meta's trackingservice (~1 core: IOTcam 69 %,
CtrllrCam 21 % for controllers that are asleep, on CPUs 0-3; it stops in standby, docs/todo.md), vrcompositor's render
thread at 9 fps (10-11 %, diffuse), fakelogd (1.6 %, already batched).

## 2026-12-05: vrcompositor at 2 frames a second with the panels off

With the headset put down, the layer still let vrcompositor render 9 frames a second (one every 8 periods), which no
one sees: with the panels off the layer commits none to the display. vrcompositor alone took 196 ms of CPU a second
(its render thread 115 ms, ~13 ms a frame at idle clocks), plus the layer's and the driver's threads that each frame
wakes. The layer now holds it to 2 frames a second (`QD_IDLE_PERIOD_NS`, quest1_display_present.c). The held frame
looks every 50 ms for whether Monado removed `/tmp/quest1-panels-off` (it does before it powers the panels), or for a
stream, and then goes at once. Removing the flag by hand 8 times, vrcompositor's render thread ran again 9-53 ms
later (`schedstat`), where a held frame waited up to 111 ms before.

The driver's pose thread (`quest1 poses`) publishes a located pose 250 times a second while vrcompositor has not
presented for 0.2 s (start-up, virtual display). At 9 frames a second that never happened; at 2 it did, most of the
time: the thread went from 233 to 466 slices a second, and its IPC rounds took Monado's IPC thread from 31 to 57 ms of
CPU a second. With the panels off and no stream, the gaps between frames now get a pose every 100 ms, which is about
what SteamVR got from the 9 frames a second before.

Put down, same boot, `schedstat` over 10 s:

| | 9 fps | 2 fps |
| --- | --- | --- |
| vrcompositor | 192 ms/s | 73 ms/s |
| vrserver (with the driver) | 146 | 147 |
| monado-service | 84 | 78 |

That is ~12.5 % of a core less. SteamVR's logs show no warning, and Monado's log shows vrcompositor at 2.0 fps.

## 2026-12-05: vrclient's upload ring in 1 MiB runs, taken back 1/8 behind (kernel)

kernel/kgsl-lazy.patch backs vrclient's 256 MB upload ring in Steam's browser process on first CPU touch. Two changes,
tried with `fastboot boot` and measured A/B on the old and the new kernel. The bench was a CSS animation (a 600x400 box
moving and changing colour) put on Steam's VR page over CDP, which keeps the browser's OnPaint running:

- **Runs of 256 pages instead of 16.** Each run that gets memory costs a GPU unmap with a TLB invalidation, a map per
  page and a CPU zap of the run taken back: with 64 KiB runs that was ~128 faults per 8 MB page frame. The run's
  arrays (2 KiB each) are static under the patch's mutex instead of on the fault path's stack.
- **Pages taken back 1/8 of the ring behind the writer, not 3/8** (32 MB behind: four 8 MB page frames).

| browser process, page animated | old kernel | new kernel |
| --- | --- | --- |
| main thread samples under `kgsl_lazy_*` (`perf -g`, 10 s, two runs) | 15.2-15.6 % | 0.0 % |
| the ring's resident memory (`smaps` Rss of the `/dev/kgsl-3d0` mapping) | 112 MB | 59 MB |
| process RSS after the bench | 420 MB | 354 MB |

The main thread is saturated during the animation (~100 % of a core), so the time it no longer spends faulting goes to
painting. On the click bench (`freqclick.sh`, 8 clicks) the browser's CPU a click did not change (670 / 672 ms): clicks
paint few frames. Three snapshots of the animated page in the dashboard showed it whole: the box moving and changing
colour, no black band (a run taken back while the GPU still read it would show one). dmesg had no KGSL fault in the ring.
One GPU page fault does show at each SteamVR stop, but it came on the old kernel too (8 lines against 3) and at an
address outside the ring (docs/todo.md).

Later the same day, user, worn: "half of the left controller is invisible". vrcompositor's ring is a lazy one too, and
at SteamVR's start it takes a burst of uploads (skyboxes, the controllers' 2048x2048 textures, 16 MB each): more than
32 MB went in before the GPU had copied the left controller's texture, its run was taken back, and the GPU copied
the scratch page's zeros. Checked by a test build of the layer with vrcompositor's ring not lazy: the controller whole.
The distance alone is not what makes a run safe to take: its age is. Each 1 MiB run now keeps the time it got its
memory, and a run is taken only if that was over a second ago, trying 1/8 of the ring behind the writer, then 2/8, ...
7/8; none old enough: the new run gets new pages. A burst is never taken from, and Steam's webhelper ring stays near
what a second of its uploads fills. Checked: booted on it, the left controller whole with vrcompositor's ring lazy
(user, worn).

## 2026-12-05: the stream's vrlink process, where its CPU goes (simulator)

`perf -g` of the simulator's vrlink (tools/headset-dev/streamsim.cpp, 12 s), with kernel frames resolved from
kallsyms and grouped by system call: the decoder's V4L2 ioctls 23 %; the shim's picture sample for the flash
diagnostics (`q1dec_client_frame_sample`) 19 %; reads of `/proc/self/status` 13 %; writes to SteamVR's log file 4 %.

- **The picture sample** reads 640 points of each new picture with a `writev` into a pipe, so that a buffer unmapped
  meanwhile gives an error instead of a crash. The kernel's cost is per piece, not per byte: each one is checked by
  hardened usercopy (`pfn_valid`, a memblock search, 11 % of all the process's samples on its own). It now reads 160
  runs of 8 bytes: more of the picture for a quarter of the pieces. The `writev` went from ~335 to ~106 samples of the
  ~1790 (1477 after), ~19 ms of CPU a second less while a stream runs. No black or green picture was reported on the
  test stream, as before.
- **SteamVR's client in vrlink logs three errors for each submit** in the simulator (`No GPU timing Vulkan device in
  CVRCompositorSharedTextures::BeginGPUTimingCommandBuffer`, `Invalid command buffer in ...FinishOpenCommandBuffer`,
  `No Vulkan command buffer open in CGpuTiming::MarkEvent`): ~190 lines a second to `vrclient_vrlink.txt`, each with a
  read of `/proc/self/status`, ~20 % of the process's CPU. The real vrlink makes a Vulkan device of its own, so the
  errors may come from the simulator alone; both log files on the headset are from simulator runs. To check after a
  real stream (docs/todo.md): in a one-hour stream that rate would be ~80 MB of log.
  Checked with a real stream from the PC (2026-12-05): none (the count stayed 0 over 20 s of stream). The simulator's
  vrlink only.

## 2026-12-05: a real stream, with the headset on USB

A real Steam Link VR stream (PC SteamVR, the headset put down, the dashboard open, 72 fps), `schedstat` over 20 s:
the system 4.3 cores busy, of which trackingservice 0.93, vrlink 0.53, vrcompositor 0.50 (its RenderThread 0.39),
the USB controller's bottom half (`dwc_bh_worker`) 0.39, Steam's renderer 0.25.

- **On USB, the stream comes in twice.** vrlink's multi-link sends every packet on each link: `usb0` and `wlan0` each
  received 109 Mbit/s, 12,800 packets a second, the same counts to the packet. vrlink's USB receive thread took
  214 ms/s (7,400 wake-ups a second, `perf`: mostly the network stack's softirq run in its context and the copies),
  its Wi-Fi one 120 ms/s (1,000 wake-ups: the Wi-Fi driver hands ~13 packets at a time), and the USB gadget's
  bottom half 389 ms/s. Without the cable (the user's case) only the Wi-Fi copy is there: measurements of a stream
  with the headset on USB overstate the receive side by ~0.6 of a core. The USB link stays allowed (multi-link wants
  it, docs/streaming.md).
- **The dashboard's pointer costs Steam a frame per compositor frame.** With the dashboard open, SteamVR sends Steam's
  VR page a mouse move at each frame vrcompositor composes, also when the pointer does not move (the headset on the
  table: the same point, 642,118): ~117 a second during the stream, 4 a second at the 2 frames a second of the idle
  path. Each costs Steam's renderer ~1.8 ms of input handling (Valve's React hover code) and a 3.2 ms main frame
  (Chromium trace: `OnHandleInputEvent`, `BeginMainFrame`), ~0.28 of a core for nothing visible. SteamVR's and
  Steam's behaviour; the events reach Steam inside SteamVR's client library, where we have no hook of our own.

## 2026-12-05: q1trackd at 50 updates a second while not worn; a futex to Monado, not kept

q1trackd's publishing thread (src/q1track, real-time) took 45 ms of CPU a second with the headset put down: 500 updates
a second, ~90 us each at idle clocks (`perf`: spread over libossdk's head and controller state, the room code and
locks). Nobody sees a frame while the proximity sensor is uncovered, so while Monado's `/tmp/quest1-unworn` exists
(looked at every 20 ms) it now publishes 50 a second: 47.7 -> 12.0 ms/s, and Monado still logs every update ("500 poses
in 10 s"). Removing the flag by hand (5 runs; Monado only makes it when the headset is taken off, so the test made it
again after each run), q1trackd was back at 2 ms between updates 7-37 ms later. room_track's jump test (5 cm or 4
degrees off the head's own motion, written for 2 ms) still holds 20 ms apart: going that far off course in 20 ms would
take ~250 m/s2 or ~350 rad/s2.

Monado's reader of that memory (`Quest1 Meta trk`) polls it every 1 ms: ~920 wake-ups a second, 37-39 ms of CPU a
second. The obvious fix was tried first: q1trackd wakes a futex on its seqlock word after each update, and the reader
sleeps on it (3 ms at most). The reader went to 501 wake-ups a second but only 37 -> 35 ms/s, and q1trackd went from
45.5 to 66 ms/s (the wake of a real-time thread on another core: 40 % of q1trackd's samples were in
`_raw_spin_unlock_irqrestore`). That is ~18 ms/s more in all, so both were put back. With q1trackd at 50 a second the
reader still costs 34 ms/s, so the cost is in its wake-ups, not in the poses.

The reader now sleeps until the next update is due instead (quest1_hmd.c, `meta_wait`). q1trackd runs on a fixed
schedule: 1.79-2.53 ms between updates at 500 a second, 19.75-20.31 ms at 50 (8 s each). So the reader takes the
period from the updates it reads, rounded to a millisecond: a shorter one is taken at once (put on), a longer one once
it is seen twice. It sleeps until the last update's time plus the period plus a margin, then looks every 0.25 ms. The
margin grows by 50 us when the update was not there yet at its due time, and shrinks by 10 us when it was. With the
headset put down the reader went from 34 to 3.7 ms/s (58 wake-ups a second). With the flag removed (500 a second) it
went from 37-39 to 25-27 ms/s (533 wake-ups a second), and Monado logged 5000 poses in 10 s. `strace` of the thread
showed one sleep of ~1.8 ms per update. Each pose is also read sooner after it is published, where the 1 ms poll read
it 0.5 ms late on average.

## 2026-12-05: the room view, with and without a stream; SteamVR's UI during a stream

- **Room view alone** (no stream, panels on, GPU at 710 MHz): GPU 52 % busy, vrcompositor 4.66 ms a vsync, Monado
  2.55. Nothing to win there first.
- **Room view under a keyed stream** (simulator, dashboard closed): vrcompositor 8.6-9.1 ms, Monado 4.5, GPU
  saturated, ~70 fps (was 12-12.5 ms a frame and 48-60 fps worn before the stream was composited by Monado,
  docs/streaming.md). Still no margin. Each draw group skipped live (test build of the layer): the two geometry
  overlays of the system layer (`distort_geom_ps` / `_reflect_ps`, 144 and 6 indices) cost ~3 ms (vrcompositor 8.6 ->
  5.7 ms a vsync, 71.3 fps), but they are visible: skipped, 43 % of the eyes' pixels change, a large area in the middle
  of each eye. The other groups (room view, bounds lines, the dashboard's quads, a downsampling chain of 10 small
  passes) were lost in the saturation (frame rate moving 50-71 between windows): no lever found there yet.
- **SteamVR's UI (vrwebhelper) at ~2.4 ms of GPU a vsync while a stream runs with the dashboard open**: the dashboard
  opened over a running app focuses its Resume button, whose focus ring blinks (`gamepaduibutton_Blinker`, 1.2 s x
  20 iterations): a compositor-side CSS animation, 52 overlay frames a second for 24 s (Chromium trace over the
  debugging port: 168 OnPaint in 3.2 s for 10 main-thread paints). Valve's look and it ends by itself: not a lever.

## 2026-12-05: Monado's warp mesh, one rotation a vertex

Monado's vsync thread (warp + commit, real time) took ~15 % of a big core with the panels on and the dashboard shown;
`perf`: `warp_build_mesh` 22.7 % of its samples, `warp_vertex_masks` 11 %. The mesh is the re-projection, rebuilt
every vsync before the warp is submitted, so its time delays the commit: 0.35 ms a vsync with the big cores' clock
high, 0.9-1.0 ms with it low (Monado's own `mesh` figure; the commit's time doubles at the same moments). Per vertex
and colour channel it rotated the view direction with a quaternion and divided three times. Now: the row's rotation
as a matrix, and since the three channels' directions only scale x and y (the lens' chromatic scales), one rotation a
vertex and three multiply-adds and a division a channel; the head-locked overlays' masks (their mesh never moves)
are made with that mesh instead of every vsync. Same cells drawn (1415 of 1600 a half); the matrix and the
quaternion rotation agree to 1e-15 (10,000 random cases). `warp_build_mesh` 22.7 -> 14.3 % of the thread's samples,
`mesh` 0.92-0.98 -> 0.68-0.80 ms in the low-clock periods (0.35 -> 0.30-0.38 in the high ones), the thread
~15 -> 13-14.6 % of a core.

## 2026-12-05: the render pass merge's validity bits, a byte at a time

The render pass merge (`quest1_rpmerge.c`) keeps a bit per byte of each buffer it shadows, and set and checked them
one bit at a time: rm_redirect, which runs them, was the layer's top symbol on vrcompositor's render thread. They now
handle whole bytes (`memset`) and 64-bit words between the range's ends. A/B on one boot, panels on, dashboard shown,
no stream, `perf` of the render thread 3 x 8 s each: rm_redirect 0.9-1.5 -> 0.3-0.4 % of its samples, the layer as a
whole 8.0-8.7 -> 5.8-6.0 % (~0.3 ms of CPU a frame on the thread whose CPU time is frame time); merges the same (7.2k
passes in 5 s, no split), 71.9 fps.

## 2026-12-04: the layer's lookups on vrcompositor's render thread; Monado's output sets

- **The layer's share of vrcompositor's render thread** (`perf record -t`, 8 s, no stream, dashboard shown): 13 % of
  its samples (~1 ms of its ~7.9 ms a frame; the rest vrcompositor 21 %, the Adreno driver 21 %, libc 21 % (its
  `memcmp` called by vrcompositor), vrclient 11 %, the kernel 9 %). vkCmdCopyBuffer looked up its source in a
  4096-entry array of bound buffers, twice, and its memory in a 1024-entry array of maps, all scanned whole; every copy
  and update scanned the 256-entry table of 32-bit index ranges (empty but for the room setup's meshes). Hash tables
  now, and the empty table skipped: 8.3 % of the samples, ~0.4 ms a frame less on the thread whose CPU time is frame
  time.
- **Monado's warp output sets: 3 instead of 4** (19.6 MB). A test build counted how many sets commits held whenever
  the warp asked for one (4 x 10 s, with and without the stream simulator, the GPU saturated): never more than two.

## 2026-12-03 (morning): Steam's VR page: the browser's upload swizzled every pixel

Panels on, nobody wearing the headset, dashboard shown, a box animated on Steam's VR page (`pagebench`), stack
otherwise as on main. New tool: a Chromium trace of all of Steam's CEF processes through CDP's browser target
(`Tracing.start`, 4 s; the trace holds page URLs, so it stays on the headset), plus `perf` per thread.

**Fewer page frames reach the overlay than the page draws.** The page's requestAnimationFrame says 17-22 fps, but the
GPU process copies out (`CopyOutput`) and the browser paints (`CefRenderWidgetHostViewOSR::OnPaint`) only 12-13 frames
a second: Chromium drops the rest. A frame's path: the display compositor draws, the capture's readback waits for the
GPU (Steam's context is below vrcompositor's: ~45 ms from the capture's start to its result), then the browser's
OnPaint takes **52-55 ms** on its main thread (busy 70-76 %).

**The upload into the overlay texture went through Mesa's per-byte swizzle.** `perf` of the browser's main thread:
35-40 % of its samples in one byte loop of libgallium (Mesa's generic 4-byte swizzle), called from steamwebhelper's
`glTexSubImage2D(GL_BGRA)` of the whole 1920x1080 frame into a texture it makes with
`glTexImage2D(GL_RGBA, ..., GL_RGBA, GL_UNSIGNED_BYTE, NULL)`: Mesa (llvmpipe) chooses the storage of an unsized
format from the format given there, so R8G8B8A8, and every BGRA upload is converted byte by byte.
`src/memtrim/quest1_overlayupload.c` (in the library Steam already preloads) wraps `SDL_GL_GetProcAddress`, which
steamwebhelper takes its OpenGL functions from, and gives such textures `GL_BGRA` as the format of their absent data:
same texture for OpenGL, B8G8R8A8 storage, plain copies. vrclient's `glGetTexImage(GL_RGBA)` of it now converts with
Mesa's NEON path. A/B, same boot (three runs each, Steam restarted between): OnPaint 52.0 / 54.3 ms (65 in the run
right after Steam's start) -> 45.6 / 45.8 / 44.0 ms; browser process 51-53 -> 44-45 % of a core; frames painted
12.0-12.5 -> 12.4-14.8 a second; vrcompositor 71.5-71.8 fps in all. Colours: a red, then blue box on the page counted
in vrcompositor snapshots, the same counts with and without (no red/blue swap).

What OnPaint still spends (browser main thread, after the fix): steamwebhelper's copy into the texture 22 % plus
11 % of page faults on Chromium's shared memory of the frame; vrclient's `glGetTexImage` 15 %; vrclient's
bottom-up row copy into its upload ring 19 % plus 21 % in the kernel's kgsl-lazy faults of that ring
(`kgsl_lazy_populate` / `take_behind`: IOMMU unmap and map, page table zap, 64 KiB at a time).

**The GPU process's main thread** (busy 73-86 %): ~13 `FinishPaintRenderPass` a frame at 2.6 ms each, `CopyOutput`
~10 ms, and 15 % of its CPU samples in the kernel zeroing and flushing an 8,355,840-byte (1920x1088x4) allocation
the Adreno blob makes every frame (kgsl usage `vk_cmdbuffer`, from inside the driver, not through
`vkAllocateMemory`: 112.8 MB/s). Without `QUEST1_VKSHIM_NO_MUTABLE` it is gone (6.3 MB/s of allocations): the blob
stages each transfer out of a UBWC-compressed image (here Chromium's readback of the 1920x1088 root image) through a
new buffer. Fixed the same day in the Steam shim (`CmdCopyImageToBufferNoMutable`, quest1_vkshim.c): such a readback
goes through an uncompressed image the shim keeps, filled by a same-size `vkCmdBlitImage` (a `vkCmdCopyImage` into
it made the blob allocate the same staging buffer; the blit does not). A/B on one boot (two page benches each, Steam
restarted between): the 8 MB allocations gone; `CopyOutput` 10.6 / 12.0 -> 3.3 / 3.2 ms; the GPU process's main
thread busy 87-88 -> 69-70 %, kernel samples on it 20 -> 7 %; Steam's GPU batches unchanged (20-22 ms each, 43-63 %
busy in both); page frames painted 12.3-13.1 -> 12.7-13.3 a second (the GPU still bounds them); colour check the
same; no new GPU fault.

**Change-to-overlay latency** (`e2elat.py`: a band on Steam's VR page changes colour over CDP, the compat layer in
Steam's browser process logs when vrclient's upload of a frame carries it; 30 changes, page otherwise idle):
median 129 ms, p90 152, 104-169 with the committed shim; 126 / 144, 99-165 with the readback change. A run in the
first minute after Steam starts gives a median of 370-416 ms. The probe works only when Steam is restarted after
the layer is installed (it runs in the browser process).

**The GPU time of Steam's own frame** (same day, afternoon; Steam's VR page with a box animated):
- No MSAA to drop there: every render pass of Steam's GPU process has one sample (shim trace;
  `--gpu-rasterization-msaa-sample-count=0` already set).
- Measure: with the panels on, Steam's batches are preempted by vrcompositor, so batch lengths and "busy" shares
  include the other contexts' work (a CSS A/B gave 41-52 ms "per drawn frame" for the same page). With the panels off
  (vrcompositor at 9 fps), Steam's batches run nearly alone: **one page frame is a 14-16 ms batch** (median of three
  2 s kgsl traces, three rounds), and the page then draws ~36 fps (30 drawn by the display a second).
- CSS that changes no pixel, injected over CDP: the full-page element with an identity backdrop filter
  (`blur(0px) brightness(1) saturate(1)`, opacity 0, only while no inline style is set) and the library tiles'
  hover pills (blur(100px) backdrops at opacity 0, only while the tile is not hovered or focused): 15.3 (16.1 / 15.7
  / 14.2) -> 14.4 (14.4 / 14.5 / 14.4) ms. Not shipped: ~0.9 ms (6 %), within the spread of the base, on hashed class
  names that change with Steam updates. For scale, the top bar's blur(100px) backdrop (visible, not a candidate)
  costs 2.1 ms (13.2 ms without).
- The separate 1920x1080 RGBA8 pass of each frame: one draw sampling a 960x512 image, in a submission of its own
  right after the previous frame's readback; nothing in the next three frames' GPU work reads its image (no
  barrier, copy or readback of it in the shim trace). Its consumer is still unknown, so it is not skipped.

Also measured: the 144-index mesh vrcompositor draws after the dashboard's overlays (0.8 ms a frame) changes 64 % of
the pixels when skipped, the one before them (0.14 ms) 57 %: both visible, no free cut.

## 2026-12-03 (night): where the GPU goes with the dashboard and Steam's page (measured, nothing changed)

Panels on, nobody wearing the headset, dashboard shown on Steam's library home, no stream; kgsl trace (`vrgpu.sh`,
2 s windows, three per point, noise about 0.1 ms).

**vrcompositor: 7.35 ms of GPU a frame** (71.8 fps), Monado's warp 2.6 ms a vsync: ~10 of the 13.9 ms, so Steam's
pages get ~28 % of the GPU. The old lead "2.19 doubled vrcompositor's GPU time (4.2 ms on 2.17)" does not hold: the
4.2 ms of 2026-11-08 came from another measure; the kgsl measures of 2.17 that night gave 8.3 ms with the library open.
Per eye vrcompositor draws ~12 objects in one merged render pass. What each costs, from a layer build that skips the
indexed draws of a given index count (both eyes, ms a frame): the environment's meshes 86814 indices 1.05, 8550 (two)
0.75, 1674 (two) 0.55, 54576 0.2; two 144-index meshes, one drawn before the dashboard's overlays and one after,
covering ~70 % of the pixels (a dim/tint over the scene), 0.75; the dashboard's two curved overlay quads (3456) 0.15;
a 6-index quad 0.06. With every draw skipped, 2.0 ms are left (the eye passes' clears and stores). Not storing the
eyes' depth changed nothing (7.43 ms). Everything there is visible, so none of it is a free cut.

**Steam's VR page** (a box animated on it, `pagebench`): 21.7 frames a second, its GPU context busy 54 % in batches of
~19 ms (with preemption), vrcompositor still 71.5 fps; the GPU process 63 % of a core, the browser process 50 %. With
~28 % of the GPU free and ~11 ms of GPU a frame (docs/steam-gpu.md), ~25 fps is the ceiling: the page is GPU-bound.
One frame of the page in the GPU process (render passes traced in the Vulkan shim): ~45 passes, ~22 Mpixel, BGRA:
- the root (1920x1088) drawn in two parts around a blur: 18 draws, then a 3072x1024 pass with its downsample chain to
  64x16 and two 2048x64 passes, then 4 more draws, then the 1920x1080 readback. The blur is the top bar's
  `backdrop-filter: blur(100px)` (a 1280x40 CSS strip, `::before` of the header): at device scale 1.5 its backdrop
  is read 3 sigma wider on each side, hence 3072x1024;
- the hero picture with its masks (1984x704, two 1920x704), a 1024x1024 blur chain, the tiles' `brightness()` filters
  (256-320 x 448 passes), a full-page pass (1920x1088, one draw);
- every frame, in a submission of its own after the readback, one draw of the root image into a separate RGBA8
  1920x1080 image (cleared first): ~10 % of the frame's pixels; what reads it is not known yet.

CSS A/B on that page (same night, 03:30, CDP into Steam's VR page, no restart; a box animated 15 s, three rounds,
the first dropped: Steam had just started): base 22.6 / 22.9 fps; the full-page opacity-0 element with the identity
backdrop filter hidden 21.9 / 22.0; the tiles' identity `brightness(1)` filter removed ~17 (worse: Chromium then
composites those layers differently); the top bar's blur(100px) removed 22.1 / 23.5. vrcompositor stayed at
71.4-71.8. None of these passes bounds the page: it stays ~22 fps with the GPU process at ~66 % and the browser
process at ~58 % of a core, so the next lead is the CPU side of each frame (readback, browser, vrclient's upload).

## 2026-12-02: Monado's own images, unused while vrcompositor scans out (146 MB of ION)

Monado held 224 MiB of ION on an idle headset (`/sys/kernel/debug/ion/heaps/system`, its client line; buffers by
size from `/sys/kernel/debug/ion/clients/<pid>-0`): 3 x 17.6 MB (its 2880x1600 target images), 14 x 6.6 MB
(1224x1360, the 85 % compositor scale) and 8 x 9.8 MB (the warp's UBWC output buffers, `warp ready: 4 x 2 output
buffers`). While SteamVR runs, vrcompositor's frames reach Monado through the layer's socket and the warp writes into
its own outputs: Monado's renderer draws nothing (`target_check_ready` is false, and the multi-compositor even stops
its own session), so only the warp outputs are used.

- The 6.6 MB images were Monado's scratch images (2 views x 4, made in `renderer_init`) and driver_quest1's two
  OpenXR swapchains (3 images each, made at the session's start; only the path without Monado's socket blits into
  them).
- driver_quest1 makes its swapchains at the first frame that goes through it (`EnsureSwapchains`): none with direct
  scanout.
- Monado (src/monado/quest1-monado.patch, comp_renderer.c, comp_compositor.c, comp_target.h, comp_window_mdp.c): the
  scratch images are made at the first frame rendered (`chl_scratch_ensure` in `comp_renderer_draw`), and
  `comp_renderer_free_idle_images` gives them back at the end of the native session and every 5 s while a session goes
  on without rendering. The target's images go back at the same moments through a new `comp_target` hook,
  `free_images`: the MDP target frees them only after a second of external scanout (before that the panels may still
  show our last commit). The renderer closes its renderings with them and makes both again through
  `create_images` when it renders next.

Measured on the headset (2026-12-02): Monado's ION 235 -> 137.5 MB with the scratch and swapchains gone, then
another 53 MB with the target images (`freed until the next frame rendered: scratch images target images`).
Panels on (bench): vrcompositor 71.8 fps, Monado 71.8/s warped, none never shown, no new GPU fault. Monado rendered
its own frames again while SteamVR restarted (the images made again, no error), and freed them once vrcompositor
had the panels.

## 2026-12-01: memory (the stack froze during a stream with the dashboard and Chromium open)

The user streamed (Steam Link VR), used the dashboard and opened Chromium; the stream lagged hard several times, then
the whole stack froze (ping fine, SSH's banner timing out). The kernel log of that boot (Android's bugreport, LAST
KMSG) has q1-hangwatch's D-state lines for nearly everything (Steam's and SteamVR's watchdogs, our daemons) in
`bt_get` (waiting for a free block request) and `wait_on_page_bit_killable` (waiting for a page to come back from
storage); no OOM, no panic. Five minutes before: 313 MB available, ~1.2 GB swapped (zram 3 GB at priority 100, then
the 4 GB swap file on `/userdata`), swappiness 100, nothing that kills anything under pressure: swapping to storage
until everything stalls.

Breakdown on a fresh boot, SteamVR and Steam idle (`/root/membreak.sh`-style: meminfo, ION clients, KGSL, PSS from
smaps): anonymous memory 1.42 GB, page cache 0.75 GB (shmem 0.27), ION 0.48 GB, KGSL 0.55 GB, slab 0.12 GB. By process
(PSS): Steam's UI renderer 0.51-0.54 GB, Steam's browser process 0.34, its GPU process 0.17, `steam` 0.18, vrcompositor
0.17, the vrwebhelpers 0.23, Meta's tracking 0.07.

### Steam's UI renderer kept ~250 MB of freed heap (src/memtrim)

Steam's renderer (steamwebhelper, the gamepadui pages) had 237 MB in glibc's main heap (`[heap]` in smaps) five
minutes after a start. One `malloc_trim(0)` in it (gdb, as a test) took it from 534 to 280 MB, and MemAvailable from
565 to 835 MB. The UI kept working (CDP evaluations, the pages there). That memory was free chunks spread over the
heap, which free() never returns (it only trims the top). A Chromium memory pressure signal
(`Memory.simulatePressureNotification` critical plus a GC, through CDP) gave back 9 MB, and a fixed mmap threshold
(`GLIBC_TUNABLES=glibc.malloc.mmap_threshold=131072`) changed nothing. The same trim in the other big processes gave
0-12 MB (Steam's browser and GPU processes, `steam`, vrserver, the vrwebhelpers, vrdashboard, q1apps, Monado).

`libquest1_memtrim.so` (src/memtrim, preloaded by steam-q1, first in the list) wraps `pthread_create`. In a process
forked by a steamwebhelper zygote (Chromium's renderers; the zygotes stay single-threaded), the first thread it makes
also starts a trim thread. Every 15 s that thread calls `malloc_trim(0)` when the process grew by 32 MB since the last
trim and glibc holds at least 32 MB free. A first version that trimmed whenever glibc held 32 MB free ran every 15 s:
glibc still counts the chunks as free after their pages are given back. Each trim held the arena lock 3-19 ms.

Measured after a Steam restart: the first trim, 15 s in, took the renderer from 573 to 355 MB resident (34 ms). The
next one, after it grew 55 MB, freed 2 MB in 1.5 ms. Then none until it grows again. Five minutes after the start the
renderer has 298-304 MB of PSS (537-539 without). Trims are logged to Steam's `logs/steamwebhelper.log`.

### Each stream session left vrlink's 16 frame buffers (96 MB) in vrcompositor

The ION system heap's orphaned buffers (`/sys/kernel/debug/ion/heaps/system`: their ion handle is closed, a dma-buf
reference keeps them) grew by 16 buffers of 6.02 MB after every Steam Link VR session: vrlink's frame buffers, the
ones venus decodes into (src/v4l2shim). After two sessions, 32 of them (192 MB) until SteamVR restarted. Grouping
vrcompositor's dma-buf fds by file (`kcmp(KCMP_FILE)` from outside, no ptrace stop) showed each of these buffers held
only by 2 fds of vrcompositor's: no mapping, no KGSL attachment. A traced build of the layer showed the 2 fds there
before vrcompositor's import even starts: the fds it received with the frame buffer. vrcompositor frees the memory
it imported when vrlink disconnects (our `vkFreeMemory` hook sees all 16), but never closes these fds.

The layer (quest1_modifier_extfmt.c, quest1_modifier_export.c) now notes, at each NV12 import, vrcompositor's other
fds of that dma-buf (not the one it gives the import). When that memory is freed, and no other import of the same
buffer is alive, those that are still that buffer are pointed at `/dev/null` with `dup3`. They are not closed, so a
later close or use by vrcompositor reaches `/dev/null`, never a file opened since under the same number. The layer
also closed its own fd of the frame buffers it never matched to vrlink's (7 of 16 in a session) only 64 imports
later; it now does that when the image is destroyed. vrlink's buffers are sometimes imported twice in a session (32
imports instead of 16, right after a boot): the list leaves out the layer's own fds (they had filled a list of 6, and
6 buffers stayed), and the fds of an import freed while another import of the same buffer lives go to that one.

### The ION pools kept every freed page (kernel/ion-pool-cap.patch)

Meta's ION system heap puts every page of a freed buffer in its pools (cached and uncached, per order) and gives
them back only through its shrinker. After stream sessions the pools held 211-316 MB on an idle headset. These pages
are counted in MemAvailable (`NR_INDIRECTLY_RECLAIMABLE_BYTES`), so that number hid them, but reclaim only takes
them in proportion to the LRU pages it scans (`shrink_slab`, `DEFAULT_SEEKS`): under pressure, file pages are evicted
and anonymous pages swapped while hundreds of MB of free pages wait in the pools. Each pool now keeps at most 16 MiB
(module parameter `ion_page_pool.pool_cap_mb`, writable at run time); beyond it the pages go straight back to the
page allocator. Secure pools are untouched.

Measured on the same boot (2026-12-01), the cap raised at run time for one stream session: the pools held 316 MB
afterwards and MemFree was 84 MB; emptied (`drop_caches` 2), MemFree 525 MB. With the cap, 0 MB at idle after the
boot and 83-92 MB after a session. Streams start and run as before (72 fps); the stream's buffers come from the
page allocator instead of the pools.

### q1-memguard: the biggest app goes before the headset freezes (src/memguard)

Less memory used does not stop someone from opening one more thing. Linux 4.4 has no PSI, the kernel's OOM killer
acts only once nothing at all can be reclaimed (long after the headset stopped answering), and Holo has no lmkd.
`q1-memguard` (device/holo-perf.sh, built by tools/build-native.sh) reads `/proc/meminfo` and `/proc/vmstat` twice a
second. When MemAvailable stays under 80 MB for 2 s (12 s when nothing says danger, since 2026-12-26: quest-games.md, "Memory"; 45 for a game that needs nearly all of it, since 2026-12-28), or under 200 MB while pages are read back from storage at 2000
major faults a second or more for 3 s, it kills the biggest app process with at least 100 MB resident. Apps are
flatpak apps (exe under `/app/`: Chromium) and games from Steam's library (exe under `steamapps/`); an app's child
processes go first, so a Chromium tab goes before the browser. Steam, SteamVR, Monado, Meta's tracking and the
system are never touched. It is locked in memory, runs at SCHED_FIFO 1 with OOMScoreAdjust -1000, and logs to the
kernel log (kept across a reboot by pstore). The thresholds sit below what a normal stream does: MemAvailable
350-380 MB with 0-15 major faults a second, dips to 110-163 MB for a moment as a stream starts or stops.

Checked on the headset with builds whose thresholds were raised above the current state: without an app, "no app of
100 MB or more to end" and nothing killed; with Chromium open, its browser process (166 MB) ended, and with the
minimum lowered to 50 MB a child process (66 MB) ended and the browser stayed; Steam, SteamVR and Monado untouched.
Not checked: a real thrash (that freezes the headset, and only the power button gets it back).

Checked on the headset, two sessions after a SteamVR restart: 32 times "2 of the 2 fds ... now point at
/dev/null", no 6 MB orphan left (ION in use back to 564 MB after each session), the second stream at 72 fps with
the stream's picture drawn, vrcompositor the same process all along, no core dump. The freed pages first go back to
the ION pool (`pool total` 211 -> 307 MB), which gives them up under memory pressure or reuses them for the next
stream.

## 2026-11-30: LSE atomics traps at half the cost (one user access window)

With the headset idle (panels off, SteamVR, Steam and the dashboard up), the kernel still emulated ~104,000 LSE
atomics a second (`/sys/module/lse_emul/parameters/count`), and `perf record -a` put 0.33-0.38 of a core in the trap
path. vrserver's main thread spent 64 % of its time there. The instructions are Valve's: in vrserver, a `casal` to
lock and a `swpal` to unlock a process-shared robust mutex (the two sites take half of its traps). In vrclient.so
(our q1apps, every OpenVR client), `ldaddal` +1/-1 on `std::shared_ptr` counts in its protobuf IPC: ~600 traps per
`PollNextEvent` round. They cannot be avoided without patching their binaries.

Where a trap's time went (perf at 20 kHz on a micro-benchmark pinned to a big core, `ldaddal` in a loop): ~55 %
right after six `isb`s. This kernel has software PAN (`ARM64_SW_TTBR0_PAN`: the Kryo 280 has no hardware PAN), so
each user access window writes TTBR0 twice, each time with an `isb`. A trap opened three windows: `call_undef_hook`'s
`get_user` of the instruction, `user_load` of the value, then the exclusive loop. Now `call_undef_hook` calls
`lse_emul_fast` first, which does all three in one window. The helpers are plain asm with exception table entries,
and a fault is signalled once the window is closed (kernel/lse_emul.c, kernel/lse-fast-undef.patch).

Measured with `kpti=0` on both sides, big core:

| | before | after |
| --- | --- | --- |
| `ldaddal` (one trap) | ~700 ns | ~380 ns |
| `casal` + `swpal` (a lock and an unlock) | ~1230 ns | ~720 ns |
| trap path, whole system idle | 0.38 of a core | 0.22 |

Checked: a test of every LD<op>/ST<op>/SWP (A/R variants), CAS (A/L variants) and LDAPR at the four sizes, plus CASP,
against a C reference with random values (1.2 million checks, 0 failures). Also: SIGSEGV on an unmapped address and
SIGBUS on an unaligned one, both delivered and survived; 4 threads × 200k `ldaddal` on one word; 4 threads under a
`casal`/`swpal` lock. Steam, SteamVR and the dashboard ran normally on that kernel.

### 2026-12-22: the program's address is checked

Found by reading, in the review of the whole repository. The emulation takes the address from the program's register and
makes the access itself, in the kernel, and nothing checked that address: an atomic instruction on a kernel address read
and wrote the kernel's memory for any process, a sandboxed one included. `user_range()` (kernel/lse_emul.c) now
refuses what is not the program's, before anything is read, as `copy_from_user` does: the program gets the SIGSEGV that the
instruction itself would have given. A tagged pointer still works. The cost is one comparison a trap.

`src/lsetest` tries each kind of instruction on a kernel address, and a tagged pointer. `tests/test_lse_emul.py` checks that
no emulated access comes before the check. On the headset, as `steamos`: on the kernel before, `lsetest` reads the kernel's
memory (`FAIL ldapr on a kernel address`); on the new one, ALL OK. A contended `ldaddal` costs 46-59 ns, as before. The test's
first version said ALL OK on both: it took the first address of the linear mapping, which KASLR moves at each boot, so the
access faulted by itself. It now takes the kernel's first symbol from `/proc/kallsyms`.

**2026-12-29, a pair whose compare fails** (issue #297, pull request #298). `CASP` on two 64-bit registers is emulated with `ldaxp`,
which on this CPU reads each half by itself: the two belong together only once an exclusive store has succeeded after it. When the
compare failed the emulation left without one, so another CPU's write in between gave the program one half of each. What was read is
now written back with `stlxp`, and read again if that fails. `src/lsetest` has a thread that changes both halves at once: on the headset
2 million compares that fail gave 5, 3 and 6 torn pairs on the kernel before, none in 14 runs (28 million) on the new one.

## 2026-11-30: software PAN off (`ARM64_SW_TTBR0_PAN`)

What was left of a trap after the single window above was mostly software PAN again. The Kryo 280 has no hardware
PAN, so Meta's config emulates it: TTBR0 points at an empty table while in the kernel, and every exception entry
and exit switches it, plus every user access window, each time with an `isb`. kernel/steamos.config now turns it
off (mainline's default). Measured on the headset, big core, `kpti=0` on both sides:

| | software PAN | none |
| --- | --- | --- |
| `getppid` | ~185 ns | ~110 ns |
| emulated `ldaddal` | ~380 ns | ~140 ns |
| `casal` + `swpal` | ~720 ns | ~270 ns |
| trap path, whole system idle | 0.17 of a core | 0.08 |

vrserver idle: ~34 % -> ~25 % of a core. The LSE correctness test passed on that kernel too. The cost: a kernel bug
that dereferences a user pointer is no longer stopped, so an exploit mitigation is gone (the Steam Deck has the
same protection in hardware, SMAP, at no cost).

## 2026-11-30: the roomview mesh sent to every OpenVR client 30 times a second

An OpenVR client polling events with the headset idle got ~184 events a second of an undocumented type 114
(`VREvent_Reserved_0114`). Each carries the receiving process's PID and an index. Six indices came 30 times a second
each and three once a second. Those are the six properties of the passthrough mesh's data block and the three of its
layout block, which the driver writes into vrserver's shared resource queues (camera.cpp `PublishMesh`): vrserver
announces each write to every client, and there are ~15 (vrcompositor, the dashboard, Steam, its webhelpers, the
vrwebhelpers, q1apps and our overlay tools). The driver republished the mesh at 30 Hz while the roomview was hidden,
to keep it on the head for the next show. Now that happens 4 times a second while hidden, at once again when the
roomview shows (seen within 200 ms), and the depth path is unchanged.

Measured, headset idle, from `/proc` over 20 s: events of type 114 per client 184 -> 33 a second; all processes
2.96 -> 2.56-2.66 cores; q1apps 5.4 -> 3.0 %, Steam's webhelpers 21 -> 15-18 %, vrserver 36.6 -> 34 % of a core.
With `/dev/shm/quest1-roomview.shown` touched (as q1-ptprovider does while the roomview shows), the depth path
published again (~70 events a second) and dropped back to 33 once it went stale.

## 2026-11-30: kernel page table isolation off (`kpti=0`)

Meta's 4.4 enables page table isolation (KPTI, `UNMAP_KERNEL_AT_EL0`) on every CPU when KASLR is built in:
`unmap_kernel_at_el0()` returns true for `CONFIG_RANDOMIZE_BASE` before looking at the CPU at all. Every exception
and syscall from user space then goes through the trampoline vectors and switches TTBR1. The Kryo 280's cores are
Cortex-A73/A53 based, and neither is affected by Meltdown. Isolation here only hides the kernel's random base from
timing attacks. The Steam Deck's CPU is not affected either, and it runs without isolation. `kpti=0` on the command
line (tools/build-boot.sh) turns it off: the kernel logs "kernel page table isolation forced OFF by command line
option".

Measured on the same micro-benchmark, a big core, Steam and SteamVR idle: `getppid` 245 -> 185 ns, an emulated
`ldaddal` 750 -> ~700 ns, `casal` + `swpal` 1340 -> ~1230 ns. Every syscall and exception gains, including Steam's
futexes and the IPC of OpenVR's clients.

## 2026-11-20: the passthrough's depth ran with no roomview shown (25-30 % of a core)

A thread in vrserver took 25-30 % of a core for the whole SteamVR session, on CPUs 4-7 (per-thread CPU from
`/proc/<vrserver>/task/*/stat`). It carries the name of a vrserver client thread ("<pid>: q1-handviz", later "<pid>:
vrcmd") because it is created from one, which first looked like a vrserver bug. `perf record -t <tid> -g` showed it is
driver_quest1's own `CompositorGate` thread: the passthrough's dense stereo depth (DenseMatcher, StereoDenseRig,
Census: ~90 % of its samples). The cameras' frames come all the time, because q1-ptprovider keeps a frame ready for the
next opening of the roomview, and the depth was computed on all of them, roomview shown or not.

Now q1-ptprovider marks `/dev/shm/quest1-roomview.shown` (its mtime, at most four times a second) while vrcompositor
takes its frames, and makes the file dated 1970 at its start. The driver computes the depth only while that mark is
less than 2 s old; without the file at all it computes as before. Checked on the headset, no stream, nobody wearing
it: the thread 25 % before, absent after (load ~12 to ~10.5); the roomview switched on through vrcompositor's system
layer (`vrmailbox ... set_camera_roomview_enabled`): the mark fresh and the depth back at 25 %; switched off: stopped.

q1-handviz also asks OpenVR nothing now while no hand is tracked (it made two calls every 50 ms, hands on or off).

## 2026-12-20: checking for orphaned shared memory at Steam and SteamVR stops

`q1-shmclean` also runs every five minutes. It used to read all process maps and run `ls -l` on every
process's file descriptors before looking for old segments. It then started an `rm` for each orphan.
In a temporary directory on the Quest an orphan named `u1000-Shm_open part` made the shell unlink `u1000-Shm_open`
while that file was still open. We have not seen Steam itself use such a name.

`device/q1-shmclean.py` starts with regular segments older than a minute, drops mapped paths, then checks
open descriptors only if candidates remain. It keeps names intact and rechecks file identity and change
time before unlinking. These checks cannot exclude an open between the scan and unlink.

**Quest 1.** The first version spent about 88 ms of CPU walking ~32,500 map lines and 40 ms on
~5,240 descriptors. The final version skips 64 KiB blocks with no shared memory and avoids loading a
regular expression engine. Old/new/new/old on the same boot, nice 15, CPU time includes children and
is reported in 10 ms steps. With deletion disabled both proposed zero removals from 276 Steam segments.
CPU time was 200 and 220 ms before, 110 and 130 ms after. In a private directory with eight mappings,
one open file, one recent file and three orphans, the times were 200 and 220 ms before, 150 and 150 ms
after. The new cleaner also kept all nine live files until they closed, removed them after close and
kept the recent file both times. The installed cleaner and Steam were left running as they were.

**Linux host.** Temporary tree with 100 processes, 60,000 ordinary mappings and 5,000 fds. Median of
seven runs per case after one warm-up, including startup and children. With 245 mapped segments the old
and new CPU times were 46.4 and 15.7 ms. With an additional open segment and three orphans, 61.1 and
24.8 ms. With 136 orphans (the count on 2026-11-16), 374.9 and 26.5 ms. Peak summed RSS sampled every
millisecond in the mapped case was about 11 and 10 MiB respectively, including shared pages.

## 2026-11-16: Valve's shared memory left behind at each restart

Steam and SteamVR share memory through files in `/dev/shm` (`u1000-Shm_*`: IPC blocks, and a pair of 25 MiB buffers
for Steam's VR overlay at each Steam start). When their processes exit or restart, the files stay: after a day of
tests with 58 restarts of the stack, 381 files, 1.7 GB of tmpfs, of which 136 files (1.45 GB) mapped or open by no
process. The kernel had pushed them to zram (1.7 GB of swap "used", 72 MB of real memory: mostly pages of one value),
but kswapd has to compress them there first, and until then they take RAM. `q1-shmclean` (device/holo-steam-session.sh)
runs when `steam.service` or `quest1-steamvr.service` stops and removes the segments no process maps or holds open,
older than a minute. Run once by hand: swap 1.67 GB -> 0.41 GB, available memory 474 -> 657 MB, SteamVR unaffected
(71.7 fps).

## 2026-11-16: Wi-Fi power saving only while the link is quiet

The user (2026-11-12): power saving off only while a lot of data goes through (a stream, a download), back on once
it calms down. `q1-wifipower` (device/holo-wifi.sh) reads wlan0's byte counters every 2 s: off above 1 MB/s, on again
after 30 s below 128 kB/s, set again every 30 s (a reconnection brings the driver's default back; since 2026-12-25 off above
128 kB/s, and for as long as a stream's program runs: docs/streaming.md, "The ping of a quiet link"). Checked: 150 MB
sent over SSH turned it off within 2 s, and it came back on ~45 s after the transfer.

## 2026-11-11: heat: CPUs at top clock, the telemetry HAL in a loop, a fan with two speeds

The headset got very hot and the fan jumped to full now and then (user). Measured with Steam Link VR streaming:
the tsens zones at 74-85 C (0.1 C units, e.g. 848), load average 13-15, and three causes:

- **CPU governor.** The kernel starts with `performance` (CONFIG_CPU_FREQ_DEFAULT_GOV_PERFORMANCE) and Android's
  init sets `interactive`; nothing did here, so all 8 cores ran at 1.9 / 2.3 GHz all the time.
  `quest1-cpufreq.service` (device/holo-perf.sh) sets `interactive` with the values of Qualcomm's msm8998 init
  script (hispeed 1248 / 1574 MHz at 90 % load, target loads up to 95 %).
  2026-12-23: a fresh install listed it as failed. The values were set, but the unit did not remain active, so each
  unit that started ran it again until systemd's limit; `quest1-io.service` and `quest1-carry.service` were alike.
- **Telemetry HAL.** `vendor.oculus.hardware.telemetry@1.0-service` forwards events to Android's Java
  TelemetryService (ovrstub's stand-in here). Once one could not go ("could not send
  'oculus_mobile_remote_device_battery' to the telemetry service", "Failed to flush all events!") it retried with no
  pause: one thread at 100 %, ~50000 log lines/s, and fakelogd at ~90 % of a core reading and dropping them.
  Stopping the HAL is not a fix: a minute later the tracking froze in the headset (user) while something waited for
  IDeviceTelemetry in a loop ("Waited one second for ...IDeviceTelemetry/default"). Open (docs/todo.md).
  Checked 2026-11-16: no loop on a fresh boot; ovrstub logs one oneway `TelemetryService` code 1 (528 bytes) at start
  and accepts it, so the loop needs ovrstub to be gone (restart) while the HAL runs; unconfirmed, see docs/todo.md.
- **steamos-log-submitter** (Valve's log uploader) is not installed in this Holo rootfs; `device/native-setup.sh`
  masks its units anyway (privacy, RAM) so a package update cannot bring it back.
- **Fan.** Meta's driver (drivers/platform/oculus/vs1-board.c) polls the zones every second and sets cooling level 1
  (120 of 255) with the screen on, level 2 (255) once a zone reaches its trip (85.0 C for the tsens zones), and its
  1 C hysteresis was not even used (the state followed the current temperature only). With the screen off it stopped
  the fan however hot (panels off when the headset is taken off, SteamVR and the tracking still at work). pwm1 written
  from userspace is overwritten by the next poll. kernel/fan-curve.patch: from level 1 at 25 C below the trip (60 C; since 2026-12-24 from 55 C, and 36 instead of 40 for the battery)
  up to full at the trip, led by the zone closest to its trip, down by 8 per second at most, never below level 1,
  screen on or off (user: the fan must not stop with the panels); a tripped zone keeps full speed until it is back
  below its trip by its hysteresis. **2026-12-26:** the driver still set the speed to 0 as the panels were powered down, and the poll put it back within a
  second: the fan stopped and started again when the headset was taken off, at a change to or from 104 Hz, at each restart of SteamVR (heard by the owner,
  issue #223). kernel/fan-panels.patch leaves the speed alone there. Between those moments it was steady: 3420 to 3870 rpm over 35 s.

With the governor and the HAL stopped (stream stopped too), the zones went from 74-85 C to 54-56 C within a few
minutes.

## 2026-11-10: headset not worn: vrcompositor at 9 frames a second instead of 72

With the headset on the table (panels off) vrcompositor went on rendering 72 frames a second that Monado never
showed ("frames received 72.0/s ... never shown"): 32-47 % of a core for its render thread, the GPU's work on top,
vrserver at 19-24 %, for nobody. The compat layer now holds vrcompositor's present (`qd_QueuePresentKHR`) so
that presents are 8 refresh periods apart while Monado's `/tmp/quest1-panels-off` exists (not worn, or standby):
the rate Monado already gave OpenXR apps then (`MDP_IDLE_PERIOD_NS`).

Measured without wearing it (`QUEST1_IGNORE_PROX=1`, worn or not with `/run/quest1-standby`): not worn 9.0 fps,
vrcompositor out of the five busiest processes, vrserver 13 %, the GPU at 257 MHz and 0 % busy; worn again 71.8 fps
at 13.6 ms a frame as before, one late commit at the moment the panels come on, none after; three round trips, no
crash. Meta's tracking stays the big idle cost (trackingservice 70-110 % of a core worn or not: docs/todo.md,
"tracking stays off until the headset is worn").

2026-11-30: after a boot with nobody wearing the headset it still rendered 72 frames a second (71.7 fps, 2 min after
boot): the boot animation (q1splash) blanks the panels itself when SteamVR shows nothing in time, so Monado found
them already off and never made `/tmp/quest1-panels-off` (it did only on a change from on to off). Monado now makes
the file whenever it finds the panels off; removing the file by hand with the headset on the table, it was back
within a second and vrcompositor at 9.0 fps. The boot itself is to see at the next one.

Also: the dashboard watcher (`vrdashboard-run`) ran two `pgrep` every 5 s (50 ms of CPU each with 600 tasks); it
now looks the two processes up again only when the one it found is gone.

Looked at and dropped: the idea that Steam and the 2D apps crawl on the little cores. New and bursty tasks do go
to the big cores (a Python burst test ran on CPUs 4-7 every time), and steamwebhelper is already pinned to 2-6.

## 2026-11-09 (afternoon): image jumps in bursts: the panels run at 71.82 Hz, not 72

The user, worn: no real trembling but image jumps, sometimes several in a row. Monado now counts, per 2 s, the frames
it receives from the layer, those shown a period late, those never shown, and when they came after its tick (2 ms
buckets): `frames received ...` lines next to the `direct:` ones.

- **Threads on the frame's path real-time** (the night's leftover, now built and measured): the layer's submission,
  completion, present and scanout fence threads (SCHED_RR 50, vrcompositor only), driver_quest1's display and frame
  threads (SCHED_RR 50) and Monado's frame receiver "Quest1 direct" (SCHED_FIFO 53). Under the Steam load: fresh
  frames 60.6 -> 68.4/s, vrcompositor 69.5 -> 71.5 fps, 1 late commit in 180 s.
- **The cause of the bursts**: the panels' vsync events come every 13.924 ms (71.82 Hz, measured on
  `/sys/class/graphics/fb0/vsync_event`), while the layer ticked vrcompositor's vblanks on a 72 Hz grid of its own and
  the driver declared 72 Hz. vrcompositor's frames slid across Monado's tick (every ~5.5 s), and around each crossing
  two came in one period and none in the next: one frame skipped, the other shown twice, several times in a row.
  vrcompositor presented every 13.45 ms (frame trace), then waited 21 ms, over and over: it times its frames on
  `GetTimeSinceLastVsync`, which came from the OpenXR frame loop's wake-ups.
  Now Monado's vsync thread publishes the real vsync (time, period averaged over ~64 vsyncs, count) in a shared page,
  `/run/monado/quest1_vsync` (`struct q1d_vsync`, quest1_direct_proto.h); the layer ticks the vblank fences on it, and
  driver_quest1 answers `GetTimeSinceLastVsync` from it and sets `Prop_DisplayFrequency_Float` to the measured rate.
  Both fall back to their own clock without it (no Monado, panels off). vrcompositor then presents every ~13.9 ms.
- **Frames never skipped**: vrcompositor needs ~13.2 ms of the 13.9 ms period for a frame, so its frames still come at
  a phase that wanders with its load, and two can land in one period of Monado's tick. Offsets of its vblank against
  the vsync (-1 to -7 ms) gave no stable phase (the same offset: 269 then 1506 frames late in 30 s). Monado now keeps
  one frame waiting (`pend`): when a frame comes before the previous one was shown, the next tick shows the older one
  and the one after shows the newer. Each frame is shown once, at most a period late (the warp still re-projects it to
  the display's head pose), and the queue empties when vrcompositor misses a vsync, without a repeat. Worn
  (user's session, ~100 s): 0 frames never shown, 0 late commits.

- **Late commits again, worn** (the user: the whole image jumps as soon as the headset is loaded): ~70 late commits
  in 25 minutes with Steam and the desktop in use, each the whole image shown twice. The warp's GPU work waited up
  to 8.7 ms behind vrcompositor's and Steam's, and a commit made after ~vsync + 8 ms blocks in the kernel until the
  vsync after (up to 6.4 ms in `MSMFB_ATOMIC_COMMIT`): with the tick at vsync + 3.9 ms (lead 10) the warp had ~4 ms of
  margin. The tick now comes 12.5 ms before the latching vsync (~1.4 ms after the previous one): 0 late commits under
  the Steam load. Leads of 7-8 ms made it worse (17 late a minute).
- **The warp's head prediction**: Monado logs, once their time has passed, how far the orientations the warp predicted
  were from the ones tracked then (`warp prediction error` lines, and a line for each one over 0.5 deg). With the
  angular velocity alone, 20 ms ahead (the tick ~1.4 ms after a vsync, the frame lit at vsync + 20.9 ms): 0.07-0.28 deg
  on average while the head moved, over 0.5 deg up to 10 times in 2 s (~7 px, a different error at each vsync). 60 s
  of the user's head poses recorded from q1trackd and replayed offline through several predictors: the gyro's change
  over the last 10 ms as angular acceleration (capped at 60 rad/s^2) cut the error from 0.106 to 0.060 deg on average
  and the vsyncs over 0.5 deg from 1.2 to 0.26 % (libossdk's own acceleration did a little worse, a smoothed velocity
  worse still). Measured live next to the old one before switching (worn): 2-3 times less error. quest1_hmd.c uses it
  past the newest pose (the warp and Monado's clients). The first try integrated the base-frame velocity as a
  body-frame one (`math_quat_integrate_velocity` wants body frame): the axes were wrong and the user felt sick within
  seconds; reverted at once, then redone and measured in parallel first.
- **The pose vrcompositor renders with**: at each present the layer asks the driver to publish the next frame's pose
  (QD_POSE) and waits for its reply (QD_POSED) before returning, at most 4 ms. When the wait ran out, vrcompositor
  rendered that frame with the previous pose while the layer told Monado the new one: the warp re-projected it from the
  wrong pose, a frame of head motion off (over a degree at a normal head speed), the whole image trembling with the
  head's motion and more under load. The layer now counts it (`pose wait ... ran out N` in its 5 s line): 30-45 times in
  5 s even idle. Causes and fixes: the layer's thread receiving the driver's replies was a normal thread (now SCHED_RR
  50, 9-15 -> 0-7); Monado's IPC thread answering the driver's `xrLocateSpace` was a normal thread (now SCHED_FIFO 51);
  the Monado client library in vrserver dated from 2026-10-06, without the priority-inheriting mutexes: the driver's
  real-time thread waited up to 72 ms behind a normal thread (controllers, camera) holding the IPC connection under
  load (rebuilt: `xrLocateSpace` 0.24 ms average, 3.3 ms at most). The wait is now 8 ms (`QD_POSE_WAIT_NS`): a rare
  late reply costs a late frame (content repeated, rotation right) instead of a wrong warp. Worn with load: the user
  saw no more trembling (2026-11-09 evening).
- Tried and dropped: a phase loop moving vrcompositor's vblanks so that its frames reach Monado mid-period. Its frames
  did not follow (12 ms of offset, no change in their arrival): vrcompositor is not paced by its vblank there; its
  render thread uses ~36 % of a core and the GPU ~42 %, its 13.2 ms a frame are mostly waiting in series.

Left: the frames vrcompositor itself does not render (its fps below 71.8: ~69-71 worn) show as a repeat; activating
passthrough stalls it ~0.3 s (16:44:02, 51 frames/s over 2 s, CTrackedCamera's "Late initialization"). More slack in
its frame time is the lever (GPU-bound, see below).

## 2026-11-09 (night): the view trembled while the headset was loaded: frames shown twice

The user: the view still trembles now and then while Steam works, "as if the previous frame were shown again". That
is what a late commit does: Monado's warp for a vsync is committed after that vsync, so the panels show the previous
warped image a second time (a one-frame jump while the head moves).

Measured without the user (panels forced on with a volatile `QUEST1_IGNORE_PROX=1` drop-in, dashboard shown), 20 s idle
then 60-240 s of Steam load (its VR page repainted on every animation frame through CEF remote debugging, and switched
between games/store/library every 2 s), from Monado's `direct_tick` lines and a watcher of q1trackd's shared memory.
Before: 6 late commits a minute (none idle), and q1trackd's 2 ms pose updates up to 28 ms apart (36 gaps over 8 ms a
minute, up to 12 ms even idle). Fixed, in order:

- **Poses**: q1trackd's publishing thread and Monado's "Quest1 Meta trk" thread (which copies q1trackd's poses into
  the head pose history the warp predicts from) ran as normal threads. Both are SCHED_FIFO 52 now, above Meta's own
  tracking threads (48-51) and SteamVR's (50 at most): updates at most 2.9 ms apart under the load.
- **Where each late commit's time went**: a log line per late commit (`late commit, done at vsync + ...`, 10 per 10 s
  at most): when the tick woke, the warp's mesh, GPU wait and GPU time, the commit ioctl, and the stage times. It
  showed three causes besides the GPU:
  - an `unlink()` of the snapshot trigger in /tmp on every tick took 4-5 ms now and then. All the files the vsync
    thread read or wrote (test knobs, snapshot trigger, standby and brightness flags, the pose age for driver_quest1)
    are now handled by a normal thread of their own ("Quest1 files", every 100 ms); the vsync thread reads memory.
  - 2-4 ms before the warp started: the head pose history's mutex, shared with Monado's normal IPC threads. Every
    Monado mutex (`os_mutex`, the thread helpers') now has priority inheritance.
  - a commit made in the last ~3.5 ms before the vsync blocks in `MSMFB_ATOMIC_COMMIT` until that vsync.
  After these: 0 late in 120 s, 1 in 240 s.
- **The GPU**: the warp's 2.5-3 ms of GPU work sometimes waited 7-12 ms (vrcompositor's and Steam's draws are
  preempted only at their end; every context already uses fine-grained preemption, Monado has the highest ring).
  kgsl's dispatcher kthread at FIFO 96 instead of 2 changed nothing (not kept). The tick now starts 10 ms before the
  latching vsync instead of 8 (`MDP_TICK_LEAD_DEFAULT_MS`): no late commit in 150 + 240 s of the load; the warp
  extrapolates 2 ms further (libossdk's prediction: 0.04 deg p90 at 26 ms).

Left: vrcompositor runs ~70 fps under the load but only ~61 of its frames a second reach the warp fresh (68 idle):
a frame that reaches Monado after the tick is shown a vsync later or replaced. The head's rotation stays smooth (every
vsync is warped), moving content and position jump. Followed up the next afternoon (section above).

## 2026-11-08 (night): Steam's VR UI ran the RAM out and froze the headset; its GPU queue, its readback memory

Measured without the user, with a repeatable load: Steam's CEF remote debugging (`.cef-enable-remote-debugging` in
Steam's folder, port 8080 on localhost, removed afterwards) and a nearly transparent full-page layer on the VR main page
(`valve.steam.gamepadui.main`) changing colour on every animation frame, so Steam repaints and sends its whole page all
the time; also a 64 px square (the cost turned out the same: a fixed cost per frame).

Where the time went, before:
- Steam's VR page repainted at ~8 frames a second, the CPUs were not saturated (320 % of 800 %) and its VR thread
  (CVRAPIITask, vrclient's GL fallback) took ~5 %: not the CPU copy chain.
- Its CEF GPU process: ~20-27 ms of GPU per frame, on the low-priority ring that vrcompositor preempts (each batch took
  40-220 ms of wall time), and 17-20 batches always waited in the kernel queue (kgsl `ctx/<id>`: queued minus retired),
  i.e. several frames: Steam reacted seconds after the laser.
- Its VizCompositorThread spent ~36 ms of CPU a frame in one memcpy: the readback of each 1920x1080 frame out of memory
  the Adreno blob reports as HOST_CACHED|HOST_COHERENT but maps write-combined (test_readback: 221 MB/s CPU reads; its
  HOST_CACHED non-coherent type reads at 4 GB/s).
- Its GPU memory: every frame allocated ~2.7 new 12 MB textures (Skia's scratch textures, with the 192 MB GPU memory
  budget the launcher gave Chromium) plus an 8 MB readback buffer, 380 MB/s of kgsl allocations (zeroed, mapped, cache
  flushed, freed later), and ANGLE frees them only once the GPU is done with them: with 17-20 batches pending, the
  process's kgsl memory went from ~250 to ~1000 MB within seconds of a repaint starting, kswapd ran at 50 %, and
  vrcompositor dropped to 38-69 fps.

**The freezes.** That is what froze the headset twice this night (and once before, right after a Steam restart): the
RAM ran out, and every process that needed a page from the disk waited for minutes. The new q1-hangwatch
(then device/q1-hangwatch.py) showed it in the kernel log kept by pstore (read after a reboot from an Android `adb
bugreport`, LAST KMSG): sshd, steam, vrdashboard, systemd-userwork in D state on `filemap_fault`, `__wait_on_buffer`,
`jbd2_journal_get_write_access`, swap out at ~3400 pages a second just before. The kernel and Monado (whose pages were
resident) kept running; when the panels came on, Monado's thread stopped too.

Fixes:
- **A GPU queue limit in Steam's GPU process** (quest1_wsi_x11.c, `QUEST1_VKSHIM_MAX_INFLIGHT=4`): each submission is
  followed by an empty one with a fence of the shim's; with 4 in flight the next submission waits for the oldest.
  Chromium then draws as fast as the GPU finishes. 2, 4 and 8 gave 9-13 fps alike; 4 kept.
- **Really cached readback memory** (quest1_vkshim.c, `QUEST1_VKSHIM_CACHED_READBACK=1`): the "cached coherent" type
  is reported without HOST_CACHED and buffers that may use it may use the cached non-coherent one, which ANGLE then
  takes for its readbacks (it flushes and invalidates non-coherent memory). VizCompositorThread 39-80 % -> 13-15 %.
- **Chromium's GPU memory budget 384 MB** instead of 192 (the launcher): under one new full-page texture a frame.
- **Block devices tuned like Android does on this headset** (holo-perf.sh, quest1-io.service): CFQ without idling
  (slice_idle and group_idle 0), read-ahead 128 KiB instead of 512, dirty pages written back from 5 % and after 2 s.

After, same load: Steam 9-13 fps (avg ~10, small or full damage alike), its kgsl memory flat at 260-290 MB, 1-4 batches
pending, MemAvailable steady (~600 MB), no kswapd in the top threads, vrcompositor 71.4-72.0 fps for 5 minutes on end,
no GPU fault, no GPU process restart. Steam's CPU: ~1 core in all for its processes.

What limits Steam now is the GPU: 100 % busy (vrcompositor ~9.5 ms a frame, Monado ~2.2, Steam's ~24 ms per frame in the
gaps). That fixed cost per frame (any damage) is the full composite of the page plus its capture and readback; the
next lever (docs/todo.md).

On the way: one GPU hang on Steam's ring (`RB[2]: gpu fault`, kgsl snapshot and recovery, Chromium's watchdog restarted
its GPU process) happened under memory pressure before the queue limit, with the cached readback on; not seen again in
the 5-minute soak with both. Also found: at some boots udev's helpers hang for 3 minutes and are killed
(`libinput-device-group` on the power key's event0, `scsi_id` on UFS LUNs), the power key stayed root 0600 and
quest1-powerbutton restarted every 2 s for the whole boot (fixed: its unit gives the event nodes udev's default group).

## 2026-11-08 (late night): the view trembled while Steam worked; real-time priorities; Steam's overlay path

Worn, the view trembled as soon as Steam was touched (and in desktop mode), with half-second freezes. Two causes in the
display path, both fixed, and a third that is Steam's own:

- **A chain of late commits.** Monado's `direct_tick` lines showed stretches of 2-10 s where every commit was late
  ("late 144" per 2 s) and MSMFB_ATOMIC_COMMIT took ~5 ms instead of 0.1. Kernel stacks sampled during them (a
  recorder reading `/proc/<tid>/stack` at ~1 kHz): Monado's vsync thread in `mdss_fb_pan_idle`, the MDP's display
  thread (`mdss_fb0`) in `mdss_mdp_video_wait4comp`. Once one commit reaches the display thread too late for its vsync,
  that thread waits for the vsync after, the next commit waits for it in pan_idle and is taken at that vsync, too late
  again, and so on while the head moves (a warp at every tick). Each frame was shown a vsync after the time its warp
  was made for. Monado now skips the tick after a commit that waited in the kernel (> 1 ms) and came late
  (`commit_late`): one image comes late, the next tick is on time (worn: "late 7 (ticks skipped after one 7)").
  A forced late commit that does not wait in the kernel (lead=2) does not chain and is not skipped.
- **Real-time priorities upside down.** Monado's vsync thread (FIFO 40) woke up to 6 ms late behind vrcompositor's
  RenderThread (SCHED_RR 99, several ms of CPU a frame on cores 4-6) and Meta's ELEVATED tracking threads (FIFO 48,
  big cores); the kernel's display thread was at FIFO 16, below all of them. Now: Monado's vsync thread FIFO 98, the
  display kernel thread FIFO 97 (Monado sets it after each unblank, `boost_display_kthread`), and the compat layer
  brings SteamVR's real-time threads down to 50 (`q1_rt_cap`, from the Vulkan calls they make: RenderThread,
  q1-queryresults, the vblank threads; SignalThread stays at 99 but only sleeps). Worn afterwards: 71.8 warps/s,
  late ~0, wake max 0.1-0.4 ms.
- **Steam's CPU priority.** At nice 10 (previous section) Steam's threads waited for a CPU longer than they ran (2.4 s
  against 1.4 s over 20 s of browsing; 1.0 s at nice 0, SteamVR still at 71.6-71.8 fps). Steam's UI is back at nice 0;
  quest1_vkredirect keeps only the lowest best-effort I/O priority.

What is left is Steam's VR overlay path: while Steam works, SteamVR drops to 59-69 fps (Monado then re-projects the
rotation only: moving objects and the controllers judder) and Steam itself shows a few frames a second, seconds behind.
Its VR UI pages are 1920x1080 textures (1280x720 CSS pixels at device scale 1.5, no setting; since 2026-12-25 the dashboard's page is opened
without that scale, see "Steam's page at 1280x720")
and each frame goes through the CPU: the GPU process reads it back (VizCompositorThread), the browser uploads it into
an OpenGL texture on Mesa llvmpipe, vrclient's GL fallback reads it back (`MESA_EXTENSION_OVERRIDE` hides
GL_EXT_memory_object, since llvmpipe can't import the Adreno's memory) into its 256 MB ring ("Ring Buffer Wrapped!"
every 5-10 s while browsing: ~50 MB/s, about 6 frames a second), and vrcompositor's RenderThread copies it in. Measured
worn while browsing: load 13-16 on 8 cores, GPU 100 % busy, 40-110 MB/s swapped out, vrcompositor's RenderThread
at about a full core (~4 ms of CPU a frame at rest). Next: a zero-copy overlay path (docs/todo.md). (Measured the next
night: the CPU copies were not the limit; Steam's GPU queue and memory were, section above.)

## 2026-11-08 (night): the Steam library at 72 fps, Steam's UI behind SteamVR

With Steam's library open in the dashboard SteamVR was at 57-60 fps (70 with Steam's CEF GPU process stopped). Three
causes, three fixes:

- **vrcompositor's vblank thread woke up late.** Its VulkanVblankThread (the one calling vkGetSwapchainCounterEXT)
  polls the vblank fence, then sleeps until the next vblank under SCHED_OTHER. With Steam's processes and Meta's
  tracking loading the CPUs (load ~11 on 8 cores) it woke up to 7 ms late; the RenderThread then aimed at the vblank
  after and a frame was missed (about one a second, frame trace). quest1_display.c makes that thread SCHED_RR 90 on its
  first call, and the layer's own vblank thread SCHED_RR 95 (SteamVR has CAP_SYS_NICE; its RenderThread is RR 99).
  (Both at 50 since: section above.)
- **Steam's UI shared the CPUs with SteamVR.** The kernel's cgroup v2 has only the memory and pids controllers (4.4: no
  cpu, no io), so quest1_vkredirect (preloaded in the Steam client) gave every steamwebhelper process nice 10 and best-
  effort I/O priority 7. Games are children of the steam client, not of steamwebhelper: they keep normal priorities.
  Steam's GPU work was already LOW priority (below). (The nice 10 made Steam unusable and is gone: section above.)
- **The memory protections did nothing.** On 4.4 a cgroup's memory.low only protects it while all its ancestors are
  below their own memory.low (mem_cgroup_low()), and system.slice had none. holo-perf.sh now gives system.slice 8G, so
  the per-unit MemoryLow of SteamVR, the dashboard, Monado and Meta's tracking take effect and steam.service (none) is
  what goes to swap first.

Measured panels on, scene mode, library open: 71.6-72.1 fps (72.0 after a fresh boot, GPU 75 % busy: vrcompositor
~8.3 ms and Monado ~2.2 ms a frame). Still open: when Steam's main page animates, every repaint costs ~14 ms of GPU in
Steam's CEF (the "SteamVR" page is 1280x720 at device scale 1.5): 51-66 fps while it runs (70-72 for an animation in
the bar). RenderMode=Direct is not a way out for Steam: given to steam.service as a test, a GPU page fault in
steamwebhelper (`kgsl_iommu_fault_handler`, read translation fault) was followed ~20 s later by a whole-headset freeze
with nothing in the console log.

Scene mode also works on the 4x MSAA system layer now (the dashboard asks for it while Steam's VR UI loads, in the
OOBE and on the lock screen: `systemlayer-msaa-enable-override` in systemui.js). In scene mode the layer makes
vrcompositor's 4x colour/depth images, render passes and pipelines 1-sample (quest1_compat.c, `qs_scene_single_sample`):
the eyes render straight into Monado's 1-sample buffers, and the distortion pass that used to resolve the samples is
gone. Before, scene mode ran at 9 fps there with the controllers drawn wrong.

### A first start with everything drawn wrong (2026-12-23, issue #115)

Worn, the first start of a new installation, in Steam's welcome (the 4x system layer over the aurora): the view shifted, the
lens distortion wrong, everything trembled and jumped between two places, the hands flat, the controllers' trigger and
grip over everything, the dashboard black. SteamVR went from 72 to 47 fps, then 32, its pictures 50 to 90 ms late. The
tracking had lost nothing (5000 poses of 5000).

The layer's traces, taken in that state (`/tmp/quest1-rptrace`, `/tmp/quest1-gputime`): 19 render passes an eye, one an
object, 30 ms of GPU a frame, none merged (`quest1_rpmerge.c`), and each cleared the depth. vrcompositor begins those passes
with no clear value, which Vulkan does not allow with a clear: it means to go on from the pass before, and took the wrong
render pass out of those it keeps. Which one depends on something in the first start: seven starts since, with the same
layer and Steam at the same page, took the right one. Hence issue #115, seen "while Steam loads and in room setup" and gone by itself.

- **A clear with no value loads** (`rm_meant`, `quest1_single.h`). With the fault put in by a test build (every loading pass made to
  clear the depth), panels on, Steam's welcome: the old layer merged nothing and showed 47 to 61 fps, with the dashboard's
  panels missing from the picture; the new one 71.5 fps, 2300 to 5300 passes merged in 5 s, the picture whole.
- **The distortion applied twice.** In 4x, vrcompositor resolves the eye into the image its distortion pass reads. Scene mode's eyes
  have 1 sample, and the layer did not follow that resolve: when no buffer of Monado's was free, the distortion pass ran into
  one and Monado distorted it once more. The resolve is now left out when the eye is in Monado's buffer, and followed otherwise.
- **A free buffer is waited for** (`qs_reserve`, 60 ms at most) when the first eye begins, as vrcompositor's own acquire did a moment
  later. The copy it saves makes the GPU driver allocate and free tens of megabytes: with every other frame copied, 25 fps
  and three quarters of a core in the kernel. With the GPU overloaded on purpose (the fault above, not corrected): 53 to 65 fps,
  no copy, no distortion pass.

Checked with the headset on a table; not worn yet.

## 2026-11-08 (evening): vrcompositor's render thread realtime

vrcompositor asks for realtime priority for its RenderThread and SignalThread ("Error establishing real-time priority",
vrcompositor.txt): on desktop Linux SteamVR's launcher is setcap'd for it. The unit now gives SteamVR
`AmbientCapabilities=CAP_SYS_NICE`: both run SCHED_RR. Monado's warp thread (FIFO 99) keeps its timing (late 0, wake
max < 0.1 ms). Benchmark (scene mode, warm): 71.8 / 71.1 / 72.0 / 71.2 fps (71.8 / 71.2 / 70.9 / 70.7 before); the
frame trace of a quiet dashboard shows 218 presents for 217 vblanks.

## 2026-11-08 (evening): scene mode, the eyes render straight into Monado's buffers (`/etc/quest1-warp-lens` 2)

The image's default since 2026-11-16 (device/holo-steamvr.sh; the user checked it worn on 2026-11-12).

vrcompositor's distortion pass resampled each 1500x1664 eye render into a 1440x1600 panel image (~2 ms an eye, all
memory traffic: as much as an identity copy), which Monado's warp then resampled again. In scene mode the layer
gives the eye's render passes a twin framebuffer whose colour attachment is the eye's gralloc buffer (an sRGB view;
the buffers are made at the scene's size, cached in `~/.cache/quest1-scene-size`), drops the distortion pass, and
Monado's warp does the lens distortion, its chromatic aberration and the re-projection in one pass (its lens mode, the
geometry checked on 2026-11-03 for mode 1). vrcompositor acquires the frame's swapchain image only after recording
the first eye: the layer reserves the index when that eye's first pass begins and that acquire returns it. When no
index is free, the eye renders into vrcompositor's own image and is copied in (slow, ~4 ms an eye).

Benchmark as below (second run, warm):

| Case | Mode 0 | Scene mode |
| --- | --- | --- |
| Dashboard | 71.6 fps, GPU 8.55 ms | 71.8 fps, GPU 4.19 ms |
| Dashboard in use | 71.1 fps, 8.32 ms | 71.2 fps, 3.81 ms |
| Passthrough + dashboard | 71.7 fps, 8.11 ms | 70.9 fps, 3.39 ms |
| Passthrough + dashboard in use | 70.8 fps, 7.92 ms | 70.7 fps, 3.92 ms |

GPU = vrcompositor's per frame; Monado's warp goes from ~1.1 to ~2.1 ms a vsync. Total ~6 ms of the 13.9 instead of
~9.7: the headroom is for games, streaming and the desktop. The frame rate stays where vrcompositor's running start
puts it (render-thread CPU). Off by default until checked in the headset (sharpness, geometry, chromatic aberration).

## 2026-11-08 (afternoon): render passes merged, Steam's GPU work below vrcompositor's

Where the GPU goes (kgsl trace of every batch, `adreno_cmdbatch_submitted/retired`; per pass with
`/tmp/quest1-gputime`): ~88-92 % busy at 62-71 fps when the scene is heavy (a controller lying in front of a lens),
~70-80 % in the benchmark below. Per eye: the Aurora environment ~2.2 ms, a controller up to 0.8 ms, the dashboard
overlay ~0.5 ms, the distortion pass ~2 ms; Monado's warp ~1.1 ms a vsync. DDR and GPU bus votes are already at their
maximum (`soc:qcom,cpubw` / `gpubw` 13763).

- **Render passes merged** (`quest1_rpmerge.c`). vrcompositor draws every layer of an eye in a render pass of its own
  (~27 an eye), each loading and storing the whole 1500x1664 colour and depth images, with its uniforms rewritten by
  `vkCmdUpdateBuffer` between barriers that drain the GPU. The layer keeps the pass open across them: the updates go
  into CPU copies of the buffers, each draw reads them through a copy of its descriptor set pointing at a snapshot
  in the command buffer's staging, and the buffers get their final contents once the pass really ends. Snapshots
  identical with and without it. Measured: render thread 4.2 -> 3.1-3.8 ms a frame, GPU -0 to -0.5 ms a frame (the
  draws are fill and bandwidth bound, not drain bound: a test that dropped the uniform updates looked like -4 ms,
  but it drew every object at the same place). `nomerge` in `/tmp/quest1-layer` turns it off.
- **Steam's CEF at LOW GPU priority.** steamwebhelper's GPU process (Chromium compositing, e.g. a repaint when the
  laser hovers the dashboard) and its main process (the VR pages through vrclient's Vulkan renderer) submitted batches
  of 30-40 ms at kgsl priority 8, on vrcompositor's ring buffer: a frame lost each time. They now ask for
  `VK_QUEUE_GLOBAL_PRIORITY_LOW` (kgsl 12, the ring below, which vrcompositor's preempts): the compat layer in the
  processes that load it, `quest1_vkshim` in the GPU process (it loads no layer). Monado (root) stays above both.

Benchmark (`bench4.sh`-style: dashboard shown / in use = fake pointer sweeping + Steam switching pages, with and
without passthrough), after both: 71.3 / 69.8 / 70.7 / 70.2 fps, render thread 3.1-3.8 ms, GPU 9.6-10.7 ms a frame.

Why not 72 with GPU to spare: vrcompositor uses a running start. It starts recording ~4.4 ms before the vblank and
presents ~2.6 ms before it (the GPU then renders through the next period). A frame whose CPU part runs late
presents after the vblank and that vblank gets no new frame (`/tmp/quest1-frametrace`, below). Its render-thread
time is the lever.

Tried and dropped:

- **Scene mode with a copy** (the layer copying each eye's render into Monado's buffer): the copy into the UBWC
  gralloc buffer costs ~4.4 ms an eye, 15 fps. Replaced by the zero-copy scene mode above (the copy stays as its
  fallback).
- **Vblank event fences signalled from the CPU** (the layer answering the waits): present-to-rendered 17 -> 14 ms,
  but 69.6 against 71.0 fps (alternated A/B): with less slack, the running start misses more vblanks.
- **Anisotropic filtering** (vrcompositor asks for 16x on most samplers): capped to 1x, no difference.

Debug: `runuser -u steamos -- touch /tmp/quest1-frametrace` records 3 s of vrcompositor's frame loop (vblank ticks,
display events, fence waits, acquires, submits, presents, with their thread) in `/tmp/quest1-frametrace.txt`.

## 2026-11-08: vrcompositor's CPU and GPU now overlap (55 -> 68-72 fps)

vrcompositor's render thread read its GPU timestamps with `vkGetQueryPoolResults(..., VK_QUERY_RESULT_WAIT_BIT)` right
after submitting each frame. The blob implements the wait as a `usleep` loop, so the thread slept until the GPU had
finished the frame (55 % of its time in `nanosleep`, sampled through /proc wchan and eu-stack) and only then recorded
the next one: ~5 ms of CPU and ~12 ms of GPU in series, 55 fps. The timestamps only feed its frame-timing statistics,
so the compat layer (`quest1_compat.c`, `GetQueryPoolResults`) returns at once: the results when ready, else the last
ones read for the same queries, while a helper thread (`q1-queryresults`) waits for the real ones for the next call.
`qrwait` in `/tmp/quest1-layer` restores the plain wait. No visible change in snapshots; vrcompositor rotates several
command buffers, so recording the next frame while the GPU runs the previous one is safe.

Measured on the table, panels forced on, both controllers seen by the cameras and drawn, dashboard shown (`bench4.sh`
style: the dashboard "in use" = both controllers emulated in front of the head, the right laser sweeping the panel and
its stick scrolling, plus Steam switching pages every 1.2 s):

| Case | Before | After |
| --- | --- | --- |
| Dashboard | 56.0 fps | 71.7 fps |
| Dashboard in use | 55.2 fps | 68.5 fps (min 66.4) |
| Passthrough + dashboard | - | 71.8 fps |
| Passthrough + dashboard in use | - | 68.6 fps |

GPU per frame: ~11.7-11.9 ms with the Aurora environment, ~8 ms with passthrough (it replaces the environment).
Of the 11.8 ms: vrcompositor's distortion pass ~2 ms per eye (1440x1600), the Aurora environment ~4 ms, the two
controller models ~2 ms, the dashboard overlays (4x MSAA system layer) the rest. In use, the render thread takes
5.6-6.3 ms a frame (Steam's page changes and pointer events), on top of Steam's own load on the big cores.


## Notes moved from the to-do list (2026-11-08): Performance

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- Target (user, 2026-11-05): 72 fps with a usable Steam (the dashboard is very slow), with headroom left
  for streaming and desktop mode. Fewer translation/emulation layers is an avenue to weigh.
- 2026-11-06 night: 72 fps with the dashboard shown, head still, passthrough on (was 53): vkCmdUpdateBuffer
  staging, UBWC scanout buffers, 4 swapchain images (docs/direct-scanout.md). Measured on a table with the panels
  forced on; to confirm worn, with the controllers in view (they cost ~5 ms of GPU a frame, see below) and
  moving the head (Monado's warp). Next: the LSE trap path (do_undefinstr takes a global spinlock per trap and
  emulate_atomic does two exclusive loops: ~18 % of vrcompositor's render thread), the passthrough mesh pass
  (~1.4 ms per eye), the controller models.
- 2026-11-07: worn it was 37-46 fps (user: "a bit better"): ~18 ms of GPU with the controllers in view, each of
  their parts in a render pass of its own. vrcompositor now renders straight to memory (RenderMode=Direct, SteamVR
  only): 14.1 -> 9.3 ms a frame on the table, 72 fps with the dashboard. To measure worn again. The controller
  models stay as they are (user: no visible change); the ovrstub log flood (~850 kernel log lines a second with the
  controllers on) is gone.
- Memory (user, 2026-11-05: "this saturation problem has to be handled properly"): right after boot, with
  SteamVR up, only ~500 MB is available and ~550 MB is already swapped (zram). Per process (Pss + swap
  + KGSL): Steam's webhelpers ~1.65 GB (two of them with 270 + 185 MB of GPU memory), vrcompositor
  ~610 MB (470 MB GPU), vrwebhelper (dashboard) ~560 MB (274 MB GPU), steam ~130 MB; KGSL total
  1.26 GB. After ~12 stack restarts in one boot the headset fell to 12-15 fps (kswapd 35 %, GPU trace
  buffer allocation failing): reboot rather than restart the stack many times. Leads: Steam's
  gamepadui window rendered in Xvfb for nobody, CEF memory flags, vrcompositor's textures,
  extra_free_kbytes so kswapd starts before allocations stall.
  2026-11-05 evening: holo.img's loop device now uses direct I/O (335 MB of double page cache gone), and
  vrclient's 256 MB transfer ring (one per OpenVR Vulkan process: vrcompositor, the dashboard, Steam's
  webhelper, q1desktop, every game) is backed on first CPU touch (kernel/kgsl-lazy.patch). Next: zram
  with zstd/lz4 instead of lzo, Steam's webhelper ring (fully used: its CPU-drawn pages), the dashboard's
  and Steam's CEF processes.
  2026-11-16: Steam's webhelper ring no longer fills up. The webhelper writes each frame of its VR pages into
  the ring and goes all the way round it ("Ring Buffer Wrapped!" in `vrclient_steamwebhelper.txt`, every ~4 s
  while a page animates), so on first touch alone all 256 MB ended up backed for a few 8 MB frames in flight.
  Now, when a run of 16 pages needs memory, the kernel takes the run 3/8 of the ring behind it (96 MB back,
  more than ten frames, long consumed by the GPU): the GPU's pagetable points it at the scratch page again, the
  CPU mapping is zapped, and its pages move to the new run (no allocation, no zeroing). Only for lazy
  allocations of 128 MB and more, mapped once. Pages get their memory 16 at a time, one GPU pagetable update
  per run. Measured with a page animating in the open dashboard: the ring's resident size (its `/dev/kgsl-3d0`
  mapping in smaps) 112 MB instead of 256, KGSL's `page_alloc` flat at 508-524 MB over 40 wraps, the pages
  drawn right (snapshot), no KGSL fault in the kernel log.
- vrcompositor, head still, panels on (2026-11-02): 22-28 fps in the morning, 36 with Monado's "early"
  ack, 45 with the layer's present waits returning at once. The limit is GPU time: the kgsl trace
  (adreno_cmdbatch_retired start/retire ticks) shows vrcompositor's one batch per frame running
  ~17.8 ms (gpu_busy_percentage under-reports, ~40 %). The layer's profiler (`touch
  /tmp/quest1-gputime`) splits it per eye: 12 scene passes at 1500x1664 (~5.6 ms, the controller
  models ~1.5 ms of it) and the distortion pass at 1440x1600 (~3.2 ms). Tried without useful gain:
  merging the scene passes (same time merged), dropping the distortion draws (-3 to -4 ms only),
  GpuSpeed.gpuSpeedRenderTargetScale (the scene stays 1500x1664), live vrcmd settings
  (enableSimplifiedShaders, overlay quality, skydome, supersampleScale: < 1 ms), SteamVR's realtime
  priority, GPU bus floors, Steam on the little cores. Left: lighter controller models, Facet, or
  ~45 fps with a clean 72 Hz re-projection. Never lower the resolution (user: it is already low). Tracking on all 8
  cores (it is pinned to the busy little cores) seemed to make the shaking worse: back to 0-3.
- SteamVR's Facet renderer (tip from a user, 2026-11-02) runs and draws correctly behind
  `/etc/quest1-facet` (off by default, `src/vklayer-steamvr/quest1_facet.c`): ~29-32 fps, eye passes
  6-7 ms each. Needs a fair A/B against the old renderer in one quiet window
  (`/root/facet-iter2.sh 0|1 <dir>`), with the dashboard shown (dropped stencil dynamic states).
  Leave it off unless it wins.
- Light, safe overclocks (user, 2026-11-03): GPU (A540 max 710 MHz on the Quest 1) and CPU OPPs a
  step above stock, only within ranges other MSM8998 devices run stable, watching tsens and the
  fan. Kernel DT/OPP tables, so a new boot image (fastboot boot only).

- User, 2026-11-02 (after the present-wait, UBWC warp and memory changes): "no more shaking, much
  better perf", but controllers are still not smooth (vrcompositor's frame rate), and the dashboard
  and Steam's UI lag.
- The controllers cost ~10 fps (2026-11-03, headset on a table, dashboard shown, no re-projection):
  ~46 fps while SteamVR draws no controller, 34-36 fps with both drawn (vrcompositor's GPU batch
  20 -> 25-27 ms). The layer's profiler shows each visible controller as a ~0.6 ms pass (9792
  vertices, the body) plus 6 small passes (~0.1 ms each, the buttons), per eye: ~5 ms a frame.
  Monado's build, achromatic distortion and the vm settings made no difference (bench in
  /root/bench-20261103/). Next: why each render model component is its own render pass, and a
  lighter render model (could also fix the Oculus button texture below).
- Frame rate drops while the controllers move fast, until they stop (user, 2026-11-03): Meta's
  controller tracking threads (CtrllrCam, CtrlTracking, SCHED_FIFO on cores 0-3) work harder. In
  part (only in part) the laser pointer passing over Steam UI elements: their hover animations cost
  frames (user).
- Re-projection off when the headset is put on, then swinging slowly into place while fresh frames
  sit right (user, 2026-11-03): Monado's warp averaged the device-to-LOCAL rotation `o` at 5 % a
  frame and never reset it, but driver_quest1's LOCAL space is created at the head's yaw with each
  SteamVR start. Now seeded again per layer connection and when far for 8 frames (comp_window_mdp.c);
  to confirm in the headset after a SteamVR restart.
- Slim the install: drop what this headset never uses (other controllers' render models, SteamVR
  Home if present, etc.): less storage, memory and load time (user, 2026-11-03).
- Steam's UI and the dashboard lag, and so does Steam's VR keyboard (it is Steam's: it types fine,
  the lag is Steam's UI). Faster Steam fixes both (user, 2026-11-03).
  Measured 2026-11-06 (CDP, arrow keys every 150 ms on the library home): requestAnimationFrame falls from 60 to
  ~9 fps (median frame 100 ms, max ~470 ms). The renderer's main thread runs ~80 % of a big core (libcef + V8:
  the gamepadui's own work), the GPU process's VizCompositorThread ~70 % (half of it memcpy: the off-screen
  frames copied for the VR overlay), the browser process uploads them with Mesa GL (libgallium). Steam itself
  pins its webhelpers to CPUs 2-6 (two little, three big cores; `STEAM_DESKTOP_APP_AFFINITY_LIST` is read but
  unset), though the hot threads ran on the big ones. Leads: fewer copies on the overlay path (shared textures
  instead of the CPU fallback), less UI work (animations, blur).
- LSE atomics emulation (kernel/lse_emul.c): ~100,000 traps/s while SteamVR runs (vrserver ~38k,
  vrcompositor ~29k, steamwebhelper ~24k), 0.8 us each on a big core and 1.6 us on a little one,
  against ~20 ns native: ~10-15 % of one core. Make the emulation itself faster (trap path, hook
  lookup, decode). Not binary rewriting: patched Valve binaries break with Steam updates and
  can't be shipped (user, 2026-11-03). (2026-11-30: one user access window per trap, see the top of this page.)
- The kernel logs "SPI transaction rejected by SyncBoss" / "Bad magic number 0xcacacaca" several
  times a minute (2026-11-03): check against Android, and whether IMU or controller data is lost.
- Lens distortion in Monado's warp (`/etc/quest1-warp-lens` = 1, off by default): vrcompositor hands
  over undistorted eyes, Monado does distortion, chromatic aberration and re-projection in one pass
  like Meta's TimeWarp. Geometry right since Meta's lens centre (2026-11-03), but vrcompositor's
  distortion pass costs the same as a copy (3.6 ms per eye, bandwidth) and the warp then runs at
  every vsync with 3 samples: more GPU in total. Compare sharpness with the user once perf allows.

## Trembling: how to watch for it (2026-11-09)

The user saw no trembling or image jumps left, worn and with load, once late commits, the 71.82 Hz vsync, the head
prediction and the render pose were fixed (sections above). To check that it has not come back: Monado's
`warp prediction error` and `late commit` lines, the compat layer's `pose wait ... ran out`. Tools (on the headset,
temporary): /root/tmp/jitter.sh (its Steam load flashes the page: never while the user wears the headset),
posegap.py, measure.sh on|off.

## Notes moved from the to-do list (2026-11-12)

- After each put-on, ~10 s where every commit blocked ~10.7 ms in `MSMFB_ATOMIC_COMMIT` (a frame late each),
  reproduced without wearing it (2026-11-08: `/run/quest1-standby` for 6 s, then panels on: 58 then 3 late commits in
  two 2 s windows). The user does not notice it (2026-11-12): not pursued.
- Frame rate drops while the controllers moved fast: it was Steam's UI lagging as the pointer went over a Steam
  page, fixed with the Steam UI work above; vrcompositor's frame rate is solid now (user, 2026-11-12).
- Frames vrcompositor itself does not render (69-71 fps worn) repeat their content ("Trembling: how to watch for it"
  above). The user sees no effect of it (2026-11-12): not pursued.
- Desktop mode itself no longer makes the headset lag; heavy desktop apps can, which is part of the general
  performance work (user, 2026-11-12).

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- Storage (development headset): the development leftovers are deleted (user's go, 2026-11-17: `.debug`, the old
  monado-service and library copies, `tmp`, `stream-crash-*`, old audio logs, the package cache): 5.8 GB free of the
  24 GB image, was 2.2. Left: check what grows over a day of use (`du` before/after); the full install wipes the
  headset anyway (user).
- A whole-system freeze (SSH too; ping fine): desktop mode open with Discover searching, headset on the forehead, then
  put on: SteamVR froze first (Monado still ran), then everything. Same symptom at 18:43 right after a stack restart
  and a stream start. Not reproduced since; a capture to the PC (dmesg -w and a 10 s snapshot of memory, load, top
  and D-state tasks over the USB link) catches the next one: keep one running during tests. The capture of
  19:13-19:25 (desktop mode, Discover, Dolphin, no freeze): available memory down to 256 MB, swap-out up to 2165
  pages/s, load 17-20, Discover and Dolphin each in D >5 s waiting on pages: memory pressure is the first suspect.
  Measured 2026-11-16 22:42 (stream running, nobody wearing it): the desktop alone takes ~0.75 GB (MemAvailable 0.48
  -> 0.29 GB, +0.4 GB in zram) and the load goes 11 -> 18 while it starts; Baloo, Discover's notifier, ibus and
  kaccess are now off (holo-desktop.sh, ~0.1 GB). Next if it freezes again: what else to trim (plasmashell 0.3 GB, the
  Steam webhelpers 0.65 GB), or stop the desktop's apps first under pressure (no PSI on 4.4: a MemAvailable watch).
  2026-11-17 (night, autonomous): under the user's load (stream-load.sh: desktop mode plus 500 MB) MemAvailable fell to
  ~140 MB, vrcompositor to 56 fps for a few seconds and vrlink's pictures came with gaps of ~100 ms (the shim's flash
  log): a stutter the user may see as a flash and a tremble. No freeze. At 02:07 the headset powered itself off
  cleanly with nothing special running (673 MB available, 71 fps): logind "The system will power off now!", no power
  key event (logind ignores it), after ~4.5 h of panels, stream and benches with only the PC's USB port charging. Most
  likely the battery's critical level (UPower powers off at 2 %): check the battery's level when it comes back
  (`/run/vpower`, Steam's battery icon), and charge it before long benches. The journal lives in RAM but goes to the
  kernel log, which pstore keeps across a reboot: at the next boot read `/sys/fs/pstore/console-ramoops*` for what
  asked for the power-off (UPower, Steam or other).

- Performance (docs/performance.md): GPU-bound, ~12.4 of 13.9 ms a frame. Levers left, all visible, so the user
  decides: achromatic distortion (vrcompositor's distortion pass is ~2 ms per eye), a lighter environment than Aurora
  (~4 ms; passthrough itself is cheaper), simpler controller models (~2 ms), the 4x MSAA of the dashboard layer.
  Also: the LSE atomics Valve's binaries trap on (~100,000 a second idle: 0.22 of a core with 2026-11-30's single
  window and 0.08 without software PAN, docs/performance.md): what is left is the exception itself;
  Meta's tracking threads starving when worn (Android pins syncboss to CPUs 0-3); memory (~500 MB available after
  boot; kswapd and loop0 busy while Steam is used).

- Steam's VR UI frame rate (user, 2026-11-12: SteamVR itself is very fluid, Steam is "usable" but needs more
  performance): ~10 fps while a page animates, any damage size. The GPU is the limit now (100 % busy):
  ~24 ms of GPU per Steam frame in the gaps vrcompositor leaves, for the full composite of the 1920x1080 page, its
  capture and readback. Find what costs that much (backdrop-filter blurs? the capture copy? ANGLE on this blob), or
  avoid the readback: frames from the GPU process to vrcompositor without the CPU (CEF OSR has no shared texture
  path in Steam on Linux: only CChromePainterSharedBuffer). A lower device scale is visible (user's call; it was never measured, and vrcompositor drew the page then. Decided and done on
  2026-12-25, for the dashboard's page). UBWC images and a memory cache in
  the Vulkan shim took a page animation from 11.5 to 20 fps (docs/steam-gpu.md), but both are off again (corrupted
  UI worn): find which images ANGLE needs mutable and keep the rest compressed. Not
  RenderMode=Direct for Steam: it froze the headset (2026-11-08). Must leave room for streaming later (user).
- Steam's VR page, the CPU side of each frame (2026-12-04, measured with the page animated: the browser's main thread
  41 % in memcpy, 35 % in the kernel, 15 % in Mesa llvmpipe; the page 22-24 fps). The ring's faults went with runs of
  256 pages (2026-12-05, docs/performance.md). Lead left:
  - Skip the copy of each frame into the llvmpipe texture (22 % of OnPaint) by answering vrclient's readback of it
    straight from Chromium's frame, if that readback comes within the same OnPaint. Steam's glTexSubImage2D is
    reachable (SDL_GL_GetProcAddress, src/memtrim); vrclient's read is not: a test build of memtrim that wrapped
    glXGetProcAddress and exported glGetTexImage saw no call from it (vrclient.so imports glXGetProcAddress and
    names glGetTexImage). Find how it binds them first.
- Steam's VR overlay copy runs on llvmpipe (user, 2026-11-10: the CPU at ~100 % when the pointer moves over a Steam
  page): the pages render on the Adreno (webhelper GPU process, ANGLE Vulkan), but Steam's browser process copies
  each frame for the VR overlay with GLX on Mesa llvmpipe (`webhelper_vr.txt` "Loaded GL 4.5", docs/steam-gpu.md
  "Known issues"). Move that copy to the GPU. Tried 2026-11-16 (docs/steam-gpu.md "The browser process on ANGLE"):
  it works and pays (browser 20 -> 8-13 % of a core, vrcompositor 72 instead of 61-66 fps while a page animates),
  but vrcompositor hung the GPU 5 minutes in (the only GPU hang of that boot): find why before shipping it.
  Again 2026-12-02 (`tools/headset-dev/browser-angle.patch`, docs/steam-gpu.md "The browser process on ANGLE,
  again"): the page 18-20 -> 35-55 fps, colours right; but hover latency 30 -> 160-280 ms (the GPU has ~2 ms a frame
  left for Steam, so every stage queues) and GPU page faults at one fixed address in several processes' contexts,
  then vrcompositor crashes in the Adreno driver. Needs: the faults' cause, and GPU freed for Steam (below).
- User's goal (2026-12-02): Steam's UI twice as fast and as instant as possible, no visual concession (MSAA may go),
  everything at ~72 fps. The GPU is the limit: dashboard shown and still, vrcompositor 7.35 ms a frame, Monado 2.6
  ms a vsync, ~28 % left for Steam's pages (docs/performance.md, 2026-12-03: what each draw costs; not storing the
  eyes' depth gained nothing, and 2.19 does not draw more than 2.17 did). Only 12-15 page frames a second reach
  the overlay (docs/performance.md, 2026-12-03 morning: a Chromium trace over CDP): each frame waits for the GPU
  process's readback, then for the browser's OnPaint (44-46 ms since its swizzle is gone); a page change reaches
  vrclient's upload ~125 ms later (median). Leads, measured there: vrclient's writes into its lazy upload
  ring in the browser (~21 % of OnPaint in kgsl-lazy faults: IOMMU remap and zap per 64 KiB); the 1920x1080 RGBA8
  pass of each page frame in the GPU process (~10 % of its pixels, its image read by nothing in the next frames'
  GPU work: find its consumer); the top bar's blur(100px) backdrop (2.1 of the 14-16 ms a page frame takes alone on
  the GPU; no MSAA there to drop).
- Clicks in Steam's VR UI (user, 2026-12-04: changing tabs or opening the quick menu is too slow; docs/performance.md,
  2026-12-05): the renderer's main thread spends 1.5-2.3 s of CPU a navigation, mostly Valve's JS. Leads left:
  - Valve's 70 `:root:has(...)` accent rules cost ~30 % of the style time of a click. Rewriting them in the page works
    but copies sp.css's 21.5k rules per window (+5-9 MB each). Rewrite sp.css once where Steam's browser reads it
    (the preload Steam already loads, src/memtrim), and keep the `data-q1hN` attributes from SharedJSContext, which
    opens every Steam window (set them before a new window first paints, or its accent colours show wrong).
  - Steam's own "Low Performance Mode" and "Reduce motion" settings cut work but change the look: the user's call.

- Memory, what is left after 2026-12-01 (docs/performance.md, the 2026-12-01 sections): vrclient's 256 MB upload ring
  in Steam's browser process keeps ~59 MB resident since 2026-12-05 (was ~112). Steam's UI renderer holds ~100 MB of
  live JavaScript heap (a forced GC gave 13-20 MB back): not garbage.
- A GPU page fault in a Steam process at each SteamVR stop (`GPU PAGE FAULT: addr = 5CF978A00 ... steamwebhelper`, read
  translation fault, 3-8 lines ~4 s after `quest1-frame stop`). It happened on both kernels of 2026-12-05. The address is
  in no live buffer by then. It caused no visible harm. 2026-12-18: it is Steam's GPU process's, at an address it never
  allocated, not a buffer freed in the teardown (docs/steam-gpu.md, "The GPU page fault at each SteamVR stop").
  (The warp's output sets went from 4 to 3 on 2026-12-04, docs/performance.md.)
- Updates (user, 2026-11-17): Steam's client updates itself (kept on); SteamOS and SteamVR are never updated by the
  headset, only by this project when the user asks (a manual update of ours). The app's own update system must never
  delete the user's data on the headset. SteamOS and SteamVR updates must keep working without undoing our changes.
- Code layout (user, 2026-11-17): split the long sources into small modules that are easy to read and work in.
  Done (2026-11-17, the same binary byte for byte: `tools/same-binary.sh`, the layer being one translation unit):
  `quest1_scanout.c` (2088 lines), `quest1_compat.c` (3272), `quest1_modifier.c` (1939) and `quest1_display.c`
  (1803), each now a short file and parts of 50-600 lines named after it. Next: `quest1_wsi_x11.c` (1357, a unit of
  its own), the driver (`driver_quest1.cpp`, `controllers.cpp`) and Monado's `comp_window_mdp.c`: separate units or
  C++, so check those with a build and a run in the headset instead.
- Slim the install: drop what this headset never uses (other controllers' render models, etc.).
- The telemetry HAL's loop (docs/performance.md, 2026-11-11 heat): once an event cannot go to ovrstub's
  TelemetryService it retries with no pause (a core at 100 %, ~50000 log lines/s, fakelogd at 90 %). Stopping the HAL
  froze the tracking: make the stand-in accept the events, or find what it fails on.
  Status 2026-11-16: not looping now (HAL at 0 % since boot); ovrstub already accepts the oneway code 1 (528 bytes) it
  gets and frees the buffer, so the failing send is not a refusal. Suspect: ovrstub down or restarted while the HAL
  holds its TelemetryService handle (dead object, never fetched again). Next: restart ovrstub on a test boot and
  watch the HAL; if it loops, make the HAL unit `PartOf=android-ovrstub.service` (restart together, tracking waits).
- Storage hang: twice on 2026-11-12 (and earlier) the headset stopped answering (ping fine, sshd's banner timing out,
  a build or a test running); only a reboot helped, and the journal is not kept. Keep the journal (or pstore), then
  read q1-hangwatch's D-state stacks.
- A GPU page fault in a steamwebhelper (2026-11-12 20:28, during a stream) took vrcompositor's device with it
  (`vkQueueSubmit` -4): SteamVR restarted by itself. Again at 21:48, same fault address: the layer's "q1 display
  done" thread spun at 93 % in its fence wait for 5 s, then VK_ERROR_DEVICE_LOST and vrcompositor aborted.

## 2026-12-18: video nodes without udev's v4l_id block (boot trace)

Boot trace on the headset: kernel 3.4 s, initramfs and systemd to `Startup finished` at 15.0 s,
splash and Monado at 20.4 s; `quest1-video-nodes` started at 5.3 s and exited at 65.3 s (its full
60 s `timeout`); SteamVR at 65.5 s, Steam at 85.4 s. `systemd-analyze blame` had
`quest1-video-nodes.service` at 60.06 s.

Cause: `/usr/lib/udev/rules.d/60-persistent-v4l.rules` runs `IMPORT{program}="v4l_id $devnode"`
on every video node. On `/dev/video32` and `/dev/video33` that open waits for the venus firmware,
which is only reachable ~60 s into boot; udev logged "taking longer than 59s" at 66-67 s and killed
the workers at 186-187 s. Our `70-quest1-video.rules` (aliases and video group) came after it in
the same event and never ran, so `video-dec0`/`video-enc0` only existed from the old setup at
13.0 s (before the event was processed) or were missing, and the helper polled until the 60 s
ceiling. The 60 s itself was a safety timeout from 2026-11-11 for `udevadm trigger --settle`
hanging on zombie `v4l_id` processes.

The image now installs `/etc/udev/rules.d/60-persistent-v4l.rules` (same name, wins over
`/usr/lib`) copying the system rule and skipping `v4l_id` for `video32|video33`. The helper no
longer calls `udevadm trigger`: as root it waits for the two char devices (bounded loop), sets
`root:video` and mode 0660 and creates both aliases itself, then checks access as steamos. The unit
keeps only the 60 s `timeout` ceiling. `tools/test-video-nodes.py` covers the rules ordering and
the helper scenarios (already ready, aliases missing, wrong alias, delayed node, missing/non-device
timeout). Checked on the headset the same day (boot of 2026-12-18): `quest1-video-nodes` took
0.11–0.16 s, boot finished with 0 failed units and no 60 s hang; wlan0, audio and tracking came up.
A real Steam Link decode / Remote Play encode was not re-run for it.

## 2026-12-18: modem stages, readiness polls and boot dependencies (verified on the headset)

Boot trace on the headset earlier that day (after the video-node fix): kernel 3.415 s,
`multi-user.target` at 18.743 s, critical chain `multi-user.target` ← `quest1-steamvr` 18.539 s ←
`monado` 18.537 s ← `quest1-bootsplash` 13.124 s +5.410 s ← `holo-audio` 9.855 s +3.259 s ←
`android-modem` 3.298 s +6.528 s. `android-tracking-boot` took 4.199 s, `android-tracking-setup`
1.667 s, `NetworkManager` 13.251→14.838 s, `network.target` 14.895 s, `user@1000` 14.988→16.412 s,
Steam 16.621 s; `quest1-video-nodes` 0.11–0.16 s.

`device/holo-android-modem.sh` spent 2+1+1+2 = 6 s in fixed `sleep`s. It is split into three
stages, so only what the ADSP/tracking/audio need is on the critical path:

- `android-modem-prep.service`: by-name links, `/persist`, RFS dirs, `restart_level`
  (`android-tracking-setup.service` now waits for this, not for the whole modem);
- `android-modem.service`: `qrtr-ns` → `pd-mapper` → `rmt_storage`/`tftp_server` → subsystem reference
  → `servicemanager`/`vndservicemanager`; each daemon is polled with `wait_proc` (`pgrep -x`, exact
  name, up to 3 s) and only 0.2–0.3 s registration pauses remain. `holo-audio.service` and
  `android-tracking-boot.service` still wait for this core unit;
- `android-modem-wifi.service`: `cnss-daemon` → 0.5 s → `boot_wlan` (wlan0). `NetworkManager.service`
  starts after this unit (it must see wlan0; 2026-12-11), not after the core stage.

`steam.service` no longer has `network-online.target` in `After=`. Steam can start offline. On upstream,
order Steam after `holo-audio.service` so the initial PipeWire restart finishes first. The timings
below are from the development tree. The upstream port still needs a headset run.
`tests/test_boot_units.py` checks the three units and their ordering, the absence of multi-second
sleeps, `wait_proc` polling by exact name and its bound, and the unit dependencies of
NetworkManager, Steam, tracking setup/boot and audio. `python3 -m pytest tests/test_boot_units.py`
and `tools/ci/pr_checks.py origin/main` pass on the PC.

Measured on the headset after installing the new units and rebooting (2026-12-18): 0 failed units,
`android-modem-prep` 532 ms, `android-modem` 854 ms and `android-modem-wifi` 1.572 s (was 6.531 s in
one unit); `holo-audio` started at 7.982 s and was active at 9.852 s (before: started 9.754, took
3.166 s); `android-tracking-setup` 8.035→9.708 s; `android-tracking-boot` 4.398 s; `NetworkManager`
9.574→10.124 s; `user@1000` 10.170→11.627 s; Steam started at 11.816 s (before 16.621 s);
`quest1-bootsplash` 11.643→17.101 s; `monado` at 17.104 s; `quest1-steamvr` at 17.255 s;
`multi-user.target` at 13.855 s (before 18.535 s, and 18.743 s in the early trace). Kernel 3.401 s.
The critical chain is now `multi-user.target` ← `quest1-steamvr` ← `monado` ← `quest1-bootsplash`
(+5.453 s, the movie) ← `user@1000` (+1.455 s) ← `network.target` ← `wpa_supplicant` (which starts
at 12.476 s after `basic.target` at 3.173 s). `systemd-analyze time` reports 1 min 26.786 s of
userspace only because `quest1-apps.service` waits for the headset to be worn. Wlan0 connected, the `msm8998-cm710x` sound card registered, `q1trackd` and the tracking HAL active,
`q1splash` drew 270 frames with 0 failed commits.

Kernel-side candidates not changed here (needs a boot image rebuild): the 1.36 s gap before
`QPNP SMB2 probed` (qpnp-smb2/smb-lib probe sleeps), and config items (`KALLSYMS_ALL`, `DEBUG_FS`,
`FTRACE`, `SCHED_DEBUG`, `PM_DEBUG`, `DM_VERITY_FEC`). The splash movie still blocks Monado
(`quest1-bootsplash` notifies ready only at its end); moving that handoff is a separate change.
Smaller items still open on the userland side: `upower` (2.859 s), `android-tracking-boot`
(4.398 s) and the `wpa_supplicant` dependency that pulls `network.target` into the chain (Steam
starts before both).

## 2026-12-18: repeat of the upstream boot changes and follow-up measurements

Each trial used a RAM boot over USB. The headset runs the development fork, with its additional
services still present. For the PR #130 repeat, the on-device modem script and video helper matched
the PR byte for byte. Steam had the explicit audio dependency from the upstream port. This checks
those changes on the device, without claiming a fresh upstream installation.

The video helper took 137 ms. Modem prep, core and Wi-Fi took 534, 811 and 1594 ms.
Steam activated at 11.826 s, Monado at 17.214 s and SteamVR began starting at 17.219 s.
The splash showed 270 frames with zero failed commits. No units failed. The audio card,
wlan0, the sensors HAL and q1trackd were present. Service start times below use systemd's
monotonic timestamps from boot. They do not measure the first interactive frame.

### Charger and kernel configuration (#122, #126)

On a USB boot the charger queued a Type-C disable/enable cycle in the middle of probe and
then needed the same mutex in its initial status handlers. Queue that cycle only at the end
of successful probe. Keep both settling delays, the mutex, the cached boot status through
the worker's final status read, and the existing synchronous cancellation on teardown.

With the same ramdisk and device tree, the SMB2 probe message moved from 2.889734 to
1.476110 s. Userspace began at 1.986 s. The battery reported charging and good health,
USB was present and the PC port online. This did not exercise physical cable removal.

Disabling only KALLSYMS_ALL reduced Image.gz-dtb from 19,950,979 to 19,033,636 bytes.
MemTotal rose from 3,900,268 to 3,902,316 KiB. Userspace began at 1.986 s in both runs.
Keep KALLSYMS for function names. KGSL trace events and text symbols were present on the
trimmed boot. DEBUG_FS and FTRACE support the GPU tracing tools, and the power tools
read debugfs suspend statistics. Leave DM_VERITY_FEC alone to preserve integrity recovery.

Separate builds without SCHED_DEBUG or PM_DEBUG saved only 13,916 and 2,422 compressed
bytes respectively. The former also removed SYSRQ_SCHED_DEBUG. The latter disabled
PM_SLEEP_DEBUG and the 60 s DPM_WATCHDOG. Keep both. Those builds were compared on
the host only, without booting kernels missing those diagnostics.

### UPower (#129)

The original trace had UPower starting at 6.707 s, acquiring its bus name at 9.567 s and
quest1-battery starting at 9.618 s. On the repeat it ran from 6.755 to 9.613 s. Its five
power-supply enumeration warnings fell between 8.159 and 8.869 s. The battery helper started
at 9.635 s. The initial AC and battery status files under /run/vpower were in place at about
9.7 s, before Steam started at 11.826 s. The USB PC port was online even when the separate
USB supply said offline. The trace
does not attribute every millisecond inside upowerd.

### Session ordering (#124)

The vendor systemd-user-sessions.service explicitly waited for network.target. A drop-in
cannot subtract this dependency. A normal-priority generator now copies the installed vendor
unit on each reload, removing only the network.target token in After=. A local administrator
unit still wins. On the headset the generated unit retained home.mount, remote-fs.target and
nss-user-lookup.target. The user manager was ready at 5.336 s with network.target at 7.260 s.
On the preceding boot they were ready at 8.286 and 7.465 s respectively. SteamVR began
starting at 12.981 s. Wi-Fi came up on both boots.

### Combined boot and first battery reading (#129, revised)

Earlier playback changed the order. In the early movie trial Steam became active at
10.254 s while UPower became ready at 10.540 s and quest1-battery started at 10.543 s.
Keep UPower enabled and start the battery publisher independently. For the first reading
use the existing charge/current estimate and shutdown floor. Ask for averaged estimates
on subsequent updates only when UPower is active. Reject missing gauge samples.

On the final USB boot quest1-battery started at 4.488 s. The unchanged AC status file's
mtime corresponds to about 4.7 s, before UPower at 7.435 s. All five files were populated.
The fork's installed helper has different validation code, so this run applied the same
first-read rule to that helper. The upstream helper was tested separately with mock sysfs.

| Milestone | PR repeat | Combined boot |
| --- | ---: | ---: |
| SMB2 probe message | 2.890 s | 1.486 s |
| User manager active | 11.650 s | 5.127 s |
| Splash service starts | 11.664 s | 4.852 s |
| Steam first active | 11.826 s | 9.921 s |
| Monado starts | 17.214 s | 10.581 s |
| SteamVR starts | 17.219 s | 10.594 s |
| multi-user.target | 17.379 s | 10.742 s |

The combined boot had zero failed units, 270 movie frames, zero failed commits, valid
tracking, registered audio and wlan0. Steam shut down once about 15 s after its initial
launch on the last two runs. Its service became active again at 30.275 s on the final
boot. SteamVR and Monado had zero restarts. No core was logged. The cause of Steam's
exit is unresolved. Do not infer interactive readiness from the earlier service times.

### Startup movie audio wait (2026-12-18)

The movie now waits a bounded 8 s for `/run/quest1-audio-ready`, the Pulse socket and a
default sink other than `auto_null`, then plays sound and picture from one GStreamer
pipeline through `pulsesink` with no leaky queue or discarded samples. The worn boot
logged `holo-audio: card 0 ready` at 9.378 s and `q1splash-play: audio output ready` at
9.771 s. The movie showed 270 frames with 0 failed commits by 14.827 s and handed the
panels over at 20.543 s. `msm8998-cm710x` was registered and `quest1-output` was the
default sink. Steam started at 9.589 s, Monado at 10.838 s, SteamVR at 10.842 s (active
11.069 s) and `multi-user.target` at 11.071 s; 0 units failed. Steam still exited cleanly
once and restarted at 32 s, the same pre-existing self-shutdown seen above; the logs from
15:46–16:48 (before the new script was installed) show the same ~20 s exit-and-restart
cycle, and the second start stayed up.

### Boot investigations: the six open measurements (2026-12-18)

The six items on PR #130 now have code, host tests and headset samplers. Nothing here changes boot
behaviour yet; the only runtime changes are measurement markers with the same caps and timeout rules.

- Initramfs (`initrd/init`): logs `holo-init: phase=<name> t=<uptime>` at start, gadget, network,
  discover-start/discover, mount-start, userdata-mounted, loop-start/loop-mounted, root,
  handoff-start and switch-root. `analysis.parse_initramfs` times each stage and compares direct
  `userdata` against loop-backed `holo.img` installs; older logs parse as `legacy`.
- Visual timeline (`src/q1splash/q1splash.c`): new `q1splash: cached first frame on the panels` and
  `q1splash: first animated frame on the panels` markers join q1logo/splash/scanout markers.
  `parse_visual` measures from the kernel handoff (the bootloader logo is already lit) to each
  marker, flags black/blanked panels and a missed panel-blanking timeout. The timeouts stay 90 s
  (q1logo `GIVE_UP_S`) and 60 s (q1splash `Q1SPLASH_HOLD_S`), pinned by `tests/test_boot_investigations.py`.
- Services (`tools/headset-dev/boot-capture.py`): captures `systemctl show` properties, enabled unit
  files, sockets, timers, D-Bus services, unit/drop-in text and `systemd-analyze critical-chain`.
  `analysis.analyze_services` lists the critical chain and flags enabled-but-unstarted units by
  socket/D-Bus/timer activation, offline (`network-online.target`) sensitivity, recovery role and
  required-by/wanted-by/ordered-after dependencies before anything is disabled.
- GPU (`src/vklayer-steamvr/quest1_compat_{instance,device,pcache,pipelines}.c`): logs
  `timing: vkCreateInstance`, `vkCreateDevice (create, cache)`, pipeline cache load/write sizes and
  times, and each graphics/compute pipeline creation with cache size. `parse_gpu_log`/`compare_gpu`
  compare a cold and a warm cache run with the same driver and SteamVR.
- Disk I/O (`tools/headset-dev/boot-io.py`): JSONL samples of per-process interval `rchar`,
  `read_bytes`, `write_bytes`, `majflt`, `blkio_ticks`, D-state flags, disk sectors/io_ms and newly
  seen maps/fds for active processes. `analyze_io` ranks processes and lists the files of the heavy
  ones to find what delays the first interactive frame.
- Memory (`tools/headset-dev/boot-mem.py`): JSONL samples of MemAvailable/Swap, per-interval vmstat
  reclaim and swap counters, zram mm_stat and disk deltas. `analyze_memory --services` reports
  minimum available memory, low-memory intervals, direct reclaim/swap events, zram use and the unit
  starts inside each pressure window, to check whether overlapping launches trade a short chain for
  reclaim stalls.

Checks on this PC: `python3 -m pytest tests/test_boot_investigations.py` (12 passed), the host
compile of q1splash and the Vulkan layer, and `tools/ci/pr_checks.py origin/main` (0 errors). On the
headset, short time-limited runs of all three samplers worked and fed the CLI: `boot-capture.py`
captured 299 units, 66 enabled and 189 used, with the critical chain to steam.service (31.981 s),
monado.service (10.837 s) and quest1-steamvr.service (11.068 s); after a fix for template units and
`-.mount` (both made `systemctl show` abort whole batches), the enabled-but-unstarted list is 7 units
with their activation/dependency flags. `boot-io.py` and `boot-mem.py` produced JSONL that
`analyze_io`/`analyze_memory` parsed (no pressure in the idle sample).

Measured once on the headset (RAM boot of the rebuilt boot image with the new q1splash and Vulkan
layer installed, 2026-12-18, unworn): the initramfs `phase=` markers put kernel and initramfs setup
at 0-1.650 s, USB gadget/network/discovery at 1.650-1.670 s, userdata mount at 1.670-2.150 s, the
handoff at 2.150-2.380 s and switch_root at 2.380-2.460 s (`boot-investigate.py initramfs`: to
systemd 2.460 s). `systemd-analyze` reports `multi-user.target` reached after 8.702 s in userspace
(kernel ~2.35 s, so about 11.0 s from kernel start). The visual markers: q1logo logo on the panels
at 2.402 s (dmesg), q1splash cached first frame 10.097 s, first animated frame 10.654 s, 270 frames
with 0 failed commits ending 15.170 s, panels off when the headset was removed 15.441 s, and
SteamVR's direct scanout on the panels 20.582 s. `boot-investigate.py visual` measures
10.654->15.170 s and 15.170->20.582 s; the q1logo marker is only in dmesg and the q1splash/systemd
ones in the journal, so pass the two files separately (on the journal alone it warns of the missing
q1logo marker, and no handover line is logged when the headset was removed and q1splash powered the
panels off). GPU timings from the layer: vrcompositor `vkCreateInstance` 3.028 ms, `vkCreateDevice`
4.928 ms with a 128 KB pipeline cache loaded in 3.266 ms, and 17 graphics pipelines 18.575 ms in
total (max 3.125 ms, none >= 20 ms), no compute pipelines; Steam's webhelper had 2.7-2.8 ms
instances, 21.6-24.9 ms devices (create 21.1-21.8 ms) and a 7 KB cache. Steam first started at
9.919 s (UI ready 16.901 s), still exited cleanly once at 24.698 s as described above, and the
service's second start at 30.455 s reached UI ready at 34.445 s. Still open: a cold/warm cache
comparison, cold-start I/O and memory sampler runs (only idle samples so far), and the cause of
Steam's one clean exit per boot.

### Cold-start I/O, memory, services and GPU (2026-12-18)

Headset runs of the samplers with the new markers and log lines installed (RAM boot, same boot as
above, measurements to ~99 s uptime):

- **Disk I/O** (`boot-io.py`, 4 Hz, 195 samples from 4.15 to 88.81 s): processes logged 1.30 GB
  `rchar`, 1.62 GB `read_bytes`, 31.5 MB `write_bytes`, 5068 major faults and 11.0 s blocked on
  storage. `sda10` read 902 MB in 25.0 s of I/O time. In the boot window to 25 s the heavy readers
  were `steamwebhelper` 348 MB read / 1608 major faults / 1.64 s blocked, `steam` 177 MB / 993 /
  1.22 s, `vrserver` 43 MB / 252 / 0.36 s, `vrcompositor` 20 MB / 44 / 0.20 s, `systemd` 167 MB,
  `Xvfb` 53 MB, `trackingservice` 32 MB and `udev-worker` 18.7 MB read but 2.04 s blocked (the
  largest blocked time, mostly D-state while udev loads libraries and `hwdb.bin`). `q1splash` read
  219 MB through `read` syscalls with no storage reads (overlay/loop cache). Files listed for the
  heavy processes were their binaries and shared libraries (Steam's arm64 tree, libSDL3, codecs,
  llvmpipe/CEF pieces), not data files.
- **Memory** (`boot-mem.py`, 370 samples from 4.15 to 98.16 s): MemAvailable fell from 3.42 GB to
  1.50 GB, minimum 1.31 GB at 60.5 s; 5373 major faults, 0 `allocstall`, 0 direct reclaim or
  kswapd scans, 0 swap-in/out pages, zram only its 4 KB header (never compressed anything). No
  low-memory interval or pressure event in the boot window: the sampler sees no reclaim stalls
  that overlapping launches could worsen before ~99 s (later Steam UI and game load are outside it).
- **Services** (`boot-capture.py` at 63.63 s): 300 units, 67 enabled, 186 used, 7 enabled but not
  started (`NetworkManager-dispatcher.service` D-Bus, `ostree-boot-complete.service` and
  `ostree-remount.service`, `q1-update-verify.service`, `quest1-bootlogo.service`,
  `quest1-charge-poweroff.service`, `quest1-swapfile.service`). The critical chains emitted by
  `systemd-analyze` reach `multi-user.target` at 11.033 s, through `quest1-io.service` (4.459 s)
  and `q1-perfhud.service` -> `quest1-steamvr.service` (11.030 s); `monado.service` (10.785 s)
  comes through `android-hwservicemanager`, `android-gralloc` (5.396 s) and
  `quest1-bootsplash.service` (6.105 s); `steam.service` shows a chain through
  `q1-steamui-patch.service` at 31.055 s -> 31.091 s because this capture caught #1's restarted
  Steam (second start), not the first one at ~9 s.
- **GPU** (Vulkan layer `timing:` lines across several SteamVR starts): with the 115 KB
  `vrcompositor.pcache` loaded, `vkCreateInstance` 2.6-3.6 ms, `vkCreateDevice` 1.4-2.2 ms
  (cache load 0.2-1.1 ms) and 14 graphics pipelines 11-18 ms total (first 0.5-0.9 ms, max 2 ms),
  no compute pipelines. A run starting from an empty cache (`pipeline cache load 0 KB in 7.5 ms`,
  14 pipelines) created them in 306 ms (7 pipelines >= 20 ms, max 109 ms) and another one in
  291 ms (6 >= 20 ms, max 107 ms), then wrote 115 KB in 3.9-4.7 ms; the earlier 128 KB cache
  started 17 pipelines in 25 ms (none >= 20 ms). So the warm cache saves ~280 ms of pipeline
  compilation and up to ~105 ms of single-stall time at vrcompositor startup.

### Steam's one clean exit: `StartVRDashboard` before Steam's startup (#1, 2026-12-18)

A failed boot (21:35) logged, in `console_log.txt`, `STARTUP gamepad main window painted at
+9889ms after launch` and `System startup time: 9.31 seconds` at 21:35:01. `vrserver.txt` logged
vrserver start 21:34:53.354, `Steam INIT` 21:34:55.286, vrcmd connect 21:35:01.149, vrcompositor
connect 21:35:01.386 and `[Steam] Connected to Steam, calling StartVRDashboard` 21:35:01.525,
then `Steam SHUTDOWN` 21:35:03.304; `steam.service` restarted Steam at ~21:35:12 and that second
start stayed up (`NRestarts=1`). A diagnostic `LD_PRELOAD` showed the main `steam` process left
with status 0 without reaching an interposed `_exit`, and only after the `steam.client` VR
connection (21:35:01.684): the exit is inside Steam, not our services.

Delaying only `quest1-steamvr` (`ExecStartPre=/bin/sleep` drop-in) made Steam survive:
`sleep 4` at 21:37 gave `System startup time: 9.05` at 21:37:03 and `StartVRDashboard` at
21:37:08.108 (`NRestarts=0`); `sleep 2` survived on three straight boots (21:42-21:44), with
`StartVRDashboard` 1.5-1.6 s after the `System startup time` line, while the failing boot's call
arrived 0.5 s before it. The call lands ~0.3-0.5 s after vrcmd connects (vrcmd ->
vrcompositor -> `StartVRDashboard`) and vrcmd was started 8 s after `quest1-steamvr`.

The fix replaces that fixed 8 s `ExecStartPre` of `quest1-vrsession.service` with
`/usr/local/sbin/quest1-wait-steam` (`device/holo-frame-mode.sh`): it reads
`ActiveEnterTimestamp` of `steam.service` (`--timestamp=unix`), accepts a `STARTUP gamepad main
window painted` line from `console_log.txt` already written since that start (vrserver restarted
while Steam stays up), otherwise polls the log from its current size for the next painted line,
sleeps a 2 s margin after it, and enforces the old 8 s minimum. Bounded at 20 s so SteamVR still
starts when Steam is absent or never paints. Verified on five consecutive boots (21:55, 21:56,
21:57, 21:58 and 21:59): Steam survived every time (`NRestarts=0`, no exit timestamp),
`StartVRDashboard` came 2.1-2.5 s after the painted second (e.g. painted 21:55:56, +9036 ms;
StartVRDashboard 21:55:59.290) and vrcmd started at 20.4-20.9 s. Steam's first start no longer
loses the ~15 s detour to the second start (first UI ready was ~16.9 s, second ~34.4 s before).
Host tests: `tests/test_vrsession_wait.py` (5 cases: current-run marker, stale marker polled,
timeout, inactive steam, unit wiring).

## 2026-12-18: boot-critical fixes verified on the headset (reload guard, audio batch, udev v4l)

Four follow-up fixes from the same day's boot trace, each installed on the headset and verified over a
RAM boot. All four keep the boot dependency graph unchanged; the time saved is inside the units.

- **`wait_proc` without `pgrep`** (`device/holo-android-modem.sh`): the five cold `pgrep -x` spawns in
  the `rpc` stage reloaded procps through an I/O-saturated disk and kept `android-modem-rpc` running
  from 5.007 s to 7.051 s even though the daemons were up by 5.53 s. `wait_proc` now scans
  `/proc/[0-9]*/comm` with the shell's `read` (still exact comm name, still 60 x 50 ms bound, no `-f`).
  Host test in `tests/test_boot_units.py` runs the real function against a live process and a missing
  name with a stubbed `sleep`.
- **The v72 hands drop-in reloads only when it changed** (`device/holo-android-tracking.sh`):
  `setup()` runs `v72_dropin` every boot before trackingservice. Unconditional `systemctl daemon-reload`
  took ~1.3 s and blocks PID 1, stalling every unit that completed meanwhile (modem-rpc, upower,
  tracking setup); `v72_dropin` now writes `$D.new`, compares with `cmp -s` against the existing
  `/run` drop-in, and calls `daemon-reload` only when the file was written or removed (or an old
  `/etc` copy was deleted). Boot `c7a6241c`: no `Reloading` in dmesg, 0 failed units,
  `multi-user.target` at 9.70 s. Host test executes the function with redirected paths and stubs:
  no change -> no reload, old copy removed -> one reload, new drop-in -> one reload, unchanged ->
  none.
- **Static mixer batched into one `amixer`** (`device/holo-audio.sh`): 25 separate `amixer` forks took
  about 1 s of the 3.3 s `holo-audio` service. The same `cset` commands now go to one
  `amixer -q -c "$c" -s` through stdin; `amixer -s` exits 0 even for a missing control, so the script
  relies on the card's fixed control names (verified on the headset: `EQ Pre Gain` 10, `MIC Volume`
  11,11, `EQ Band 1` 25 / `EQ Band 19` 28, `PRIM_MI2S_RX Format` S24_3LE). Boot `0d137da4`:
  `holo-audio` 6.413 -> 8.134 s (1.72 s; before the batch it took 2.12 s), `multi-user` 9.533 s,
  `quest1-vrsession` 20.296 s, Steam painted +9809 ms, system startup 9.26 s. An instrumented boot
  (`86035fc2`) split the remaining time: card found 7.295 s after ADSP ONLINE at 6.432 s, mixer done
  7.372 (78 ms), route done 7.388, card ready 7.475, PipeWire done 7.650; the ~0.86 s before the card
  appears is kernel firmware/card registration, not the script. Dashboard was 19.564 s monotonic,
  painted +8859 ms (8.27 s Steam active), startup 9.27 s.
- **udev skips `v4l_id` on all video nodes** (`device/holo-steam-session.sh`): the earlier override
  stopped `v4l_id` from blocking the udev event on the venus nodes (video32/33), but `v4l_id` on the
  camera/JPEG nodes raised a full kernel WARNING stack dump per node (`Bad caps for driver , 2`) around
  5.9 s while units waited. The rule now jumps over `IMPORT{program}="v4l_id
  $devnode"` for every `video*` (`KERNEL=="video*", GOTO="persistent_v4l_no_id"`), while `path_id` and
  the `/dev/v4l/by-path` links still run. Boot `ad8a253b`: the 5.9 s warning is gone, 7 by-path links
  intact, video nodes group `video`, no failed units, `NRestarts=0`; `holo-audio` 5.922 -> 8.067 s
  (card ready 7.349 s, card registers 6.992 after the cm710x SPI firmware load),
  `android-tracking-boot` 8.832 s, `quest1-bootsplash` 8.907 s, `monado` 8.911 s, Steam started
  8.125 s, SteamVR 9.156 s, `multi-user` 9.161 s, `quest1-vrsession` 19.296 s, Steam painted
  +9008 ms (`System startup time: 8.97 seconds`), dashboard 18.97 s monotonic.
  `tools/test-video-nodes.py` passes; `tests/test_boot_units.py` checks the rule heredoc.

Still open on the userland side: 22 `Bad caps` WARNING stacks remain at 8.46-8.57 s and 9.59-9.63 s
from WirePlumber and trackingservice opening the camera/JPEG nodes (kernel `v4l_querycap` warns by
design; console is `console=none` so it is not a serial stall, left alone), 64 `ufshcd_ioctl: User
buffer is NULL!` lines at 4.43-5.07 s from the udev `blkid` probe on the UFS disk, `upower`
(3.823 s, D-Bus delay while `quest1-battery` already publishes at 4.58 s),
`android-tracking-boot` (3.82 s blocking transaction), `quest1-bootsplash` (3.888 s), `dev-sda10` /
`dev-zram0` / `systemd-udev-trigger`, the `user@0` start at 27.16 s, and `wpa_supplicant` starting
at 14.06 s.

## 2026-12-19 Steam readiness during log rotation

Three host cases reproduced the missing log, rotation and truncation failures in
`quest1-wait-steam`. All three passed after checking the file before each changed-log scan.
On the headset as steamos, the revised helper took 8.081 s against an already painted Steam
session (8 s minimum). This measures the restart path only.

## 2026-12-19 Overlap the splash audio wait with compositor startup

The previous boot reached tracking readiness at 8.832 s and splash readiness at
8.907 s. With the same tracking dependency, removing the splash wait could have
advanced Monado by only 75 ms on that trace. This is a bound for that trace,
not a measured speedup. The cached logo now releases the systemd ordering
dependency while the decoder waits for audio. Panel takeover still waits for
the end of playback. See [frame-mode.md](frame-mode.md).

The headset compiled the new player and ran the silent playback and lock
harnesses in a temporary directory. No installed binary changed. Compare
tracking, splash, Monado and dashboard times together on a future cold boot.

A follow-up on the running headset decoded all 270 frames in 4.603 s with
GStreamer audio sent to fakesink and simulated panel commits. The cached
frame signalled readiness under a verified exclusive lock before the audio
probe completed. The Steam helper took 8.057 s on the painted session.

## 2026-12-19 Repeated CPU placement scans in android-tracking-boot (#127)

The 3.823 s transaction ended 3 ms after q1handsd became active. The pose
bridge was active at 8.111 s. Hand startup ran from 7.830 to 8.829 s, including
775 ms before the main process (extraction, skeleton conversion and cleanup
together) and 224 ms to active. These intervals overlap the other services.
The repeated global ExecStartPost scans also occurred earlier on the dependency
chain, including the sensors HAL, broker and trackingservice.

On the same running headset, 14 alternating pairs compared the global scan
with the service-only scan in one Python process. Median 116.543 ms
(113.254–121.366) versus 0.443 ms (0.267–2.151). The comparison skipped
mounting, command-line reads and all writes, including scheduler changes.
The installed helper matched the source before the change. All 16 service
leaders already matched their intended CPU sets. Two global passes remain.
These warm measurements exclude interpreter startup and actual thread moves.
They cannot be added up to predict a boot saving. The 4.398 s issue baseline
and this boot both predate the change. Compare repeated cold boots, first
valid pose and interactive time before claiming a gain.

## 2026-12-19 Static hand preparation (#127)

The previous 775 ms estimate began at systemd's inactive exit. The individual
ExecStartPre monotonic timestamps start 7.5 ms earlier. Extraction ran from
7.822373 to 8.303986 s (482 ms), skeleton and mesh conversion took 269 ms,
and cleanup took 29 ms. The main process started at 8.604983 s. Tracking
setup finished at 6.281 s and trackingservice became active at 7.811 s.
Static conversion can now run in that interval, subject to CPU and disk load.

Five alternating pairs on the running headset used the same private mount
namespace, APK, q1handsd and tmpfs. Medians in milliseconds follow. Each total
is the median of complete trials, so the column medians need not sum to it.

| Warm preparation | Extract | Convert | Clean | Total | Unpacked bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| Python, all libraries | 136.56 | 201.28 | 12.20 | 350.06 | 14,180,200 |
| bsdtar, selected libraries | 37.84 | 212.72 | 13.13 | 264.26 | 6,855,952 |

All ten skeletons and meshes matched the running system byte for byte. These
measurements exclude systemd scheduling and mount setup. The 86 ms warm
saving does not establish a cold-boot gain. See [hand-tracking.md](hand-tracking.md).

## 2026-12-19 Hand conversion time is mostly Android library loading

The 269 ms recorded at boot covers the converter process. Five warm runs of
a temporary instrumented build on the headset isolated the work inside it.
Median dlopen time was 186.34 ms. Looking up the function and getting both
skeletons took about 0.03 ms. Mesh math took 0.13 ms. Reading the mesh and
writing both outputs took about 0.35 ms. Loading libandroid first took
128 ms by itself and left about 40 ms for the runtime. Lazy binding and
preloading did not improve the total. The warm runs cannot account for every
millisecond of that earlier cold boot.

Five rounds of temporary systemd jobs on the same running headset compared
the old three commands, the new helper with no existing outputs,
and a repeat with the same files. Wall times include systemd-run, mount
namespaces, extraction when needed, conversion and cleanup.

| Preparation | Median ms | Range ms |
| --- | ---: | ---: |
| Previous unit | 319 | 318–340 |
| New unit, first generation | 284 | 278–294 |
| New unit, reuse within this boot | 56 | 47–59 |

All 15 jobs produced byte-identical files compared with the running system.
A separate trial truncated a temporary mesh and verified regeneration and
subsequent reuse. The live hand daemon kept its PID with zero restarts.
These are warm systemd job times. Cold boot and wake remain unmeasured.

### Steam completion and retry

On the 2026-12-19 Samsung RAM boot, the first gamepad paint was at 00:12:37,
startup completion at 00:12:39, StartVRDashboard at 00:12:40.714 and Steam
shutdown at 00:12:42.634. The next run finished at 00:12:56 without a paint
marker. The timing alone cannot establish why Steam exited.

Running both wait helpers concurrently against that second run's log on
the headset took 20.10 s for paint and 8.01 s for completion (uptime clock).
The new helper reached the driver minimum. Neither helper launched vrcmd.
The 12.09 s difference applies to this missing-paint case only. Waiting for
completion can delay the dashboard when paint is early. The first retry
delay drops from 5 s to 1 s if Steam exits. Cold boot time and the effect
on the first exit still need a reboot measurement.

## 2026-12-19 Ported boot speed-ups: handoff drain, concurrent modem daemons, dashboard waits

Ported from the development fork's work and this branch's measurements. Every change has host tests; none has
had a headset boot yet, and PR #130 stays draft until one confirms them.

- **Initramfs handoff** (`initrd/init`): after `kill -9 -1` the fixed `sleep 0.2` becomes a bounded poll of
  `/proc` (`drain`): PID 1 is skipped, a process counts as live while its `exe` symlink exists (a zombie has
  none), in 10 ms steps, at most 500 ms, then the handover happens whatever is left. The fork's silent Samsung
  RAM boot of 2026-12-19 measured the handoff at 1.711 s and switch-root at 1.934 s: most of that 223 ms was the
  fixed sleep, the daemons leave in tens of milliseconds. `tests/test_boot_investigations.py` runs `drain`
  against fake proc trees (PID 1 alone, a zombie, and a live process). The drain's own handoff time on this
  branch's boot is unmeasured.
- **Modem `rpc` stage** (`device/holo-android-modem.sh`): `rmt_storage` and `tftp_server` launch together and
  are polled together instead of one after the other, removing one `wait_proc` round from the chain. The exact
  launch strings, the order and the polling rules are unchanged (`tests/test_boot_units.py` pins them). The
  2026-12-18 measurements put the whole core stage at 854 ms with the serial polls; the saving is the second
  poll's wait, unmeasured on the headset.
- **`quest1-apps` dashboard wait** (`device/holo-desktop.sh`): the 60 s wait for vrdashboard is skipped only
  when both SteamVR dashboard switches (`dashboard.enableDashboard`, `steamvr.startDashboardFromAppLaunch`) are
  explicitly false and `quest1-frame-dashboard.service` is inactive or failed; an unreadable, partial or true
  setting keeps the wait, and so does a unit that is still up, whose vrdashboard may still start.
  `tests/test_boot_units.py` covers every settings and unit-state case. The vrcompositor poll of quest1-apps
  and quest1-frame-dashboard now checks twice a second instead of every 2 s, same 60 s bound.
- **Tracking setup binder nodes** (`device/holo-android-tracking.sh`): all four binder nodes get the
  60-quest1-binder.rules modes (0666) before the non-root clients start, as ueventd would set them later.
  The fork's boot of 2026-12-19 had ashmemd fail to open Binder at 6.29 s and settingsserver at 7.89 s, before
  udev changed the metadata at 8.21 s; both recovered after one restart. The host test checks the modes on
  temporary files; a boot must confirm the aborts are gone.
- **First-boot swap** (`device/native-setup.sh`): the swapfile unit requires `/var/swap` to be mounted and
  orders after `systemd-remount-fs.service`; waiting for `local-fs.target` created a cycle through `tmp.mount`
  and `swap.target`. The fork's combined boot showed no cycle with the new ordering; this branch has not booted
  a first install since.
- **Dashboard opening** (`device/holo-frame-mode.sh`, `src/steamvr-quest1/vrdash.cpp`): the dashboard opens as
  soon as Steam's VR page has its overlay instead of a fixed 25 s (see [frame-mode.md](frame-mode.md#2026-12-19-the-dashboard-opens-when-steams-vr-page-is-there-ported-from-the-fork-2026-12-10)).

## 2026-12-22: vrcompositor died when the GPU's page tables found no free page

Worn, filming, with Chromium on Reddit (videos that start by themselves), Audacity, the desktop and the spectator stream:
SteamVR died, and Steam's web helpers with it. It died again on the next bench. Both times, in the kernel's log:

    RenderThread: page allocation failure: order:0, mode:0x2088020
    kgsl: _iommu_map_sg_sync_pc: map sg err
    Adreno-GSL: IOCTL_KGSL_GPUOBJ_ALLOC failed ... Allocation size: (39000 KB)

The memory itself had been given; mapping it into the GPU's address space needs a few pages for the page tables, which the
SMMU driver allocates under a spinlock: from the atomic reserve only, with no reclaim. The decoders' buffers of a few
videos (58 MB each at 1088x1920 before the stream's size is known, then 38 MB) had emptied it, with 260 MB of file cache a
zone still to reclaim. The refusal reaches the Adreno driver inside `vkCmdCopyBuffer` (the driver grows its own memory
there), which reads a null pointer. Our layer is not on that path, so it cannot try again in its place.

`kernel/kgsl-map-retry.patch`: when a mapping fails, kgsl allocates as many pages as its tables need where it may sleep (so
with reclaim), gives them back, and maps again, up to 8 times. Nothing is left mapped by the failed try (`arm_smmu_map_sg`
undoes it). Seen working in the user's next session: `kgsl: 39000 KB mapped on try 2, the atomic reserve was empty`, the
same 39 MB, and SteamVR went on. Before that, 12 rounds of three videos opened and closed with the overlay shown and
hidden, and 600 MB filled again and again during 39 MB GPU allocations (free memory down to 63 MB): no crash, no refusal,
but single GPU allocations of up to 2.1 s, which is a freeze for whoever wears it: still open.

**2026-12-28, the same refusal in two more places** (issue #292: vrcompositor died writing 484 bytes to address 0x410, inside our
`vkResetCommandBuffer`, as a Quest game started while another closed). Read in kgsl, the note of a buffer's address
(`_insert_gpuaddr`) was allocated under the page table's spinlock, from the atomic reserve too, and the small mapping (a guard page) did
not try again. `kernel/kgsl-addr-sleep.patch` allocates the note before the lock, with reclaim; `kgsl-map-retry.patch` now holds for both
kinds of mapping. Whether that crash came from there is not proven: the kernel's log of that start was gone. On the headset since
2026-12-29: started, three quarters of an hour of games one after another, nothing in the kernel's log.

Tried and dropped: smaller buffers while the decoder waits for the stream's size (`boot_capture`, `quest1_vdec.c`: 18 of the
size the client announced, 58 MB for 1088x1920, none of which holds a picture for a browser). At 320x240 the first video in
Chromium took venus down ("Core is in bad state", every packet buffer held), so the driver's CAPTURE format must not be
smaller than the stream. Opening a 1080p clip takes 47 to 87 MB of memory at its worst as it is.

A larger reserve (`vm.min_free_kbytes` 49152 to 81920) is not the fix: raising it on the running system came right before
the second crash.

## 2026-12-22: a real-time thread spun up to 50 ms giving back a lock (stream lags)

The user, worn, over Steam Link VR: the latency is better, but a few small lags. Monado's log of those 12 minutes: 71.8
pictures a second warped, but 1 to 8 pictures in 2 s received and never shown, in bursts. The layer's log at the same moments:
`pose wait ... (max 8.24, ran out 8)`: vrcompositor waits at each present until the driver has published the next frame's
pose, 8 ms at most. The 5 s windows with such a wait (52 of 161) held 158 of the 330 pictures lost, 3.0 a window against 1.6.
The simulated stream showed it once or twice in 40 s with the memory and the CPU busy.

Found by timing each step of the driver's answer (a test build), then a kernel trace stopped by the first late one, then a
profile of that one thread: Monado's answer came in 0.05 ms, and the driver's real-time display thread then stayed on its CPU
for 9 to 50 ms inside `futex_unlock_pi`, giving back the IPC connection's lock. Meta's 4.4 kernel has half of a series of
fixes: a thread that wants a priority-inheriting lock is put on the futex's list, lets go of the list's spinlock, and only
then goes on the lock's own list. Preempted between the two, it leaves the owner's unlock with a waiter it cannot hand the
lock to: -EAGAIN, again and again, by a real-time thread that keeps the CPU from the thread it waits for. During a stream the
driver's pose thread (for vrlink) uses that lock too, which the simulation does less.

(2026-12-25: the kernel is now Linux 4.4.302 as a whole, which holds all of this; the patch is gone, docs/kernel-security.md.)

`kernel/futex-pi-livelock.patch`: `kernel/locking/rtmutex.c` and `rtmutex_common.h` of Linux 4.4.302 as they are (the
tree's were 4.4.257's), and in `kernel/futex.c` the rest of that series (4.4.258 to 4.4.302): the waiter goes on both lists
before it lets go. Left out: the exit-state changes of 4.4.255, which this tree does not have.

| | before | after |
| --- | --- | --- |
| `tools/headset-dev/pilock.c`, longest unlock | 24.26 ms | 0.13 ms (3 runs, 75,000 rounds, none over 1 ms) |
| simulated stream, controllers, memory and CPU busy: longest pose wait | 6.9 to 8.25 ms | 1.8 ms |
| the same: waits run out in 40 s | 1 to 3 | 0 (2 runs) |

Correctness: 12 threads (3 real-time) taking one robust shared lock with lock, trylock and timeouts of 0 to 60 us under
signals, the counter equal to the locks taken (2 runs, 300,000 each); 400 owners killed while holding it, each seen by the
next. Not checked yet: a real stream, worn.

## 2026-12-22: a page swapped out cost kswapd 260 us, 110 now (zstd's tables)

What an app costs the others when memory is short is mostly the time to compress what makes room for it. With 560 MB locked and
Chromium opening a news site, `ZSTD_compressBlock_doubleFast` was the first function of the kernel in a profile of the whole
headset (2.7 % of all CPU time, idle and interrupts left out), nearly all of it in kswapd on CPUs 0-3, the tracking's.

`crypto/zstd.c` asks zstd for its level 3 with a source size of 0, "unknown": the tables of a large file, 512 KB and 256 KB, for
data of 4 KB. Nearly every look-up misses the caches, and what the programs had there goes. `kernel/zstd-page-params.patch`
gives the size of a page: two tables of 16 KB, the same level. (The measurements of 2026-12-22 above, 58 us, were made with a
library that picks its tables by the size itself: not what the kernel did.)

The kernel's own `lib/zstd` built as a program, pages of the web UIs and SteamVR, every page read back and compared:

| | us a page out, small core (kswapd's) | big core | ratio |
| --- | ---: | ---: | ---: |
| level 3, size unknown (before) | 245-284 | 96-103 | 4.54 |
| level 3, a page (now) | 103-120 | 58-59 | 4.55 |
| level 2, a page | | 50-53 | 4.48 |
| level 1, a page | | 50-56 | 4.47 |

(400 pages three times on CPU 2, 2500 pages four times on the big cores. A process started from ssh is moved to the big cores by
`q1-cpuset`: a first "small core" column had measured those.) Reading back is the same, ~21 us on a big core.

In the kernel, 10 MB of such pages written to a second zram device: 38 MB/s before, 62 now, and read back the same.

Measured again on the way, no lever: kswapd on the big cores (two pairs of the same scenario, no difference).

## 2026-12-22: `vm.swappiness` had never counted; a page of Chromium that waited for storage

YouTube scrolled in Chromium with 400 MB locked: the page froze for up to 1.5 s. Its main thread was mostly computing (YouTube's own
scripts), but waited up to 37 % of a freeze for the storage: the kernel had dropped Chromium's code and read it again. And up to
34 % of it for a CPU.

**Storage.** With memory short, the kernel drops file pages (a read from the UFS, through the loop device here) or compresses idle
memory into zram (20 us to read back). `vm.swappiness` says which, and was 100, "both alike". But in this kernel each cgroup keeps
its own copy, taken from its parent when it is made, and cgroup2 has no file to see or change it. systemd makes `system.slice` and
`user.slice` at 3.86 s and sets the sysctls at 4.00: Steam, SteamVR, Monado and the apps had the kernel's default, 60, from the
start. `kernel/swappiness-cgroup2.patch`: every cgroup2 group follows `vm.swappiness`, as in later Linux, and the value may go up
to 200 (Linux 5.8). Same boot, the YouTube page loaded and scrolled for 13 s, 400 MB locked, two rounds in different orders:

| `vm.swappiness` | read from storage | swapped in | page froze over 200 ms |
| --- | ---: | ---: | ---: |
| 60 (what ran) | 496, 799 MB | 105, 195 MB | 10, 12 times |
| 100 (what was meant) | 283, 278 MB | 244, 143 MB | 8, 11 times |
| 160 (now) | 181, 115 MB | 130, 76 MB | 9, 12 times |

The freezes are no fewer: the longest, 4-6 s as the page loads, is one script of YouTube's that computes for 3.7 s.

**CPU.** A thread that waits behind a real-time one stays on its CPU until an idle CPU takes it over, and one that expects to be idle
for less than `kernel.sched_migration_cost_ns` does not look. 500 -> 50 us, alternated three times (spectator view, encoder, 300 MB
locked, page scrolled for 11 s): Chromium's compositor waited 17.3 % of the time -> 13.3, its GPU process's 9.3 -> 7.3; the page's
own rate 57 -> 66 a second. The small cores, which look for work too, are 3 points busier (48 -> 51 %).

## 2026-12-23: about one start in two lost a minute and a half (the end of a program, missed)

On a fresh install SteamOS answered after 11 s or after 96 s, at random. In the journal of a slow start, udev's programs of the first
seconds (`systemd-sysctl` for usb0, `v4l_id`) never ended for udev, then at 93.0 s
`sys-subsystem-net-devices-usb0.device ... start failed with result 'timeout'`, and only then `Reached target Socket Units`,
`Basic System` and all the rest. The chain: a udev worker waits for its program → usb0's device unit never comes →
`quest1-usb-shell.socket` waits for it (`BindToDevice=` implies it) → `sockets.target` → everything.

**The cause is in our kernel.** systemd and udev wait for their programs with a pidfd, which 4.4 does not have: it is our backport
(`kernel/backport_syscalls.py`). A task that ends wakes who polls its pidfd from `do_notify_parent()`, and 4.4 writes `exit_state`
after that. A poller on another CPU could look in between, find the task alive, and sleep for good. Linux had this bug too and
fixed it in 5.3 (b191d6491be6); `kernel/pidfd-exit-race.patch` is that fix.

Measured on the headset: 4 processes, each with 60 children that end at the same moment, polled by epoll on their pidfds, for 30-40 s.

| Kernel | Children | Ends missed |
| --- | --- | --- |
| before | 23 760 | 135 |
| with the fix | 30 840 | 0 |

One child at a time, the old kernel missed 1 end in 140 000: rare on an idle headset, enough at the start, where hundreds of programs end
together. Anything else that systemd starts could be hit the same way (a oneshot that never finishes).

(Replaced the same day: at the first start of an installation udev came to usb0 after 24 s, and the 10 s gave the sockets up for good. The
device unit starts them now and nothing waits for them, docs/pc-access.md.)
Also: `sys-subsystem-net-devices-usb0.device` had `JobRunningTimeoutSec=10s` (device/holo-pc-access.sh), so that a rescue shell can
never again hold the start for the default 90 s, whatever the reason. The rule of the charging sound, first taken for the cause, was not.

## 2026-12-26: two updates of one buffer that lost each other (read in the code)

Between two render passes that it makes one, `quest1_rpmerge.c` holds back `vkCmdUpdateBuffer` and records it before the passes, one range a buffer.
Two updates of the same buffer became the range from the first to the last. With bytes in between that no update had written,
that range could not be copied, and both were lost ("its update is lost" in the layer's log): the draw then used the data of the frame before.
Such a second update now ends the merge, as anything else that cannot wait does. `tests/test_layer_merged_updates.py` runs `rm_update` on two
parts of a buffer; how often vrcompositor does it is not known, and nothing was measured on a headset.

## 2026-12-24: a hot headset powers off with its fan at full speed

Asked by the owner: cool a hot headset while it shuts down. **Not yet run on the headset.**

**Who drives the fan.** The kernel's driver (`vs1-board.c` with `fan-curve.patch`), alone: no daemon of ours or of Meta's.
Its poll writes the speed every second, so a speed written to `pwm1` does not stay: it comes down by 8 a second to the
curve, and with the panels off (as during a shutdown) `pwm1` is ignored. A new attribute, `kernel/fan-full.patch`:
`/sys/class/hwmon/hwmon*/full`; while it is 1 the fan is at its top level (255), panels on or off, until 0 or the power
goes. It needs the new boot image; on an older one the script says so and changes nothing.

**When.** `quest1-fan-bye.service` (wanted by `poweroff.target` only: not a restart, not a sleep) runs
`q1-fan-bye` (`device/q1-fan-bye.sh`) among the first jobs of the shutdown: full speed if a tsens zone reads 65 C or more
(measured above: idle 54-56 C, streaming 74-85 C) or the battery 38 C or more (2 C under the start of the kernel's
battery curve; not measured in use). Nothing resident, nothing delayed, always a success. With a charger plugged in the
shutdown ends in `q1charger`: its exitrd gives the fan back to the curve first, or a headset left charging would run it at
full for hours.

**Checked.** Off the headset only: `tests/test_fan_bye.py`; the patched driver compiles (the one object, with WSL's
`aarch64-linux-gnu-gcc`, not the image's compiler). To check on the headset: the fan's speed at `full=1` with the panels
off, and that it keeps it until the power goes.

## 2026-12-24: what would have shown after days

A reading of our code for one question: what goes wrong only with time or repetition, on a headset that stays on for days? None of
these was seen on the headset; each follows from the code, and has a test that fails without its fix.

- **vrcompositor held for ever by an app that died** (`quest1_compat_timeline.c`, `submit_wait`). A timeline value is written by the
  process that signals it, once its GPU work is done, where a real driver would have the GPU write it. An app killed in between never writes
  it, and the layer's submit thread waited for it without an end: a frozen picture, until SteamVR was killed. It gives up after 2 s now
  (the longest stall seen with the memory full), once per semaphore: what waits for the same one next is not held up again.
- **Tables that destroyed buffers filled.** The vertex buffers whose box is known (512, `quest1_backdrop.c`): once full, each new buffer
  counted as covering the whole picture, and the gains of the page's own way and of the surroundings were gone until SteamVR restarted. The
  buffers and their memory (4096, `quest1_compat_cmdbuf.c`): the dead ones took the places of the living, the stream's pose buffer among
  them, whose loss is the stream's trembling of 2026-11-16. Both let go of a buffer that is destroyed now.
- **Pipeline layouts in a ring of 1024** (`quest1_layoutbind.h`): ~17 streams later an old one was not known any more, which counts as "it
  has everything"; a pipeline made late with it would have been refused, and vrcompositor would have crashed. They stay until destroyed.
- **The windows of 2D programs ended with any upload longer than a second** (`q1overlay.h`), and came back 5 s later. They wait now.
- **The display's short waits went by the wall clock**, which the network may set back: monotonic now.
- **The LED**: started again after a crash; its effects' time no longer loses precision after a day and a half.
- **What failed once was never tried again**: the warp's objects in Monado (a failure as SteamVR started left the panels without the lens and
  the re-projection until its next start), the PC's view of the headset (off until Monado's next start), the head-locked overlays' and the
  surroundings' own buffers (trembling, or the surroundings drawn anew each frame; what had been made, up to 80 MB, kept). All ask again after
  3 to 10 s now, and give back what they had made.
- **The eyes as they were rendered, on the panels**: with no output buffer free, or a warp that failed, Monado fell back to showing
  vrcompositor's frame as it is, which in our mode has another size than the panels and no lens correction. What is shown stays, now.
- **Three more tables**: the views of the page (128: a page that stays open lost its own way), the small copies (16: the stream's picture
  missing from a frame), the eyes' images (32).
- **The hands' shared file**: a vrserver killed in the middle of a write left its number odd for good, and nobody read it any more.
- **Monado's frame times** were found one period at a time from the panels' last vsync: 2 million steps a frame after three days unworn.

## 2026-12-26: pipelines the layer no longer knew (read in the code)

The layer keeps the name of each pipeline it changes in a table of 256 places (`qd_named_pipes`, `quest1_compat_pipelines.c`). A destroyed one
kept its place, so after 256 different handles in one process a new pipeline found none: the walls, the controllers' look and the
passes that go by the name were drawn as SteamVR has them, until it restarted. A destroyed one now gives its place back
(`qd_named_forget`), as in `quest1_backdrop.c`. `tests/test_layer_tables.py` runs the table with 20000 pipelines, 100 at a time: before, the
first that was not known came after 254. Not measured on a headset, nor how long a session takes to get there.

## 2026-12-28: a game's realtime threads left nothing to the others (the headset stood still)

Eleven Table Tennis, which needs about 2 GB beside Steam, was started from Steam's library. After 160 s the headset answered nothing any more, until the
power button was held. The kernel's log, kept across the restart: `rcu_preempt detected stalls`, each 63 s from 15904 to 16156 s, always the same thread,
Encore's own starter, ready to run (`R`), stopped in `mem_cgroup_iter` as it read a page back, 270 s without a CPU. That function has no loop that could
last: it was interrupted inside a read section of RCU and never got a CPU again. Until it did, nothing that the kernel frees through RCU was freed (100,000
such pieces were waiting), with the memory full already.

**Cause.** A game's frame threads are SCHED_FIFO 1, in a group that may have 90 of each 100 ms of a CPU (device/holo-cpuset.sh), "so that a game that
spins leaves the rest a tenth". It never left that tenth: with the scheduler's feature `RT_RUNTIME_SHARE`, on by default, a CPU borrows the budgets that the others
do not use. Measured with threads of that group that spin for 3 s, and one ordinary thread bound to the same CPUs:

| | ordinary thread, one CPU | its longest wait | three CPUs of three |
| --- | --- | --- | --- |
| before | 16 ms of 3000 | 2982 ms | 0 to 16 ms |
| nothing lent | 253 to 264 ms | 190 ms | 238 to 261 ms |

(Once in four runs with three, Beat Saber running too, the ordinary thread still waited for the 3 s: SteamVR's and Monado's threads fill the tenth.)

**Now** `q1-cpuset` switches the lending off at boot, and gives the threads outside the groups (Monado's, SteamVR's, the tracking's) 99 % of each second
instead of 95, as a stop of theirs would show. A budget that was lent stays so until it is written again, so each is.

**What it costs a game: nothing that could be measured.** Beat Saber's "$100 Bills" on Expert+, by turns of 21 s: 50.7, 49.7, 51.0 and 49.1 pictures a
second (with, without, with, without lending; the song itself changes), no budget found used up in 380 looks; its threads take 55 of their 90 ms at most, all the
others 526 of 990. Space Slurpies, bound by the CPU: 28.8 and 29.3, its busiest thread at 76 %. That this was what kept that thread waiting is the
explanation that fits everything seen, not a proof: the game was not started again to see.

### q1-memguard: two rules for a game that needs nearly all the memory

- **That game should have been ended long before.** It had 170 to 185 MB available and 5000 to 12000 storage faults a second for 115 s; the rule asks for 4500
  during 60 s, and began again at each three seconds with fewer. Now such a pause takes twice its length off the time (`mire_held`, src/memguard/q1_webtrim.h).
- **Space Slurpies was ended without need**, 36 s after its start, at 72 pictures a second: 12 s under 80 MB available, with 14 to 369 storage faults a
  second and 6.4 GB of swap free. While such a game runs the kernel keeps 70 MB free instead of 160, so it is there that a game loads. 45 s now; the full swap and the
  storage faults end it as soon as before.
- **When nothing is left to end, SteamVR goes** (2026-12-29, src/memguard/q1_hoard.h). A bench gave SteamVR a new picture for one overlay 8 times a second, and
  vrcompositor kept them all: 2.2 GB in a minute [M]. They are the kernel's (ION), in nobody's resident size, so the guard ended the game, then Steam's web UI, and
  then had nothing more to end. The headset answered no connection for more than an hour. Now vrcompositor is ended first when its shared
  pictures are 1200 MB or more, and whatever it holds once there has been nothing else to end for 20 s without memory coming back.
  Tried with the same leak on purpose: at 79 MB available, 1803 MB of pictures, it was ended, and SteamVR was back 20 s later with 1848 MB available [M].
  What an idle SteamVR holds is 210 to 260 MB, and 80 more once a panel follows the head.

## 2026-12-30: a folder of thousands of files, read before each file that Steam makes in it (#302)

Terraria stayed at "Preallocating" for some 3.5 min: Steam reads the whole folder before each file it creates (12,800 pictures in `Content/Images`, some
80 million names), and 94 % of that was the kernel's. ext4 gives the names of an indexed folder in the order of their hashes, so that a reading goes on at
the right place whatever has changed since: for each name, each time, a hash, an allocation, and a place in a tree.

**Reading the blocks one after the other, as in a folder without an index, is not safe.** It is as fast, and it was tried. When a file is added to a full
block, half of that block's names go to a new one at the end of the folder and the others are moved together to its start: a reader that stood within the
block misses names, one that was past it gets them twice, and a position that was kept (`telldir`) means nothing any more (all three read in
the code). The test below stops at the last: "from a kept position: a name is missed".

**What is done instead** (`kernel/ext4-readdir-order.patch`): the order stays, and is kept for each block with a copy of the block. A reading compares the block with
the copy, 4 KB at once, and has the order for nothing when they are the same; between two of Steam's readings one block has changed, or two. The order depends
on nothing but the block's bytes and the way names are hashed, so nothing has to tell it of a change, and it can't be used for too long. 256 blocks are kept at most (2 MB,
some 28,000 files with short names), given back when memory is wanted. The tree still does what is rare: the first block of a folder, names of one
hash in two blocks, encrypted folders. A name is hashed four bytes at a time too, for the first reading.

In QEMU, with the headset's kernel (emulated: what counts is one beside the other):

| 12,800 files | before | after |
| --- | --- | --- |
| each made after a reading of the folder, as Steam does | 122.9 s | 30.5 s |
| a name, in a reading of them all | 1334 ns | 275 ns |
| the same in instructions | 1391 | 270 |
| the same names in a folder without an index | 252 ns | 277 ns |

**Checked** by `tools/vm/readdir.sh` (in `scenarios.sh`): folders of 5 to 6000 names, blocks of 4 and 1 KB, files added, removed and renamed between two calls of a
reading, buffers of all sizes. Each file that is there all along is given once, none twice, and from a kept position exactly those that came after it. All the names and
positions given, 1.2 million, make one number: it is the same with the kernel before the patch, so programs see no difference. The same with two threads that change the folders while two others
read them and the kernel is told to give its memory back. Without the patch the test fails for being too slow; with the comparison taken out, for a missed name.

**On the headset** (2026-12-30, the boot image started with `fastboot boot`; Steam and SteamVR running, one fast CPU): 12,800 empty files made in one folder, the whole folder read before every 16th, took 4.40 s before
and 1.94 to 2.11 s with the patch; a name in a reading of them all 808 ns before, 273 after. All files were counted at each reading. Steam, SteamVR, Beat Saber (71.8 pictures a second) and First Contact ran on that kernel, with nothing new
in its log.

**Not measured yet:** Terraria's installation there is what closes #302.
