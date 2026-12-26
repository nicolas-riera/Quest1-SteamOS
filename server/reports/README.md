# reports-server

Takes the performance reports of Quest games, gives their summary, and shows its owner every report. What is sent and
answered: [docs/game-reports.md](../../docs/game-reports.md). One Windows `.exe` (x86_64, no runtime to install).

**State (2026-12-26)**: `run`, the routes, the admin page and the other commands are tested on a Windows PC
(`cargo test`). **`install` and `uninstall` have never been run**: written from Microsoft's documentation of
`CreateServiceW` (virtual accounts: no password) and of the service control handler (preshutdown). Nor was a reverse
proxy tried in front of it.

## Build

```sh
cargo test
cargo audit                # clean on 2026-12-26
cargo build --release      # target/release/reports-server.exe
```

## Install

1. Make a folder for it alone, best under `C:\Program Files` (e.g. `C:\Program Files\Quest1Reports`): only
   administrators can change what is above it. Put `reports-server.exe` there.
2. From an administrator's prompt, in that folder:

   ```bat
   reports-server.exe install
   reports-server.exe set-password
   ```

`install` makes the service `Quest1Reports` (starts with Windows, restarted if it crashes, no window), running as the
virtual account `NT SERVICE\Quest1Reports` with no privilege but `SeChangeNotifyPrivilege`. It sets the folder's rights:
administrators and the system have everything, the service reads the folder and writes in `data` only, nobody else has
access. It refuses a folder that holds other things. It stops cleanly at a stop, a shutdown or a restart of Windows: it
finishes the write under way and closes the database.

`set-password` asks for the admin page's password without showing it (12 characters or more). There is no default one:
without it the page stays closed.

No firewall port is to be opened: it listens on 127.0.0.1.

## config.json

Made with the defaults on the first start; a key it does not know stops the server. Restart the service after a change.

| Key | Default | |
| --- | --- | --- |
| `listen`, `port` | `127.0.0.1`, `8787` | the public routes. Another address only if the proxy is on another machine |
| `trusted_proxy` | `null` | **set it**: the proxy's address as the server sees it (`"127.0.0.1"` on the same machine) |
| `client_header` | `X-Forwarded-For` | the header whose last value the proxy sets to the sender's address |
| `admin_port` | `8788` | the admin page, always on 127.0.0.1; `null`: none |
| `min_headsets` | 5 | headsets before a game is in the public summary |
| `posts_per_client_hour`, `posts_per_client_game_day` | 20, 4 | a sender's share |
| `gets_per_client_hour` | 60 | |
| `posts_per_minute`, `posts_per_day` | 120, 5000 | everybody's |
| `max_reports` | 200000 | then reports are refused until some are deleted (the file is bounded at 256 MB too) |

Without `trusted_proxy`, everybody behind the proxy counts as one sender.

## The reverse proxy

It does TLS. Pass **only** the two paths, to `port`; never to `admin_port`.

IIS (URL Rewrite and Application Request Routing, its proxy enabled), under a folder of an existing site: a rule in the site's
`web.config`, before those that rewrite everything. IIS sends the sender's address with its port, which the server reads.

```xml
<rule name="Encore reports" stopProcessing="true">
    <match url="^EncoreAPI/v1/(report|summary)$" />
    <action type="Rewrite" url="http://127.0.0.1:8787/v1/{R:1}" appendQueryString="false" />
</rule>
```

IIS writes the senders' addresses in its own log unless that is turned off for this path (IIS Manager, "Logging").

nginx, with `reports.example.org` for your name:

```nginx
server {
    listen 443 ssl;
    server_name reports.example.org;
    ssl_certificate     /path/fullchain.pem;
    ssl_certificate_key /path/key.pem;
    access_log off;                       # the server keeps no address: nor should the proxy
    client_max_body_size 4k;
    client_body_timeout 5s;
    client_header_timeout 5s;
    add_header Strict-Transport-Security "max-age=31536000" always;
    location ~ ^/v1/(report|summary)$ {
        proxy_pass http://127.0.0.1:8787;
        proxy_set_header Host $host;
        proxy_set_header X-Forwarded-For $remote_addr;
    }
    location / { return 404; }
}
```

Caddy (no access log unless asked for):

```caddy
reports.example.org {
    header Strict-Transport-Security "max-age=31536000"
    @api path /v1/report /v1/summary
    handle @api {
        request_body {
            max_size 4KB
        }
        reverse_proxy 127.0.0.1:8787
    }
    respond 404
}
```

## The admin page

