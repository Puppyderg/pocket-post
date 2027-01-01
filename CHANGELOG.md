# Changelog

Newest first. Every version so far is a beta, tested on one New 3DS.

## 0.10.0

**Powerful switches, 3D depth from the PC, and Pocket Post Office as one file.** Pocket Post can now do two riskier jobs, but only after you say yes on the 3DS itself.

![The switches on the 3DS, and the question it asks when a PC wants one](art/release/switches-3ds.png)

- **Two powerful switches, both off until you turn them on.** *Start-up files* lets a paired PC add, replace and delete files in `/luma` and `/gm9`, and replace `boot.firm`. *Set the clock* lets it set the 3DS's date and time. Press SELECT on the 3DS to see them, or tick one in Pocket Post Office's Tools tab, which asks on the 3DS and waits for you to press A. A PC can never turn one on by itself, both switch off when Pocket Post closes, and a red strip on the 3DS shows while one is on. `Nintendo 3DS` and Pocket Post's own pairing files stay locked whatever the switches say, `boot.firm` and the `/luma` folder can be replaced but never deleted or moved, and system titles are not offered at all. Tried on a New 3DS: both switched on there with SELECT, the clock was set, a test file was added to `/gm9`, read back and removed, and the fixed locks still refused. Asking from the PC and pressing A hasn't been tried on a real 3DS yet.
- **Claude can ask for them too,** with `show_switches`, `set_switch` and `set_clock`. Asking only puts the question on the 3DS's screen.

