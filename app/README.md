# The PC app

Installs SteamOS on an Oculus Quest and looks after it: one program for Windows (`Quest1-SteamOS.exe`), one for Linux
(`Quest1-SteamOS-x86_64.AppImage`, a window, and a command line when it is given a command) and one for macOS
(`Quest1-SteamOS.dmg`, Apple silicon and Intel; [not tried on a Mac](#macos) by anyone yet). Rust; the window is made with
[Slint](https://slint.dev), nothing of a browser. What it looks like and why: [docs/app.md](../docs/app.md). What it starts on the
headset: [installer/README.md](../installer/README.md).

## Where things are

| | |
| --- | --- |
| `ui/` | the pages (Slint): `theme.slint` holds every colour, `app.slint` what the program and the pages tell each other |
| `lang/` | one JSON file per language |
| `src/gui.rs` | the window: which page shows, what a button does |
| `src/cli.rs` | the command line (Linux) |
| `src/engine/` | what is done to a headset, without any window: `scan` (what is plugged in), `tools` (adb and fastboot), `agent` (the installer on the headset, and the internet lent to it), `work` (install, repair, go back, restore), `backup`, `headset` (one that runs SteamOS), `web` (the releases) |
| `src/film.rs`, `src/sound.rs`, `src/covers.rs` | the two films of the first page (AV1), the boot animation's sound (Vorbis), the games behind a long work |
| `src/tips.rs` | the tips shown while an installation runs: their order, how long each stays |
| `src/flow.rs` | the dots of the cable while an installation runs: when each leaves, how long it takes |
| `src/sys.rs` | what differs between Windows, Linux and macOS |
| `examples/lend.rs` | lends an installer its way to the internet, for measurements |
| `examples/gallery.rs` | every page with made-up contents, as pictures: `cargo run --example gallery -- FOLDER 1280x800 en dark` |

## A new language

Copy `lang/en.json` to `lang/<code>.json` (`de.json`, `pt-BR.json`), translate the values, set `language-name` and
`language-code`. That is all: the build finds the file and the app offers it. `cargo test` says when a key is unknown or not
translated, or a `{0}` is missing. A system language that needs more than its two letters to find its file (Chinese, the two
Spanish and Portuguese, Norwegian) is in `src/lang.rs`.

The app speaks the languages of Steam but Arabic. English and French are written by the project; **the others were translated by
an AI and nobody of the project reads them: corrections are welcome**, as an issue or a change of the JSON file.

Arabic is written from right to left, and Slint 1.19 cannot mirror a window: texts would stay on the left, pages and bars would
run the wrong way, and a sentence that starts with "SteamOS" would be put in the wrong order.

Thai writes its words without spaces and Slint does not find them: `th.json` holds zero-width spaces (U+200B) between words,
where a line may break.

Figtree only has Latin letters: the other writings come from the system's fonts (on Linux, `fonts-noto-core` and
`fonts-noto-cjk` or the like must be installed, as they are on a desktop made for them).

## Build

```sh
app/build.sh            # needs Rust, nasm, Python 3; Visual Studio's C++ tools on Windows; libfontconfig1-dev and pkg-config on Linux;
                        # Xcode's command line tools and `rustup target add aarch64-apple-darwin x86_64-apple-darwin` on macOS
cargo test              # in app/
cargo run               # a debug build, with the adb and fastboot build.sh fetched (app/build.sh tools)
```

### Installing what you built

When the app finds an installer built on the PC, the page that asks before erasing offers a third version beside Stable and Test, "Dev
(local)" with its commit, chosen already. It looks for `out/installer.img` in the repository the program was built in, or for the file
that `Q1_INSTALLER` names. The commit is read from the `manifest.json` beside the image ("dev" without one). Stable and Test always
take the releases on GitHub.

Such an installer takes the system's files from the last release, unless it is built with `BASE`, the address of a folder made by
`releases.py pack`. From the repository's root, with `out/` holding `boot-native-holo.img` and `native-arm64.tar.zst` (AGENTS.md,
"Building and installing the complete system yourself"):

```sh
BASE=http://127.0.0.1:8123/ tools/build-boot.sh installer work kernel-out out/installer.img   # Linux or WSL
python3 tools/ci/releases.py pack out served      # the last commit: its files, manifest.json and tree.zip
cp served/manifest.json out/                      # its commit, for the app
python3 -m http.server 8123 --bind 127.0.0.1 --directory served
```

The headset reaches that address through the app, so nothing else is needed on the network.

`build.sh` puts Google's adb and fastboot inside the program (pinned version, checked) and writes the licences of everything it is
made of (`licences.py`), shown by the app's settings. Slint is used under its royalty-free licence, which asks for this:

[![Made with Slint](https://raw.githubusercontent.com/slint-ui/slint/master/logo/MadeWithSlint-logo-light.svg)](https://slint.dev)

GitHub builds and tests it on Windows, Linux and macOS for each change (`pr-checks.yml`), and attaches it to a release
(`release.yml`, the box "app").

## macOS

Nobody on the project has a Mac. What GitHub's machines show: it builds, its tests pass, its pages are drawn, and the bundle
starts and stays (`tools/ci/mac-smoke.sh`). The run keeps the pictures (`app-macos-pictures`) and the app (`app-macos`). To run
that job alone: Actions, "pr-checks", "Run workflow", only: mac.

**Not tried: anything with a headset** (adb, fastboot, its network over USB, its disk, a terminal in it, the app's own update).

The app is signed ad hoc, without Apple's paid certificate, so macOS refuses the first start. Open `Quest1-SteamOS.dmg`, drag the
app to Applications, open it once (macOS says it can't check it), then System Settings, "Privacy & Security", "Open Anyway". An
app left where it was downloaded can't update itself. macOS may also ask for the local network (that is the headset's USB cable)
and for the Documents folder (the backups).

## What it keeps on the PC

- `%APPDATA%\Quest1-SteamOS`, `~/.config/quest1-steamos` or `~/Library/Application Support/Quest1-SteamOS`: settings, an installation at work (to go on after a crash), and the
  ssh key it uses for the headset.
- `%LOCALAPPDATA%\Quest1-SteamOS`, `~/.cache/quest1-steamos` or `~/Library/Caches/Quest1-SteamOS`: adb, fastboot, the installer's image, its log (1 MB, serial
  numbers cut to their end).
- The backups, where the user wants them: by default `Documents/Quest1-SteamOS`.
