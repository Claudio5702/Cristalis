# Versions of Cristalis

The number is `GAME_VERSION` in `project.h`, numbered as [DarkLauncher](kit/launcher)
does: small improvements move the second figure (1.01, 1.02...); a large novelty goes to the next ten
(1.1, that is 1.10, then 1.11...); a third figure for a few fixes only (1.11.1); the first figure
changes (2.0) for a change of the whole. Each
version has its Git tag (`v1.0`, `v1.01`...). What is new in a version is also shown once in the game,
on DarkLauncher's "What's new" page.

## Next version

- **RecompLauncher, another copy chosen with the game installed**: it is now looked at, and one that is not
  the game is refused with the reason, as at the first setup. It said "Already installed" before. The
  installed game stays as it is.
- **RecompLauncher's progress bar moves** while the game is copied or unpacked; it stood at 10 % until the end.

## 1.12.1

- **Set up and started from RecompLauncher**: each release has a `recomplauncher.json`. RecompLauncher
  asks for your copy of the game, installs it, starts straight into the game and shows its main settings
  on the game's page. Made by Xarishark (Claudio5702/Cristalis#4).
- Under RecompLauncher the game, the saves, the settings and the screenshots are now in the `recompdata`
  folder. **If you already play with RecompLauncher**, move your `saves` folder and
  `crystal_defenders.ini` into `recompdata` to keep your saves and settings. It asks for your copy of the
  game once more. While the old `saves` folder is still beside the program, a note says so at each start.
- Closing the game with RecompLauncher's Close Game no longer brings safe mode at the next start; a real
  crash still does.
- The CRT filter is among the settings RecompLauncher shows.
- New options, for any launcher: `--data <folder>` and `--prepare` (see `docs/DEVELOPERS.md`).

## 1.12

- **Pictures at the screen's rate** (Windows; Claudio5702/Cristalis#3): with Smooth motion, what moves on
  the map was drawn 60 times a second; it is now drawn at the refresh rate of the screen the window is on
  (240.0 and 144.0 pictures a second measured). The game itself keeps its 60 pictures and 15 steps a
  second, so its speed, its sound and its rules do not change; the pictures in between are its last one
  drawn again with everything a little further on its way. The poses of the animations keep the game's
  rhythm. Linux and the Steam Deck stay at 60.
- **More things move smoothly**: also the colours that pulse or fade, the life bars that shrink, the messages
  of the bar, and the hand and arrows of the menus; only enemies and attacks did in 1.11.3. During a
  summon's attack, so do the ring that grows, the sparks and the shafts of light (15 times a second before).
- **The mouse**: on the map, the wheel goes from one deployed unit to the next, in reading order (not
  while a unit is in hand); the "back" button on the side is B, and goes back in DarkLauncher's menus.
- **No more hitch every second without a controller** (DarkLauncher 3.43): the search for an older
  controller held the picture 30 to 40 ms each second; it now runs beside the game.