![The same switches in Pocket Post Office's Tools tab](art/release/switches-pc.png)

- **Set a test build's 3D depth from the PC.** A game built with the helper library can be told to see the 3D slider at any depth for a while, from Claude (`game_3d`), from a test run (`3d 50`, `3d off`) or from a new control in Pocket Post Office's Log and speed tab. That makes it possible to check 3D drawing and measure what it costs without touching the 3DS. The real slider always gets it back: when the time is up (five minutes at most), the moment someone moves the slider, when the PC hands it back, and whenever the game starts. Games need no change beyond rebuilding with the new library; games without the library are not affected. Tried on a New 3DS with a test build: setting the depth, the timer, moving the slider and handing back from the PC all worked, and drawing flat cut graphics time from 27 ms to 19 ms a frame. The top screen was seen going flat and back. Not yet tried with the slider resting part-way.

![The 3D depth control under the speed graphs, with example numbers](art/release/depth-control.png)

- **Pocket Post Office as one program file.** `PocketPostOffice.exe` needs no installing: the first time it runs it unpacks itself into your own app folder, then opens the window. It can be moved or deleted freely, and it leaves an updated copy alone. `PocketPost-Setup.exe` is still there for shortcuts and the `pocketpost` command. Both now carry their name, version and publisher in Windows' Properties window. Neither is code-signed, so Windows may still warn the first time.
- **Changing the 3DS's date no longer crashes Pocket Post.** Its animations kept time with the 3DS clock, so a big jump broke the drawing. Found on a New 3DS when the clock was moved back 25 years; the fix is built but not yet tried there.

Still a beta, tested on one New 3DS. Pressing A on the 3DS to fetch this version couldn't be tried before it was published.

## 0.9.1

**Closing no longer restarts your 3DS.** A small release that fixes the one rough edge in 0.9.0.

![Before: please wait and a restart. Now: straight back to HOME](art/release/clean-close.png)

- **Close Pocket Post and you're back at the HOME Menu.** 0.9.0 asked for the New 3DS's largest memory mode, which it never needed, and leaving that mode means "please wait" and a restart. Closed twice from the HOME Menu on a New 3DS without one.
- **Starting an app just after installing it waits ten seconds first.** The HOME Menu can stop with "the SD card was removed" when asked to start something installed a moment ago. Updates use the same wait, so an update takes a little longer and shows a countdown. Tried three times on a New 3DS, including updating from 0.9.0.
- **The updater has its own grey icon,** so it can't be taken for Pocket Post if it's ever left on the HOME Menu.
- **Closing never waits long for the network.** A slow update check used to be able to hold it up.
- **The PC waits for the old version to close** before it says an update is done.

![Pocket Post's icon, and the updater's grey one](art/release/updater-icon.png)

Still a beta, tested on one New 3DS. Pressing A on the 3DS to fetch this version couldn't be tried before it was published.

## 0.9.0

**Mods, saves and files.** Three new tabs in Pocket Post Office, made for playing rather than building.

![Dropping a mod, choosing its game, and switching it on and off](art/release/mods-tour.gif)

- **Drop a mod, flip a switch.** Folders and zips both work. Turning a mod off keeps its files on the SD card. It never replaces files from another mod, and tells you which two clash.
- **It asks when it isn't sure.** Some downloads hold several versions, or don't say which game they're for. It shows what it found and lets you pick.
- **Mod files you already had** can get a switch too.

![A save waiting to be put back](art/release/saves-tab.png)

- **Edit a save in your own editor.** It makes a fresh backup, opens a copy, and puts it back when you say so. Then it reads the save again to check it. If you played in between, it tells you first.
- **Put back any older backup,** or back up every save with one button.
- **Game Boy Advance saves** can be backed up, but not edited or put back.

![The SD card as folders](art/release/files-tab.png)

- **Browse the SD card.** Drop files in, copy them out, rename and delete. System areas are locked, and deleting always asks.
- **Long game lists open much faster.** Pocket Post remembers each game's name instead of opening every game to read it. The first look after this update still takes a while.

*The pictures use made-up games and mods.*

## 0.8.0

**A setup program, updates with one button, and more tools to work with.**

![The setup window](art/release/setup.png)

- **One file to install on the PC.** `PocketPost-Setup.exe` brings everything it needs, so you don't need Python or Claude. It installs without admin rights, and comes off again from Windows' list of apps.
- **Connect Claude by copying one line** from the Tools tab.
- **Press A to update, on the 3DS.** When there's a new version, Pocket Post offers it. B skips that version. It asks for the charger first if the battery is under 30%.
- **Or press Update in Pocket Post Office.** It updates the PC, then the 3DS. It looks once a day while it's open, and always asks.
- **Every update has to be signed.** The signing key isn't on GitHub, so a file swapped there is refused. So is an old version posted as a new one.
- **Try a build in Azahar,** the 3DS emulator, from the new Tools tab, from a project, or with `pocketpost try game.cia`. Nothing gets installed in Azahar.
- **Programs that send to FBI work too.** Turn it on in the Tools tab and point them at 127.0.0.1. Their `.cia` files join the line. Only programs on the same PC can connect.

![The Tools tab](art/release/tools-tab.png)

*The Tools tab, with example data.*

![The 3DS offering a new version](art/release/update-offer.png)

*What the 3DS shows when there's a new version. The number is made up.*

If you have 0.7.1 or older, move to this one the way you did before, one last time.

## 0.7.1

**A window on your PC, pausing, and an update check.** The biggest update so far. It also holds everything from 0.6.0, 0.6.1 and 0.7.0, which were never published.

![Pocket Post Office: the line, projects, log and speed, and pictures](art/release/office-tour.gif)

*Pocket Post Office, shown with example data.*

### Pocket Post Office, for your PC

It works without Claude. Open `Pocket Post Office.bat`.

| Tab | What it does |
|---|---|
| **In line** | Drop `.cia` files and the red panda delivers them one after another. See who has the 3DS and who is next, then pause, stop, reorder or take jobs out. |
| **Projects** | Save a file, and it builds and starts the new build on your 3DS. Or copy only the files you changed, for mods. |
| **Crashes** | The newest crash reports, with the function and line when it has the matching build. |
| **Log and speed** | The running game's log, and live graphs of frames a second, processor and graphics time. |
| **Pictures** | What both screens show, and a switch for each game you allow. |

- **One line for build scripts:** `pocketpost send game.cia --start` waits its turn, installs and starts a build. Its exit code says how it went.
- **Installs keep going** if you close the window.

### On the 3DS

![The red panda has tea while an install is paused](art/release/tea-break.gif)

- **Pause and carry on.** Press X, tap the seal, or ask Claude. The red panda has a cup of tea until you're ready.
- **Dropped Wi-Fi isn't the end.** An install or upload carries on from the same byte. A dropped one is kept for 15 minutes, a paused one until you decide. Pocket Post has to stay open.
- **See who's next.** The line is on the bottom screen while others are waiting.
- **It tells you about new versions.** Pocket Post asks GitHub when it opens. It only looks, and never downloads or installs by itself. The connection is encrypted and GitHub's certificate is checked. GitHub sees your internet address, as any site does.

### For Claude

- **The storage report** also shows how full the 3DS's own memory is.
- **The status** says whether Pocket Post is up to date.

### Fixed

- **Homebrew closed from the HOME Menu could stay in memory** when *see and play* was on for it. The next start then failed with "Couldn't set memblock size". This was in 0.4.0 and 0.5.0.
- Two programs asking the 3DS something at the same moment could make one look unpaired.
- Measuring speed failed in games that only have the screen plugin. It now shows frames a second.
- Tests listen only inside the PC, so Windows Firewall doesn't ask about them.
- The build script no longer trips over devkitPro's own `cmd`, which could leave old pieces in a build.

## 0.5.0

**Taking turns.** Several Claude chats can share one 3DS without getting in each other's way.

- **Commands line up by themselves.** Installs, launches and button presses wait for their turn. Quick looks only wait while a command is running.
- **Chats can reserve the 3DS** for a job of several steps, and leave each other notes to agree on a better order.
- **You can ask Claude** who is using the 3DS, or to move something to the front.
- **A start animation.** A sealed envelope opens and the red panda jogs out to work. Any button skips it.

## 0.4.0

**See and play.** Claude can now look at a running game and play it, not just install it.

- **See both screens** of a running game, as pictures on your PC.
- **Use every control:** buttons, HOME, D-Pad, Circle Pad, C-Stick, ZL, ZR and the touch screen.
- **Close the game** from the PC and land back in Pocket Post.
- **A switch for each game.** Press Y in Pocket Post for the new Games screen, or ask Claude. Everything is off until you turn it on.
- Games that already have someone else's Luma plugin are left alone.

Also new:

- Fewer hints along the bottom screen. Hold L to see how to forget paired PCs.
- Starting or closing a game no longer cuts off the answer to the PC.
- The helper library can press the C-Stick too.

## 0.3.2

- Says plainly when a game has no save, instead of showing an error number.

## 0.3.1

- Copies Game Boy Advance Virtual Console saves off the console. It can't put them back yet.
- Sends files at about 1 MB/s, up from 0.2 to 0.5 MB/s.
- Steadier automatic test runs.

## 0.3.0

- Updates itself over Wi-Fi.
- A helper library for your own games: live log, speed, pictures, button presses and automatic tests.
- Backs up 3DS game card saves and the extra data some games keep outside their save.
- Copies the SD card to your PC, then only what changed.

## 0.2.x, after the first beta

- Fixed the flickering speech bubble and dropped connections.
- Keeps dated copies of every save on your PC.
- Reports what is filling the SD card, and copies new screenshots as PNGs.
- Names the function and line in your own build's crash dumps.

## 0.2.0

The first public beta: files, installs, saves, crash dumps and screenshots, delivered by a red panda.
