# PC games one owns in Meta's store: "Meta PC games"

Many games bought for the Quest also come as a PC (Rift) version for the same account. This window installs those Windows versions on the headset, gives each an
entry in Steam's library with Meta's own pictures, and lets it run as Steam's PC games do ([pc-games.md](pc-games.md)), without a PC and without Meta's PC
software. Marks: **[M]** measured on the headset, **[T]** tested on the PC, **[R]** read in the binaries, **[G]** guessed.

**Experimental.** Three games were tried, one of them does not get past its loading. What each does is in the table below; one, I Expect You To Die, had its first level played through worn.

**The rule** is Encore's: no copy, no way around a check. Meta is asked at each start whether the account owns the game, and without its yes nothing starts.

## In short

- **The window** is Encore's (`src/encore`), started with `ENCORE_PC=1`: the same pages, its own name, an account and a folder of its own (`~/.local/share/meta-pc`).
  What belongs to Android there (APK files, the engine's download, the reports) is not shown.
- **Its store program** is `encore-cli` with the same variable (`src/questgames`, `encore/pc_games.h`, GPL): the PC games of the account, a build's files, the pictures.
- **Ours for a game** is `src/metapc` (MIT): `metapc-run`, which Steam starts, and two small Windows libraries that answer a game where Meta's PC software would.
- Nothing runs in the background. The window ends when it is closed, `metapc-run` with its game.

## Using it

Open "Meta PC games" from the dashboard's "+", sign in on Meta's page, choose a game, "Install". It is then in Steam's library as "NAME (Meta PC)", and starts from there
or from the window. A Quest game whose PC version is free for its owner ("cross-buy") is listed once it was claimed on Meta's page of the PC version; this is not done here.

Steam's numbers for the same game's Steam version say nothing about this one: another build, and another way to SteamVR.

## From the store to Steam's library

- **The list** is what Meta lists for the account with the platform "PC". A game's page is asked as a Rift would (`RIFT`), and says the newest build and whether it is owned.
- **The files** come from Meta's delivery server piece by piece, four at a time. Each piece has its SHA-256 in the build's list, and a file gets its name only once all of it is
  there and right. A download that was stopped goes on from the whole files. 500 MB of the storage are left free. An address with the account's token goes to that one server and
  is never logged (`encore/pc_rules.h`, `delivery`). A name in the list that would leave the game's folder ends the installation (`place`).
- **The entry** is made with Steam's own functions, as Encore's are, marked as VR and with the Proton that this system makes ready (`quest1-sarek`). The pictures are Meta's, placed
  by Encore's `--art`. Meta's list gives some games words for the command line; only plain ones reach it, since Steam gives an entry's options to a shell.
- **The saves** are in the game's own Windows folder, `meta-pc/data/windows/ID`, which stays when the game is uninstalled. Steam would name that folder after its entry, and a game
  installed again gets another one.

## What a game looks for

A Rift game loads Meta's `LibOVRRT64_1.dll` for the headset and, for the account, `LibOVRPlatform64_1.dll` (or `32`).

- **Meta's two libraries are thin** [R]: each passes every call on to a second file beside it, `LibOVRRTImpl64_1.dll` and `LibOVRPlatformImpl64_1.dll`, and some games want
  Meta's signature on the first. So Meta's own files are there, unchanged, and **ours are the second ones**. Nothing is signed by us, and no game's check is changed or switched off.
- **They are not in this repository nor in the image.** Each headset fetches the four from Meta's PC runtime, 0.4 MB out of a package of 154, and takes them only with the
  checksums in `encore/pc_rules.h`. A game finds them by the variable that Meta's own loader reads (`LIBOVR_DLL_DIR`).
- **"A headset is there"** is a named event that Meta's service makes. `metapc-start.exe` makes it and then starts the game.
- **The headset** (`quest1_ovr.c`): poses, controllers, vibration, the picture's textures and flat panels, on SteamVR's own interface. Direct3D 11 only.
- **The account** (`quest1_ovrplatform.c`): "is it owned?" and "who plays?" go to `metapc-run` over the headset's own loopback, and from there to Meta, each time. Only Meta's yes is a yes: no network,
  no sign-in, an answer that is not understood are none. Friends, achievements, purchases and multiplayer are answered with an error, as on a PC without a connection.

**A yes that was read as an error (2026-12-31).** Epic Fun closed itself after Meta's yes. A bool is one byte in Meta's header, but C#, and so every game made with Unity, reads four: the other
three held what was there before, and "is it an error?" became true. They are whole numbers now [M].

## What was tried (2026-12-31)

All three are Meta's PC builds, fetched with the account that owns them.

| Game | Size | What it did |
| --- | --- | --- |
| Epic Fun 1.11 (64-bit, Unity) | 530 MB | Installed from the window in 13 s, its entry and pictures in Steam's library, started from the window; Meta's yes, its first 3D scene, about 6 pictures a second with 264 MB of memory available [M]. Not worn |
| I Expect You To Die 1.2 (32-bit, Unity) | 2.3 GB | Starts through the service and loads [M], with a layer that has the fix of 2026-12-30 for 32-bit programs (`MapMemory`, `quest1_compat_cmdbuf.c`). With the older layer of the installed release it waited for ever, at no load [M]. **Level 1 played through, worn: playable** (reported by the player) |
| The Climb 1.5 (64-bit, CryEngine) | 11.6 GB | Meta's yes, then a black picture: after 8 minutes it was still loading its first level, 2.1 GB of which 0.25 GB were in memory, 27,604 page faults from the swap in 8 s on its main thread [M]. **Not playable** |

The Climb's run had a changed DXVK that is not part of this: the Adreno 540 cannot draw into R11G11B10 textures, which Direct3D 11 promises, and without the change the game's
textures could not be made [M]. Whether its picture comes once it has loaded is not known.

## Fixed after trying it (2027-01-01)

- A removed entry takes its pictures in Steam's folder with it: Steam's `RemoveShortcut` leaves them (three were found for an entry that was gone).
- The runtime is linked with `ws2_32`, which it needs to tell `metapc-run` of the first picture.
- "Not enough room" names the size in GB.

## Not checked

- Uninstalling from the window, a download that is cancelled and goes on, a full disk in the middle of one: in `tests/test_metapc.py` or by reading only, where they are there at all.
- Signing in from this window: the account was signed in with an earlier build of it.
- Another headset or account, and an image built with these parts: the files were put on one headset by hand.
- Sound, the controllers' vibration and flat menus in these three games.