- **Letters no longer slide in the menus**: a description that changed (W2's summons) was drawn with the
  letters of the one before on their way to the new ones.
- **`dcbz` clears 128 bytes, not 32** (the 360's cache line): where the game empties a buffer, apparently of
  sound, three quarters of the old data stayed (one place in the game). Found in the fixes of sonicnext-dev's XenonRecomp; see
  `recomp/tools/README.md`.
- A picture of the game changed in memory after its first use is read again (Windows). Only seen at the
  start of the game.
- DarkLauncher 3.44 (from 3.41).
- The debug mode gets `drawlog` and `bclick`; `CD_STATS` logs the pictures shown, their longest gap and
  the textures changed in place.

## 1.11.4

The game is 1.11.3's; only the installer changes. RecompStore holds a release that 3 or more of
VirusTotal's engines flag, and `Cristalis-Setup.exe` had 4 of 73 in 1.11.3 (4 of 75 in 1.11.2 too):
Bkav, DeepInstinct, Symantec and Trapmine, all scores of machine learning or generic signs, no named
malware. The players of RecompLauncher stayed on an older version.

- **Its files are stored, not compressed** (128 MB instead of 50): a big block of compressed data in an
  unsigned program is what those engines took for hidden malware.
- **No more dropper's ways**: the files and `Uninstall.exe` are resources of the installer (RCDATA),
  not data after its end; `Uninstall.exe` is built apart with the grey icon, no longer the installer
  cut short with its icon changed; the decompression (`-Compress`) is a plain import of cabinet.dll,
  not looked up by name; no symbols left after the sections (`-s`).
- **It says what it is**: version information (Darkwoods, Cristalis, the version, the MIT licence) and
  a manifest (no administrator rights), for the installer and the uninstaller.
- Measured on VirusTotal before the release: 1.11.3's installer 4/73; the new layout compressed 5/68,
  stripped 3/67, stored **1/67** (Bkav alone). Installing (silent, `/D=`, `/NOSHORTCUTS`) gives the same
  files, byte for byte, and `Uninstall.exe /S` removes them; the options of DarkLauncher's update are
  unchanged.

## 1.11.3

- **Smooth motion** (Settings, Picture; on by default): the game moves its world 15 times a second, one
  picture in four, and draws the same thing again in the three others (seen with `CD_DRAWLOG` over frames
  in a row). Each draw on the map is now looked for among those of the step before (same texture, same
  size, the nearest place within 24 pixels) and drawn a quarter of the way further at each picture: enemies,
  their bars and the attacks move 60 times a second, a step (at most 50 ms) behind; the animations' poses
  and the rules are the game's. Only the map itself, with no menu over it, and above the bar of gold: a
  text that changes (a unit's description) would otherwise slide from the letters that were there. Asked
  by players ("15 FPS like the PSP version", "slow as hell"). It costs 0.05 ms a picture.
- **Sound at the start**: 1.11.2 gave DarkLauncher exactly a picture's sound from the start, which left it
  no cushion: the sound could break up in the first seconds (heard by the author). A cushion of 50 ms is
  now built at the start, and again after the game fell short (loading), then never more (100 ms went
  past what DarkLauncher lets wait: it shortened the sound).
- **RecompLauncher** (Claudio5702/Cristalis#2): each release also has
  `Cristalis-v<version>-Windows-x64.zip`, the installer's files with the program at the top and no
  settings file (an update would replace the player's), made by `make_installer.ps1`; and when
  RecompLauncher starts the game (`RECOMPLAUNCHER=1`), DarkLauncher's own look for a new version is turned
  off in the settings file (its rule: "Never update yourself when RECOMPLAUNCHER=1").
- **New launcher pictures**, painted with FLUX 3 image klein on the author's computer (made with AI,
  each reviewed): the backdrop (heroes guarding the road to the crystals, monsters on it), the starting
  picture and the program's icon (its background made one plain blue). The bar's icons stay.
- DarkLauncher 3.41 (from 3.02): among others the game paused when the controller goes away, autofire,
  time played, and a more detailed log of the pace.
- The debug mode gets `pictures <n>` (wait that many pictures); `CD_DRAWLOG=s<seconds>,<frames>` logs
  frames in a row; `CD_STATS` shows the smoothing's time.

## 1.11.2

- **No more lag of the sound and the controls (DarkLauncher 3.01)**: a player saw the sound and his
  inputs come more than a second late (i7 8700K, RTX 4060 Ti). DarkLauncher 3.01's new log line (its
  sound waiting, once a minute) showed it here too, in a window on a 240 Hz screen: 202 ms of sound
  waiting at the start, 898 ms a minute later. The cause was ours: the game gave DarkLauncher a little
  more than a picture's sound (816 frames, not 800) whenever its mixer had much waiting, which it always
  has, so 2 % too much sound at every picture; with DarkLauncher paced by the clock rather than by the
  sound, it piled up there. Now exactly a picture's sound: 112 ms waiting after three minutes, still at
  60 pictures a second without a gap in the sound (all cores and two).
- **Every menu follows the pointer at once**: as the row of units in 1.11.1, the pause menu, its help
  and questions, a power crystal's menu, the menus before a stage and Mastery's demos no longer wait
  for the game's repeat of a held arrow: the choice is put at once on the row before the one pointed
  at (the greyed ones passed over, as the arrows do), and the game makes the last step itself (its
  highlight, its text, its sound). Seven rows away took about half a second, now 2 to 9 pictures.
- **The achievements page (DarkLauncher 2.99)**: "Achievements" in the game's pause menu
  (`XamShowAchievementsUI`) opens DarkLauncher's Achievements page over the paused game, instead of a
  Windows message box outside the picture (in full screen, on a Steam Deck, it could not be seen); the
  game goes on when the page is left. Without DarkLauncher the message box stays.
- **"Update" in sight (DarkLauncher 2.99)**: when a newer version is out, the launcher's home page shows
  "Update" right under "Play" (until now in Settings, Internet only, after a note shown once).
- **Digit keys (DarkLauncher 2.100, `dl_digits`)**: in the row of units, 1 to 9 choose that unit,
  counted along the rows (the top row and the keypad, AZERTY too; a key the player bound to something
  else keeps its use).
- **Touch screens**: a finger, unlike a mouse, comes down where it touches without hovering first, and
  is gone once lifted; tried with the debug mode's new `touch` (down at once, then lifted), which found
  that the press after a lift was not seen as new (no page turned, no row of W2 changed): the buttons
  held are forgotten once the pointer is gone. The game's own "Back" (its word under "Confirm", right of
  the map) is now B for a click or a finger, for a tablet with no buttons.
- **A more telling log, for reports**: `crystal_defenders.log` now says the versions (Cristalis and
  DarkLauncher), the graphics card and its driver (Windows), each screen's size and refresh rate
  (Windows), and once a minute in a stage the pictures DarkLauncher asked for each second and the most
  sound the game had waiting (a lag of the sound behind the game would show there). Asked by a player's
  report of a second's lag on an i7 8700K with an RTX 4060 Ti, whose log said none of it. DarkLauncher
  3.01 adds its own line (`DlGame.log`): its sound waiting and gaps, the screen, the sync, the pace.
- **A replay's pause menu**: in Mastery's demos, Y opens a pause menu of their own (next wave, the one
  before, the enemy, back to Mastery), the pause menu's entries 10 to 14, smaller and lower: the mouse
  and a finger reach it too.

## 1.11.1

- **A unit's menu with the mouse**: the game draws a deployed unit's menu (and a power crystal's, W2)
  low on the screen for a unit in the map's top half, high otherwise; the mouse assumed it was always
  high, so its rows had to be pointed at far above them. The rows now follow where the menu is (found
  with the debug mode: the unit's row on the map, up to 16, puts it low).
- **The row of units follows the pointer at once**: the mouse held an arrow until the choice got
  there, and the game repeats a held arrow only after a pause: two or three units away took 23 to 29
  pictures. The choice is now put at once on the unit before the one pointed at, and the game makes
  the last step itself (its hand glides, its sound, the unit's name and text): 3 to 5 pictures.
- **The debug mode's start**: reading the game's memory before its heap existed could crash it; the
  mouse and the debug mode now wait for it.

## 1.11

- **Played with the mouse (DarkLauncher 2.74)**: on the map the cursor goes at once to the square
  under the pointer, with the game's own checks of where a unit may stand (the game's functions that
  look under the cursor are called, as its own move does); a click deploys or opens a unit's menu. The
  row of units to deploy, a unit's menu, the pause menu and the menus before a stage (the title's
  turning menu, the packs, a pack's menu, the stages) follow the pointer, and the wheel moves through
  them; in W2 and W3 the units and the power crystals stand in two rows, and the pointer reaches both;
  a click on the arrows above and below goes up or down, to W2's summons too (a click on the summon
  chooses it), a power crystal's menu of four rows, every entry of the pause menu and its questions,
  and its help (its menu, How to Play's nine pages with their arrows, the Settings whose sound the
  wheel changes, the Credits that the wheel scrolls). So
  do the game's questions (Yes or No, such as "Back to the main screen?") the best scores and
  Mastery's demos (a click on an arrow turns the page, the wheel too). The right button is B (back, cancel).
- **The touch screen (DarkLauncher 2.96)**: a finger works as the mouse's left button, on a Steam Deck
  or a Windows tablet: a tap on a square brings the cursor there and confirms.
- **Fast forward kept on**: the game's own fast forward is RB held; a new function keeps it on without
  holding anything, from one press to the next: F on the keyboard, a controller button chosen on the
  Controls page, the mouse's middle button, or the pause menu. It stops when the stage ends.
- **About ten times less processor time**: the game's Direct3D waits for the graphics processor by
  asking again and again whether it may stop (`sub_820F3110`, read with Ghidra); on the console a core
  spun there, and here a whole core of the computer did too, about 16 ms of every picture. After a few
  questions each one now waits a millisecond: 30 s at 1280 x 720 took 31 s of processor time, now
  2.7 s (4K: 1.8 s), still at 60 pictures a second without a gap in the sound. Held to a single
  processor core, the game still keeps 60 pictures a second (it used to fall short with the core full).
  The thread that reads the game's graphics commands now sleeps until the game sends some (`sub_820F8B30`,
  its only writer of the ring buffer's pointer, found with `CD_WATCH`) instead of looking every
  millisecond: paused, in the menus or behind another window it wakes 60 times a second, not 1000. The
  sound thread, with enough sound waiting, now sleeps until DarkLauncher takes some, instead of looking
  every 2 ms (582 wake-ups a second, now 252). On a
  laptop or a Steam Deck, less heat and a longer battery.
- **Mouse fix**: the pointer puts the cursor on the map's even points only, as the game's own moves do
  (two points at a time): on the points between, a unit could not be deployed ("Unit deployment not
  possible here!") although the ground was right. And the cursor is moved only on the map itself; while a stage loaded, a pointer over the
  window could make the game look at a map not yet ready, and the game could stop there.
- **The button guide follows the device (DarkLauncher 2.94)**: the game's own button pictures (A, B, X,
  Y, RB) are replaced by the keys or the PlayStation buttons in use, and come back for an Xbox
  controller.
- **Fill the screen (DarkLauncher 2.95)**: on a screen or a window of other proportions (the Steam
  Deck's 16:10, 21:9, 4:3), the game's backgrounds are widened to fill it and everything else stays in
  the middle, without black bands; on a taller screen the stage's bar of gold and crystals goes down to
  its bottom. On by default, in Settings, Picture.
- **The launcher's own pictures**: a land of crystals in pixel art as its backdrop, a picture while the
  game starts, icons for its bar and a small knight as the program's icon, painted for the project
  (FLUX.2 [klein], prompts beside them in `recomp/resources`). The achievements show their own
  pictures, read from the player's copy of the game.
- **No longer called a beta on Windows**: the game has been played to the end; the Linux build stays
  experimental.
- DarkLauncher 2.50 to 2.98 come with it (2.98: its own part of a picture is now about 0.06 ms, and it
  draws nothing again while the game is paused under its menu): among others the console mode found by itself under Steam's
  Big Picture and Game Mode, FreeSync and G-Sync on Windows, the xBR filter, soft fades between pages,
  and Chinese and Korean in its menus.

## 1.10

- **Lighter at high resolutions (DarkLauncher 2.40)**: on Windows the picture now goes to DarkLauncher
  in a texture shared on the graphics card (`dl_picture_shared`), instead of being read back through
  the processor at every picture. At 3840 x 2160 the game takes about 17 % less processor time, as
  little as at 1280 x 720 (30 s of play: 39.6 s, now 32.9 s). While DarkLauncher cannot show it (the
  first seconds, a display without the graphics card), the pixels go as before. Linux is unchanged.
- **DarkLauncher 2.41**: on Linux, the display without the graphics card is about ten times faster at
  4K, and Steam's virtual keyboard no longer opens at start (Steam's Game Mode); the menus before play
  keep their own pace, and a very slow synced picture turns vsync off for two seconds.
- The installer is titled "Cristalis (Crystal Defenders)", installs into a "Cristalis" folder and names
  its shortcuts "Cristalis – Crystal Defenders" (taking away those of the name before). An installed
  copy stays where it is; the program's files keep their names (crystal_defenders.exe, .ini, the
  saves), so that updates and Steam shortcuts go on working.
- **Linux on a real PC**: a whole game was played under Bazzite (a Linux close to SteamOS), in Steam's
  Game Mode with the new Steam Controller, with no problem seen, the first time outside WSL. The READMEs say so; the build stays experimental.
- DarkLauncher 2.20 and 2.30 come with it, with nothing visible in this game.

## 1.09

- **DarkLauncher 2.15**: the music behind the menus no longer cuts out at every move, and the
  preview keeps its pace (seen full screen at 4K, before the game is started).

## 1.08

- **DarkLauncher 2.14**: on the Internet page, "The new version's page" and "Update" appear only once
  a newer version has been found; until then the page shows only the look for new versions, with
  "This is the newest version." The first version that a 1.07 can install by itself.

## 1.07

- **The saves are in the `saves` folder**, where a player looks for them: before, the game's saves
  were in `userdata\content`, and `saves` held only DarkLauncher's list of achievements. The game
  moves the old ones there at its first start (and the game's own record of achievements with
  them); `userdata` goes once empty.
- The `saves` and `captures` folders are made at the first start, so that they can be seen before the
  first save or screenshot.
- **Updates (DarkLauncher 2.11, 2.12)**: at each start DarkLauncher reads the newest release of this
  repository (on at first; it can be turned off in Settings, Internet), says when one is out, and its "Update" downloads the release's file, checks its size and SHA-256
  against GitHub's, and installs it: the installer on Windows (it now accepts `/WAIT=<pid>` and
  `/RUN`, and gives the Windows list entry the new version), the archive's files on Linux. Saves,
  screenshots, settings and the game's data are left as they are; the game starts again.
- **DarkLauncher 2.07**: its version is no longer written at the bottom right of the menus (it is
  still in `--version` and in the crash report).
- **DarkLauncher 2.12, 2.13**: Internet is a row of the Settings page (it was the last row of Controls);
  the help texts name only what is offered (the Picture help no longer names the CRT filter and the
  scanlines); when GitHub cannot be reached, it no longer says the version is the latest.
- The READMEs say what goes over the Internet: only the look for new versions, one request to
  GitHub at each start.

## 1.06

- **DarkLauncher 2.06**: its fast forward is no longer offered (`DL_HIDE_TURBO`): it could not really
  speed this game up, which makes each picture when DarkLauncher asks for it, and it juddered. The
  game's own fast forward stays. The READMEs no longer name the Tab key for it.

## 1.05

- **No more crash when the program closes** (Windows): after DarkLauncher had saved everything, the
  program wound down while the game's threads still ran, and could crash on the way out; the next
  start then opened in safe mode (software display, in a window). It now ends at once, as on Linux.

## 1.04

The first public version: ready-made programs on the Releases page, as Unleashed Recompiled
does (no game asset in them; the player's own copy is still needed).

- **DarkLauncher 2.05**: the safe-mode page names only what the player sees (no CRT here, no HDR on
  Linux).
- **DarkLauncher 2.04**: on Linux its help texts no longer name Windows (the system's language, the
  image viewer, the trash, the file manager); the game's own "Automatic (Windows)" became "Automatic
  (system)" there, and the Linux subtitle says "(experimental)".
- **DarkLauncher 2.03**: the CRT filter and the scanlines are no longer offered on the Picture page
  (`game.hide`): a 2009 HD game made for flat screens gains little from a tube's look. They are not
  applied either; the settings file keeps their values. The READMEs and their picture follow.
- **CRT filter**: the game now tells DarkLauncher its picture is drawn 2 or 3 times larger than the
  console's 720 lines (internal 2560 x 1440 or 3840 x 2160), so that the tube's lines follow the
  console's lines; before, at 3840 x 2160 they were drawn at 2160 lines, too fine to be seen, and
  only the glow and the darker corners were left.
- A last review of the READMEs (six languages), the developers' guide, the license and the texts
  that come with the game: the Windows list entry's name, the crash report, the game's own high
  scores, DarkLauncher's MIT license, the View button held for the pause menu.
- **DarkLauncher 2.02**: the game says when it gives the last picture again (`dl_picture_same`), so
  that `--bench` and `--gpu-check` count the new pictures apart; a game that stops making them, as on
  Linux before 1.03, now shows at once ("new pictures 1187" of 1194 under WSL).

## 1.03

Prepared as the first public version; never published, as the review and the simpler Picture
page of 1.04 came first.

- **DarkLauncher 2.01**, open source under the MIT license ("DarkLauncher contributors"): its source
  is in `kit/launcher` as before, with its license (`kit/launcher/LICENSE`), which the installer and
  the Linux archive now carry as `DarkLauncher-LICENSE.txt`.
- **Linux: the game no longer stops at its title screen.** Each draw gave the vertex buffer a new
  store (`glBufferData`, a few hundred times a picture); under WSL, Mesa's driver for Direct3D 12 locked
  up in its own thread at the title screen, and the "40 pictures a second" measured were DarkLauncher
  showing the last picture again. The vertices now go one after another into one large buffer: the
  game runs at 60 pictures a second under WSL (0.9 ms of drawing a picture). It may well never have
  happened with a real Linux PC's driver, but nothing proved it.
- Linux: the picture is read back for DarkLauncher without waiting for the graphics card (two pixel
  buffers, shown one picture later), so that a slower machine such as the Steam Deck keeps the card and
  the processor busy at once.
- The project is now called **Cristalis**, "Crystal Defenders Recomp", as Kahna is "Bahamut Lagoon
  Recomp": the setup screen, the window title, the READMEs, the installer and the crash report say so.
  The program's files keep their names (`crystal_defenders.exe`, `.ini`, saves), and an installed copy
  is found again by the installer.
- A new icon, as Kahna's carries its "K": the initial C of Cristalis in the gold of the setup screen's
  title, with the crystal in its opening (program, installer, window, Linux).
- The uninstaller has the same icon in shades of grey, so that `Uninstall.exe` is not mistaken for the
  game next to it.
- The repository is now `Claudio5702/Cristalis` (the old address leads there), and the published files
  are `Cristalis-Setup.exe` and `Cristalis-linux-x86_64.tar.gz`.

## 1.02

Prepared as the first public version, with ready-made programs on the Releases page; never
published, as the name Cristalis and DarkLauncher's license came first.

- **DarkLauncher 1.33**: a sturdier crash report (the error line is written without the C library's
  heap, a lock that blocks it no longer hangs the program, a stack overflow is reported). Nothing
  changes for the player; the report still names the error on Windows (checked with a forced crash).
- The READMEs say where to download it (the Windows installer, the Linux archive), and what the
  releases hold and do not hold.

## 1.01

- **DarkLauncher 1.32**: a lighter bar (Play, Screenshots, Game, Achievements, Settings, and Quit at
  the bottom); Languages, Picture, Sound, Controls, the game folder and the defaults are in Settings.
  The Picture page gains a preset and an Accessibility page (high contrast, colour-blind filter, less
  motion, large help text).
- **Crash report**: on Windows it also names the error ("error 0xC0000005 ... access violation"):
  the runtime's own handler now hands the error to DarkLauncher before ending the program.
- The READMEs, their pictures and the texts that come with the game follow the new bar, and name the
  PlayStation 4 and 5 controllers.
- The version is in `project.h`, shown in the Windows list of installed applications too.

## 1.0

The first numbered version.

- The game on **DarkLauncher** (1.3), on Windows and on Linux: settings screen, pause menu, seven
  languages, keyboard, Xbox and PlayStation 4 and 5 controllers with vibration, achievements, its
  theme in the game's colours.
- The game's six languages; internal resolution up to 3840 × 2160; filters, CRT and HDR on Windows.
- Every draw of the game handled (the one shader left aside writes nothing).
- **What's new** page; a **crash report** that says where the game was ("W1, Stage 2, Wave 5");
  the same line ready for a Discord status.
- An installer and an uninstaller in six languages; a Linux archive with SDL3 inside.
- READMEs in the game's six languages.
