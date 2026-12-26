# Performance reports of Quest games

Issue #222. How a game ran, sent at the end of a session by a headset whose user said yes, gathered by a small server
(`server/reports`) and shown on the game's page in Encore as "Tested". This page is the contract between the two sides.

**State (2026-12-26)**: the format, the server, the measuring, `encore-cli`, the engine (patch 36) and Encore's window are
joined, tested on a PC only; **nothing has run on the headset**. The server answers at `https://nicalay2.fr/EncoreAPI`
(`kReportsUrl`, set the same day): a build with this asks its user once, and sends only after a yes. The address is a
constant of the program: no file or environment variable changes it, and the tests never send there.

## What is sent

One JSON object, at most 2048 bytes, `POST /v1/report`, `Content-Type: application/json`. **Every key below is there, and no
other**: a report with a key more, a key less or a key twice is refused. `null` means "not known".

| Key | Type and range | What it is |
| --- | --- | --- |
| `format` | the number 1 | this format |
| `headset` | string, 32 of `0-9 a-f` | a random number of the headset's reports (below) |
| `package` | string, 3 to 100: parts of `A-Z a-z 0-9 _` joined by dots, at least two, the first starting with a letter | the game's Android package |
| `version_code` | integer, 0 to 2147483647 | the game's version |
| `system` | string, 1 to 24 of `A-Z a-z 0-9 . _ + -` | the version of SteamOS on the headset: the release's number, else the first 7 characters of its commit |
| `engine` | same | the engine's version |
| `seconds` | integer, 0 to 86400, rounded down to 10 | the session's length |
| `fps_mean` | number, 0 to 200, or `null` | the game's own pictures a second |
| `fps_low1` | same | pictures a second over the slowest 1 % of pictures |
| `fps_low01` | same | over the slowest 0.1 % |
| `stall_ms` | integer, 0 to 600000, or `null` | the longest time without a new picture |
| `late_percent` | number, 0 to 100, or `null` | share of pictures that missed a turn of the panels (came more than 1.5 periods after the one before) |
| `end` | `"closed"`, `"crash"`, `"memory"`, `"still"` | how it ended: closed, crashed, ended for memory, stood still |
| `settings` | object, the seven keys below | the user's settings that change performance |
| `settings.panel_hz` | integer, 30 to 144, or `null` | the panels' rate |
| `settings.eye_width`, `settings.eye_height` | integer, 256 to 4096, or `null` | the size of an eye's picture |
| `settings.spectator` | `true`, `false`, `null` | the spectator view was on during the session |
| `settings.room_view` | same | the room view was shown during the session |
| `settings.dashboard_percent` | integer, 0 to 100, or `null` | share of the session with the dashboard over the game |
| `settings.input` | `"hands"`, `"controllers"`, `null` | what the game was played with |

An example:

```json
{"format":1,"headset":"3f9c0a5e7b1d4c2e8a6f0b9d1c3e5a7f","package":"com.example.game","version_code":42,"system":"0.1.0","engine":"0.3.3","seconds":1230,
 "fps_mean":71.4,"fps_low1":52.0,"fps_low01":31.0,"stall_ms":180,"late_percent":1.3,"end":"closed",
 "settings":{"panel_hz":72,"eye_width":1216,"eye_height":1344,"spectator":false,"room_view":false,
             "dashboard_percent":3,"input":"controllers"}}
```

The first 10 s of a game's pictures (its loading) and the time the dashboard is over it are in none of the frame numbers.
A session under 60 s is sent only when it ended by a crash; the server refuses one otherwise.

## The headset's random number

So that the server can tell how many headsets a game's numbers come from, and its owner can group one headset's reports,
each report carries `headset`: **128 random bits, made on the headset when its user first says yes, from nothing of the
device**. It is kept in a file of its own and written in no log. Reinstalling makes a new one; switching the reports off does
not: the number stays, and nothing is counted nor sent meanwhile (what waited is thrown away).

What this means, said plainly to the user and here: **reports hold no name, account or device number, but the reports of
one headset can be told to be of the same one.**

**Removing one's reports** (2026-12-26): no route deletes over the network, so that nobody can delete another's. Encore's
About page shows the number, the report ID, in groups of 4; its user contacts the project with it
(github.com/nicolas-riera/Quest1-SteamOS), and the owner removes them from the admin page. The question of the first start
says so.

The public summary never shows a number, nor anything of a single headset.

## What is never sent

No serial number, device or installation identifier, account, Steam or Meta identifier, name, IP address, path, log,
date or time of day.

- The server stamps the **day** (UTC) on a report as it takes it, and nothing finer. It sees the sender's address, as any
  server does, keeps it in memory to limit how much one sender can post, and never writes it.
- What the format cannot rule out: the settings and games of a headset's reports together say something about it.
- A game brought as an APK file is not reported: its package name can be that of somebody's own app.

## What the server answers

