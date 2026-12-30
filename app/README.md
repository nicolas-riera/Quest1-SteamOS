# The PC app

Installs SteamOS on an Oculus Quest and looks after it: one program for Windows (`Quest1-SteamOS.exe`), two for Linux
(`Quest1-SteamOS-x86_64.AppImage`, the window; `q1steamos`, the command line, which needs no screen and none of its libraries) and one for macOS
(`Quest1-SteamOS.dmg`, Apple silicon and Intel; [not tried on a Mac](#macos) by anyone yet). Rust; the window is made with
[Slint](https://slint.dev), nothing of a browser. What it looks like and why: [docs/app.md](../docs/app.md). What it starts on the
headset: [installer/README.md](../installer/README.md).

## Where things are

| | |
| --- | --- |
| `ui/` | the pages (Slint): `theme.slint` holds every colour, `app.slint` what the program and the pages tell each other |
| `lang/` | one JSON file per language |
| `src/gui.rs` | the window: which page shows, what a button does |
| `src/cli.rs` | the command line (Linux). `cargo build --no-default-features` makes it alone, without the feature `window` |
| `src/words.rs` | what the window and the command line say with the same words |
| `src/engine/` | what is done to a headset, without any window: `scan` (what is plugged in), `tools` (adb and fastboot), `cable` (the way to the headset, whatever other networks the PC has), `agent` (the installer on the headset, and the internet lent to it), `work` (install, repair, go back, back up SteamOS, restore), `backup` (the file, of Horizon OS or of SteamOS), `saves` (the games' saves, there and back), `headset` (one that runs SteamOS), `web` (the releases) |
| `src/film.rs`, `src/sound.rs`, `src/covers.rs` | the two films of the first page (AV1), the boot animation's sound (Vorbis), the games behind a long work |
| `src/tips.rs` | the tips shown while an installation runs: their order, how long each stays |
| `src/engine/serve.rs` | a version built on this PC, given to the headset |
| `src/flow.rs` | the dots of the cable while an installation runs: when each leaves, how long it takes |
| `src/sys.rs` | what differs between Windows, Linux and macOS |
| `examples/lend.rs` | lends an installer its way to the internet, for measurements |
| `examples/gallery.rs` | every page with made-up contents, as pictures: `cargo run --example gallery -- FOLDER 1280x800 en dark` |

## A new language

Copy `lang/en.json` to `lang/<code>.json` (`de.json`, `pt-BR.json`), translate the values, set `language-name` and
`language-code`. That is all: the build finds the file and the app offers it. `cargo test` says when a key is unknown or not
translated, or a `{0}` is missing. A system language that needs more than its two letters to find its file (Chinese, the two
Spanish and Portuguese, Norwegian) is in `src/lang.rs`.

The app speaks the languages of Steam but Arabic, and six for fun, which nothing picks but the language menu: UwU, UwU+ (`uwuplus`), French brainrot (`brainrotfr`), Curse of Ra (`curseofra`, in hieroglyphs), and English
and French that insult the user (`rudeen`, `rudefr`: a code that began with `en-` or `fr-` would open the
plain file). English and French are written by the project; **the others were translated by an AI and nobody of the project reads them: corrections are welcome**, as an issue or a change of the JSON file.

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

```sh
python3 tools/pack-local.py       # from the repository's root: a whole version in out/local
```

It is the working copy as it is now, with the binaries that `out/` holds and the others from the published test version (AGENTS.md,
"Trying what you changed, with the app"). While the app finds one, it offers "Dev (local)" and its commit:

- on the headset's page, when SteamOS answers there: "Update" puts it beside the version in use, over the USB cable. Same page, same way
  back as an update from GitHub; the headset's channel does not change;
- on the page that asks before erasing, beside Stable and Test, chosen already.

It looks in `out/local` of the repository the program was built in, or in the folder that `Q1_LOCAL` names, and takes it once every
file is as big as its `manifest.json` says. The app gives the files to the headset itself (`src/engine/serve.rs`): to this PC alone,
those the manifest names and no other. The headset reads them through the ssh connection of the update, or the connections it is lent
during an installation, so nothing is needed on the network.

An installer alone, `out/installer.img` or the file `Q1_INSTALLER` names, is offered for an installation only. It takes the system's
files from the last release, or from the address it was built with (`BASE=... tools/build-boot.sh installer`).

`build.sh` puts Google's adb and fastboot inside the program (pinned version, checked) and writes the licences of everything it is
made of (`licences.py`), shown by the app's settings. Slint is used under its royalty-free licence, which asks for this:

[![Made with Slint](https://raw.githubusercontent.com/slint-ui/slint/master/logo/MadeWithSlint-logo-light.svg)](https://slint.dev)

GitHub builds and tests it on Windows, Linux and macOS for each change (`pr-checks.yml`), and attaches it to each release
(`release.yml`).

## Linux

Both files have to be made executable once: `chmod +x q1steamos`, then `./q1steamos` says what it can do.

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
