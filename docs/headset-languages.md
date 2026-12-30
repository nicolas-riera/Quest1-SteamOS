# Our words in the headset's language

## 2026-12-23: the first version

Everything we added to the headset was in English whatever its language (owner).

**One source**: `src/q1lang/lang/en.json`, and one file per language with the same keys, the 29 of the PC app (`app/lang`)
which are Steam's client languages (its UwU, UwU+, rude, brainrot and Curse of Ra ones are not: Steam could never choose them).
`src/q1lang/q1lang.py` reads them; `device/holo-steamvr.sh` and `device/holo-qam.sh` install it as `/usr/local/lib/q1lang`. A missing key, a language of Steam we have no file for (Arabic, Malay) or an
unreadable file gives English. No right-to-left language.

**The headset's language** is Steam's: `HKCU/Software/Valve/Steam/language` in `~steamos/.steam/registry.vdf`.

| Where | Source of the words | A change of language applies |
| --- | --- | --- |
| "Oculus Quest" page of SteamVR's settings | `steamvr-q1` translates our section as it merges it into SteamVR's schema (keys `settings.<setting>.<field>`; the schema's file stays in English) | at SteamVR's next start |
| Its Touch controllers' rows | the schema item carries their words to `touch_controllers.js` | at SteamVR's next start |
| "Oculus Quest" tab of the quick menu | q1qamd hands the words to `inject.js`, which asks Steam (`SteamClient.Settings.GetCurrentLanguage`, the registry's as fallback) | when Steam reloads its UI |
| The desktop's overlay name | `steamos-nested-desktop` | at the desktop's next start |
| The microphones' names | `holo-audio start` writes `/etc/pipewire/pipewire.conf.d/59-quest1-mic-names.conf`: PipeWire's `node.rules` give our nodes these names (no file in English) | at the next start of the headset |

**The Quest games** (2026-12-29). All of them were in English (worn): a game asks the system for its language, and the engine answered with the system's locale, which Steam leaves at en_US. `encore-cli` now reads Steam's language as above at each start and hands it over as Horizon OS's
tag, "fr-FR" (`src/questgames/files/src/encore/language.h`, `VENTURE_LOCALE`): to Java's locale, Meta's platform, and Android's `AConfiguration`, which said en-US on any headset (patch 61). The values reach the engine [M]; which of the installed games are translated is not listed.
A language that Steam has and the games do not know leaves them at the system's. A game that wrote its language down at its first start keeps that one until it is changed in its own settings.

**Adding a text**: its key in `en.json` and in the 29 files; `tests/test_headset_languages.py` fails until they are there
and match what the surface says in English.

**Left in English**: the performance overlay (abbreviations, as Steam's own on a PC), the names of the controller bindings
in SteamVR's binding pages, the name of our Chromium extension, product names (Oculus Quest, Quest 1, Touch, SteamVR), and
"App", the name of a window that has none. The nested desktop (Plasma) follows the system's locale, not Steam's language.

**Not checked on a headset yet**: that `registry.vdf` holds the language after the first setup, the look of the long
languages on the settings page and in the quick menu, the fonts of Thai, Greek and Vietnamese in SteamVR's pages, and
whether SteamVR reads the schema again while it runs.
