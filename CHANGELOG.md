# Changelog

Newest first. Every version so far is a beta, tested on one New 3DS.

## 0.7.1 (not released yet)

- **Closing a homebrew game from the HOME Menu no longer leaves it in memory** when the screen plugin is on for it. The next start could fail with "Couldn't set memblock size". The plugin now closes its network before the game asks the system to close it.

## 0.7.0 (not released yet)

- **Pocket Post checks for a new version when it opens.** If there is one, the red panda says so and a gold note stays on the bottom screen. It only looks: nothing is downloaded or installed.
- **The answer has to come from GitHub.** The connection is encrypted and GitHub's certificate is checked, so a wrong or fake server is ignored. GitHub sees your internet address, as any site does, and that it's Pocket Post asking. Nothing about your 3DS is sent.
- Asking Claude for the 3DS's status also says whether it's up to date, or why the check failed.

**A window on your PC, and one command for build scripts. Neither needs Claude.**

- **Pocket Post Office** is a small window for Windows. Drop `.cia` files on it, or choose them, and the red panda delivers them one after another. It shows who is using the 3DS and who is waiting, Claude's chats included, and you can pause, carry on, stop, move a job up or take one out.
- **`pocketpost send game.cia --start`** installs a build and starts it, from any build script or editor. It waits in the same line as everyone else, and its exit code says how it went.
- Installs keep going if you close the window.
- **Save, build, play.** Point a project at your source folder and build command. Each save builds it and starts the new build on your 3DS. It closes the last build of that game for this, never a different one.
- **Or copy only what you changed** to a folder on the SD card, for mods.
- **Crashes with code lines, a live log, speed graphs and pictures** each have a tab.
- Two programs asking the 3DS something at the same moment no longer makes one of them look unpaired.
- Measuring speed works in games that only have the screen plugin. It shows frames a second.

## 0.6.1 (not released yet)

- The storage report also shows how full the 3DS's own memory is. It only looks, and never changes anything there.

## 0.6.0 (not released yet)

**Pause, carry on, and see who's next.**

- **Pause an install or upload** with X, by tapping the seal, or by asking Claude. The red panda takes a tea break until you carry on.
- **Dropped connections carry on by themselves** from the same byte, with nothing sent twice and no extra card space. A dropped one is kept for 15 minutes, a paused one until you decide. Both need Pocket Post to stay open.
- **The queue is on the bottom screen** while chats are waiting, so you can see what's running and what's next.
- Tests now listen only inside the PC, so Windows Firewall doesn't ask about them.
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
