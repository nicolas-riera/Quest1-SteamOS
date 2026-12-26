# Performance reports of Quest games

Issue #222. How a game ran, sent at the end of a session by a headset whose user said yes, gathered by a small server
(`server/reports`) and shown on the game's page in Encore as "Tested". This page is the contract between the two sides.

**State (2026-12-26)**: the format, the server and the headset's measuring code, tested on a PC only. The engine does not
call the measuring yet, Encore does not ask yet, and the server's address is empty: **nothing is sent**.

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
each report carries `headset`: **128 random bits, made on the headset when its user says yes, from nothing of the
device**. It is kept in a file of its own and written in no log. Switching the reports off and on again, or reinstalling,
makes a new one.

What this means, said plainly to the user and here: **reports hold no name, account or device number, but the reports of
one headset can be told to be of the same one.**

The server keeps only a SHA-256 digest of the number: a copy of its database does not let anybody delete another's
reports. The public summary never shows a number, nor anything of a single headset.

**Deleting one's reports**: `POST /v1/forget` with `{"headset":"..."}` deletes every report of that number. Having the
number is the proof. The answer is `204` whether or not there was anything.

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
| `POST /v1/forget` | `204` done. `400`, `413`, `429`, `503` |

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
  `kReportsUrl` there is empty until there is a server: then nothing is written nor sent.

Cost of the counting (2026-12-26, `src/questgames/test/test_perf.cpp` on an x86 PC under WSL): 23 to 29 ns a picture with the
clock's reading, about 2 µs of each second at 72 Hz, and 1.3 KB of memory. **Not measured on the headset.**

## Still to be joined

- **`encore-cli`** (`encore/cli.cpp`, `play`): with `kReportsUrl` set, a yes and a game of Meta's store (not a brought APK),
  `perf_create` a file `/dev/shm/encore-perf-<pid>` before each start of the engine and give its path as `ENCORE_PERF`;
  when the engine has ended, `perf_take`, `report_text` with `perf_end`, `Reports::keep`, and
  `spawn_alone(<encore-cli>, {"reports", "send"})`. New commands `reports`, `reports on|off|delete|send` (`send` calls
  `Reports::send` with `curl_post`).
- **The engine**, where a picture is counted (`outcome().frames`, patches 07 and 23): `perf_map()` once, then
  `Perf::frame(monotonic ns, the frame's predictedDisplayPeriod, session not focused)`; `Perf::pause()` when the session
  stops; the eye's size and hands or controllers into the same `Perf`.
- `system`: `release`, else the first 7 characters of `commit`, of `/usr/lib/quest1/components.json`. `room_view`:
  `/dev/shm/quest1-roomview.shown` touched since the start. `spectator`: no source found yet, `null`.
- **Encore's window**: the question at the first start, the switch, "delete my reports" (offered before switching off
  too: off forgets the number, and then they cannot be asked for), "Tested" on a game's page from one cached summary.
- The project's own word for a game (a file in the repository) over the summary.