| Request | Answer |
| --- | --- |
| `POST /v1/report` | `204` taken. `400` not this format, `413` too long, `429` too many, `503` no room or too busy. No detail |
| `GET /v1/summary` | `200`, the JSON below. `429`, `503` |

```json
{"format":1,"games":{"com.example.game":{"sessions":12,"fps_mean":70.9,"fps_low1":51.0,"late_percent":1.6,"crash_percent":8}}}
```

A game is in it from reports of `min_headsets` different headsets on (5). `sessions` counts its kept reports, the newest
2000 at most. Each headset counts once: `fps_mean`, `fps_low1` and `late_percent` are the median, over the headsets, of
each headset's own median (`null` with none); `crash_percent` is the mean, over the headsets, of the share of each one's
sessions that ended by `crash`, `memory` or `still`. Reports have no account behind them: they can be lies, and the
project's own word for a game (a file of this repository, not made yet) goes over the summary.

The owner of the server sees every report, grouped by headset under a made-up label, on a page that is reachable from the
server's own machine only (`server/reports/README.md`).

## The headset's side

- `src/questgames/files/src/encore/perf.h`: the counting. A histogram of the times between a game's pictures in shared
  memory (`/dev/shm`), made by `encore-cli`, filled by the engine: no file is written while the game runs, no thread, and
  what was counted survives a game that crashes.
- `.../encore/perf_report.h`: the numbers, the report's text, how a session ended.
- `.../encore/perf_send.h`: the yes or no, the queue (20 reports at most, two tries each) and `curl` over https.
  `kReportsUrl` there is the server's address; empty, nothing is written nor sent.

Cost of the counting (2026-12-26, `src/questgames/test/test_perf.cpp` on an x86 PC under WSL): 23 to 29 ns a picture with the
clock's reading, about 2 µs of each second at 72 Hz, and 1.3 KB of memory. **Not measured on the headset.**

## Where it is joined (2026-12-26)

- **`encore-cli play`** (`encore/cli.cpp`, with `encore/perf_play.h`): with an address, a yes and a game of Meta's store,
  each start of the engine gets a file of its own, `/dev/shm/encore-perf-<pid>`, named in `ENCORE_PERF` (any other
  `ENCORE_PERF` is taken away). When the engine has ended: the report is made and queued, and `encore-cli reports send` runs
  on its own. Nothing is reported when the end says nothing of the game: Meta refused it, or SteamVR itself went away.
- **`encore-cli reports [on|off|send|summary]`**: one JSON line, `{"ok", "available", "reports": "yes"|"no"|"nothing", "report_id"}`;
  without an address `{"ok": true, "available": false}` and nothing done. `status` has `"reports"` only with an address.
  One sender at a time (a lock in the reports' folder). `curl` runs without what a game's start preloads. The address holds a
  path: `/v1/report` and `/v1/summary` come after it.
- **The engine** (`patches/36-perf-reports.patch`, `xr/session.cpp`): each picture that SteamVR took is counted. While
  SteamVR's focus is elsewhere (the host's own events: dashboard, headset off) no picture counts as the game's, and that
  time is `dashboard_percent`; the gap on the way back is no stall. The eye's size is the game's own projection layer;
  hands or controllers are looked at every 256th picture, and the most seen wins. Without `ENCORE_PERF`, a picture costs
  one test of a pointer; with it, no thread, no file written to a disk, no lock of its own.
- **The report**: `system` from `/usr/lib/quest1/components.json` (`release`, else 7 characters of `commit`; without that
  file no report), `engine` from the engine folder's `encore.stamp`, `room_view` from `/dev/shm/quest1-roomview.shown`
  written since the start, `spectator` `null` (no source yet).
- **Encore's window**: the question once, as the window opens (not when a game that did not run is being explained), before
  the library, with two buttons alike; closing without an answer asks again next time. On the About page, On and Off, and
  once there was a yes the report ID with the line that says how to have the reports removed.
- **"Tested"** on a game's page (not for a brought APK): sessions, mean frames a second, slowest 1 %, crashed or froze, by
  the game's package, from `encore-cli reports summary`, which the window runs beside everything else. The summary is kept
  in Encore's data folder and asked at most once an hour, over https, 1 MiB at most. **It is fetched only after a
  yes**: without one nothing of Encore's reaches the server, not even the address a request comes from.

Checked on a PC (2026-12-26): `test_perf.cpp` (the counting, the texts, `perf_play.h`, the sending against a local server),
`test_model.cpp` (the pages' flows), `test_encore.py` (patch 36's counting built with stand-ins, the words), pictures of the
pages (`gallery.cpp`, pages 28 to 33); `xr/session.cpp` and `encore/cli.cpp` compile for arm64 with the engine's settings.
**Not done**: a full engine build, anything on the headset, a report sent to the real server.

## Still to come

- The website and the PC app's tips.
- A measurement on the headset, with reports on and off.
- The project's own word for a game (a file in the repository) over the summary.
- `spectator`.