`http://127.0.0.1:8788` **in a browser of the server's machine** (over Remote Desktop, for example). Every report,
grouped by headset under a made-up name, filtered by headset, game, version and ending; delete one report, a headset's or a
game's. Somebody who asks for their reports to be removed gives the ID that Encore shows them: put it in "headset". A session lasts 30 minutes.

## Look after it

All from an administrator's prompt in the folder:

```bat
reports-server.exe stats
reports-server.exe delete --package com.example.game
reports-server.exe delete --day 2026-12-26
reports-server.exe delete --headset 0123-4567-89ab-cdef-0123-4567-89ab-cdef
reports-server.exe export > reports.jsonl
reports-server.exe backup D:\backups\reports-2026-12-26.db
```

- **Back up**: `backup` works while the service runs and overwrites nothing. To restore: stop the service, put the copy
  in place of `data\reports.db`, delete `data\reports.db-wal` and `-shm`, start it.
- **Update**: `sc stop Quest1Reports`, replace the `.exe`, `sc start Quest1Reports`.
- **Remove**: `reports-server.exe uninstall` removes the service; the folder and the reports stay.
- `data\server.log` (1 MB and one older) holds the server's own errors: nothing that came from a sender.

## Attacks considered

| Attack | Answer | Test (`tests/`) |
| --- | --- | --- |
| Huge body, huge head, many headers | 2 KB of body, refused from its length before it is read; 8 KB and 48 headers of head | `only_the_two_routes…`, `every_shape…` |
| Request smuggling behind the proxy | one request a connection; `Transfer-Encoding` and a second `Content-Length` refused | `only_the_two_routes…` |
| Slow senders (slowloris) | 5 s for a whole request and answer; 64 connections, 8 of one address that is not the proxy | `slow_senders_are_cut…` |
| Malformed or hostile JSON | exact keys and types, ranges, patterns; repeated keys, arrays for objects, NaN, deep nesting refused; 200 000 damaged reports without a panic | `every_shape…`, `the_parser_bears_random_damage` |
| SQL injection | every value is a parameter of a prepared statement; names by a pattern | `every_shape…` |
| Flood | shares a sender, a sender's game, a minute, a day; the tables of senders are bounded; the summary is computed once a minute at most | `a_flood_is_refused…` |
| Filling the disk | `max_reports`, `max_page_count`, capped logs | `a_flood_is_refused…` |
| Forged sender address | the header is read only when the connection comes from `trusted_proxy`, and its last value | `the_senders_header…` |
| Poisoning the summary | a game from 5 headsets on, each counting once whatever it sent; medians; 4 reports a game a day a sender | `the_summary_counts…` |
| Reading a single headset's reports | the public summary holds aggregates only; no route gives a report | `the_summary_counts…` |
| Deleting reports from outside | no route does: only the owner, on the admin page or from the command line, for somebody who gives the ID that their Encore shows | `nobody_deletes…` |
| Kill or power cut in a write | SQLite WAL, `synchronous=FULL` (a power cut itself was not tried) | `a_kill_in_the_middle…` |
| A panic | caught, ends one connection | not tested |
| File or path reading | no file is served | `only_the_two_routes…` |
| Stored XSS on the admin page | no script at all, `default-src 'none'`, every value escaped, even a row that the parser would refuse | `what_a_stranger_wrote…` |
| DNS rebinding, the proxy exposing the page | loopback only, its own port, `Host` must be localhost, a proxy's headers refused | `another_name_or_a_proxy…` |
| CSRF | a token a session, the `Origin`, `SameSite=Strict`, no change by GET | `a_change_needs…` |
| Guessing the password | Argon2id (the crate's defaults), one check at a time, a delay that doubles up to 15 minutes, no default password | `the_password_is_kept…`, `without_a_password…` |
| Stolen session | random 256 bits, only its digest kept, `HttpOnly`, 30 minutes, ended by sign-out and by a new password | `the_pages_need_a_session…` |
| The server taken over | a virtual account that writes in `data` only, one privilege | **not tried** (`install` never ran) |

**Not closed**:

- Many senders (a botnet, or many IPv6 /64): they can use up the minute's and the day's share, so that real reports are
  refused, and they can invent headsets and so poison a game's numbers. Delete by day or by game.
- 64 connections held open again and again from many addresses deny the service; a proxy that buffers requests whole
  (nginx does) takes that on itself.
- The wrong-password delay is shared: a program of the server's machine can keep its owner out of the page.
- The page is plain http on the loopback. A program of another user of that machine that takes the admin port while
  the service is stopped could show a false sign-in page and collect the password.
- A report cannot be proved true: there is no account behind it.
- The service can rewrite `data\admin.hash`: whoever takes over the service has the reports already.
