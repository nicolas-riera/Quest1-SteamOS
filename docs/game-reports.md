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
{"format":1,"package":"com.example.game","version_code":42,"system":"0.1.0","engine":"0.3.3","seconds":1230,
 "fps_mean":71.4,"fps_low1":52.0,"fps_low01":31.0,"stall_ms":180,"late_percent":1.3,"end":"closed",
 "settings":{"panel_hz":72,"eye_width":1216,"eye_height":1344,"spectator":false,"room_view":false,
             "dashboard_percent":3,"input":"controllers"}}
```

The first 10 s of a game's pictures (its loading) and the time the dashboard is over it are in none of the frame numbers.
A session under 60 s is sent only when it ended by a crash; the server refuses one otherwise.

## What is never sent

No serial number, device or installation identifier, account, Steam or Meta identifier, name, IP address, path, log,
date or time of day. Nothing links two reports of one headset on purpose.

- The server stamps the **day** (UTC) on a report as it takes it, and nothing finer. It sees the sender's address, as any
  server does, keeps it in memory to limit how much one sender can post, and never writes it.
- What the format cannot rule out: an unusual set of settings and game versions is a weak fingerprint.
- A game brought as an APK file is not reported: its package name can be that of somebody's own app.

## What the server answers

| Request | Answer |
| --- | --- |
| `POST /v1/report` | `204` taken. `400` not this format, `413` too long, `429` too many, `503` no room or too busy. No detail |
| `GET /v1/summary` | `200`, the JSON below. `429`, `503` |

```json
{"format":1,"games":{"com.example.game":{"sessions":12,"fps_mean":70.9,"fps_low1":51.0,"late_percent":1.6,"crash_percent":8}}}
```

A game is in it from `min_sessions` reports on (5). `sessions` counts its kept reports, the newest 500 at most;
`fps_mean`, `fps_low1` and `late_percent` are medians of those that have the number (`null` with none); `crash_percent` is
the share that ended by `crash`, `memory` or `still`. Reports have no account behind them: they can be lies, and the
project's own word for a game (a file of this repository, not made yet) goes over the summary.

## The headset's side

- `src/questgames/files/src/encore/perf.h`: the counting. A histogram of the times between a game's pictures in shared
  memory (`/dev/shm`), made by `encore-cli`, filled by the engine: no file is written while the game runs, no thread, and
  what was counted survives a game that crashes.
- `.../encore/perf_report.h`: the numbers, the report's text, how a session ended.
- `.../encore/perf_send.h`: the yes or no, the queue (20 reports at most, two tries each) and `curl` over https.
  `kReportsUrl` there is empty until there is a server: then nothing is written nor sent.

Cost of the counting: to be measured on the headset; on the PC, `src/questgames/test/test_perf.cpp` prints the time of one
picture's count.
