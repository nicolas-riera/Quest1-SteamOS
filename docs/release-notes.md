# What each release brings

One line for each thing that somebody can use since then, and under "Fixes" one for each fault that they could meet and that is gone, added with the change that brings it, in the
words of somebody who uses the headset. A release's text shows the lines that the release before did not have
(`tools/ci/releases.py`), and its maintainer edits it on GitHub. Lines already released stay as they are: a changed one would be shown again.

- **Steam and SteamVR on the headset**, with the Steam Frame's interface
- **PC games over Steam Link**, in VR and in 2D, decoded in hardware
- **Touch controllers and hand tracking**, one taking over from the other
- **Quest 2 and Windows Mixed Reality controllers** too
- **The room view**, also during a stream
- **80, 90 and 104 Hz** on headsets with Samsung screens (experimental)
- **A desktop and a web browser** in VR
- **Real sleep**, with the power button or when the headset is taken off
- **Updates from Steam's settings**, with the version before kept to go back to
- **An app for the PC** that installs SteamOS, backs the headset up and can bring Horizon OS back
- **The Quest 1 games you own**, in Encore (experimental): it installs and starts those of your own Meta account, and your APK files; some games do not start or run slowly
- **Filters in Encore's library**: all the games, the installed ones or the others
- **Encore shows that it is loading**, with something that turns, until the library, a game's page or a game is there
- **A downloads page in Encore**: what is being downloaded, and what was installed or failed since Encore was opened
- **Several downloads in Encore**: ask for the next game while one is downloading, they are installed one after the other
- **Performance reports in Encore**: with your yes, how your games ran is sent without your name, and a game's page shows how it runs for others
- **What each update brings**, in Steam's settings: ours for SteamOS, Valve's for Steam itself
- **UwU+**, a language of the PC app
- **Curse of Ra**, a language of the PC app, in hieroglyphs
- **PlayStation VR2 Sense controllers**, paired over Bluetooth and tracked by the headset's cameras
- **Dark passthrough**: a switch in the settings shows the room dark, with the lights of your controllers shining in it
- **The PC app's own versions**, stable or test, chosen in its settings apart from the headset's
- **The PC app says when it was updated**, and to which version

## Fixes

- The play area's walls no longer stay almost invisible while the headset knows where it is
- Pulling the USB cable during a stream no longer freezes and restarts the headset
- A Windows Mixed Reality controller that was put down for a while is followed again when it is picked up, instead of standing still with only its buttons working
- A Windows Mixed Reality controller that is slow to answer when it connects is given the time to start, instead of being reset every second
- Windows Mixed Reality controllers are no longer lost and found again every few seconds: their lights could miss the cameras
- The laser of a Windows Mixed Reality controller no longer moves with the Touch controller held next to it
- No more white flash as SteamVR starts: the logo fades into it
- A controller held very still no longer freezes or gives way to the hands, and one taken as the headset is put on no longer flies off
- The room view is no longer black after a sleep, until SteamVR restarts
- Half of the view no longer turns blue when a hand is lost
- Steam no longer finds an update that is not there, nor shows the Steam Frame's notes for ours
- The notes under an update in Steam are those of that update, no longer of the version before
- Steam's check for updates no longer installs the update by itself, with the settings stuck meanwhile
- The power menu is no longer empty during the first setup
- The keyboard types a Wi-Fi password the first time it opens
- The performance overlay shows the GPU's times outside of games too
- No more thin blue line under the apps of the dashboard's bar that are not selected
- The time left on the battery can no longer be far too short, which could make Steam switch the headset off
- Encore: closing a game while it loads, several times, no longer keeps every Quest game from starting
- Encore: Jurassic World runs
- A Steam game that leaves the dashboard open no longer has the menus take their memory back while it is still loading
- PC app: on Windows, it no longer asks for the headset's driver again and again when it is there
- PC app: a headset that restarts into another system than expected is found again
- PC app: something else on your network that has the headset's address is no longer taken for a headset with SteamOS
- PC app: a headset on an old Horizon OS is offered its update first, as SteamOS had no tracking on it
- Less memory is lost at each restart of SteamVR: Steam kept pictures of windows that were gone, about 40 MB each time, now less than half of that
- Encore: a slow game moves more evenly, its pictures are no longer passed over or held for too long
- A game that was closed no longer stays in the menu as if it was still running
- The performance overlay shows how long the GPU really works on each picture: in a Quest game it said nearly nothing
- No more small black dots in the sky while the PC's picture comes in, as a stream begins
- PC app: before an installation it says when another network of your PC has the headset's addresses, and what to do
- The headset no longer freezes and starts again while a game takes more memory than there is: the game is ended, and Encore says why
- Encore: a game started within seconds after another one no longer runs with SteamVR's menu open over it, much slower than it should
- The picture behind SteamVR's menu is darker again while the menu is open, over a stream and over a Quest game
- Encore: a game is made ready as it is installed, so its first start no longer shows nothing for up to two minutes
- Encore: games that asked for a part of Android that was not there no longer end as they start
- Encore: games of the Quest's first years take about 80 MB less memory
- Encore: V-Speedway and other games with a picture all around you no longer stay black
- Encore: some games no longer stand still for good the first time they are slow
- Encore: some games no longer close themselves because they were not told who plays
- Encore: games that had no controllers in your hands have them
- About 240 MB more memory for games, apps and streams: SteamVR opened a page about your controllers at each start, that nobody saw
- Encore: Pistol Whip runs, with Steam and its menus beside it; the first minute after its logo stays black
- 156 MB more memory for everything: they were kept for protected films, which SteamOS does not play
- Encore: Hand Physics Lab uses your controllers when you hold them, its hands no longer point sideways, and it waits for your hands when they are out of sight
- Encore: in games with hand tracking, your index, middle and ring fingers are where they are, no longer too near the thumb
- The play area's walls stay in their place while a game loads, instead of following your head
- Encore: some games of the Quest's first years no longer miss a press of a button just as your finger lands on it; Phantom: Covert Ops goes past "reset camera"
- PC app: on a Mac, an installation no longer stops in the middle of its downloads with "Tunnel connection failed"
- An installation that was interrupted by a restart of the headset no longer stops at 68 % at every Resume: it begins again from the start
- Encore: Steam's library no longer shows a second, badly named Encore
- The pictures of the PlayStation VR2 Sense controllers come by themselves later when their server did not answer during the installation
- The headset no longer stands still for good, until it is switched off, when a game leaves it without memory for a moment
- The colours and the dark parts of the picture stay the same at 60, 72, 80, 90 and 104 Hz (Samsung screens)
- Steam shows what an update brings again when a newer version came out since it was found
- Encore: heavy games run faster, Beat Saber's hardest songs have about 58 pictures a second instead of 48: SteamVR gave them only every second frame as soon as the headset was busy
- Encore: VR Warmup runs, and with it games made with Godot 3, which ended as they started
