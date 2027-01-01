![Pocket Post, a red panda post office for your 3DS](art/release/banner.gif)

# Pocket Post

A red panda post office for your 3DS. It lets [Claude](https://claude.ai), or you, work with a homebrew-enabled console over Wi-Fi: copy files, install and launch your own builds, back up saves, read crash dumps, and see and play a running game.

[Download](https://github.com/Puppyderg/pocket-post/releases) · [What's new](CHANGELOG.md) · [Set it up](#set-it-up)

![Claude walking around in Wanderisle, a homebrew game, on a real 3DS](art/release/see-and-play.gif)

*Claude looking around in Wanderisle, a homebrew game, on a real New 3DS.*

![Pocket Post Office, the window for your PC](art/release/office-tour.gif)

*[Pocket Post Office](#without-claude), a window for your PC that works without Claude. Shown with example data.*

![Pairing, then installing a build](web-demo/demo.gif)

The last picture is a recording of the demo in `web-demo/index.html`. Download that file and open it in a browser to try it. The demo is scripted and sped up, and never connects to a console.

**This is a beta.** It has only been run on one New 3DS. Back up your SD card before you use it. Restoring extra data, 3DS game card saves, game patches, the SD card copy and the debugger have only been tested on a PC so far.

## Before you start

- **There is no confirmation on the 3DS for deleting or uninstalling.** Only pairing a new PC needs a button press. Claude is told that these are permanent, but read what it is about to do.
- **Use it only on Wi-Fi you trust.** Requests are signed, and the pairing key is never sent, so other devices can't give orders. But files, saves and names are not encrypted, and someone able to interfere with the network could change a file on its way.
- System titles, boot files, Luma's own files and changes to the `Nintendo 3DS` folder are always refused.
- Uninstalling backs up the save first, and stops if it can't.

## You need

- A 3DS or 2DS with [custom firmware](https://3ds.hacks.guide) and FBI
- A Windows 10 or 11 PC (64-bit) on the same Wi-Fi. The setup program brings everything else. Mac and Linux haven't been tried.
- Claude Code or Claude Desktop, only if you want Claude to use it

## Set it up

**1. On the 3DS.** Get `PocketPost.cia` from [the newest release](https://github.com/Puppyderg/pocket-post/releases), copy it to the SD card and install it with FBI. Then open Pocket Post. You only need FBI this once.

**2. On the PC.** Get `PocketPost-Setup.exe` from the same page and run it. From 0.10.0 there is also `PocketPostOffice.exe`, the same program as one file that needs no installing.

![The setup window](art/release/setup.png)

Windows will probably say it protected your PC, because the program isn't signed with a paid certificate. Check that you got it from this project's releases, and compare its SHA-256 with the one on the release page if you like. Then choose *More info* and *Run anyway*. It only installs for your Windows account and never asks for admin rights.

**3. Pair them.** Type the six digits from the 3DS into the window, then press A on the 3DS.

That's all. Drop a `.cia` on the window to install it.

**4. Claude, if you want it.** In the **Tools** tab, press *Copy for Claude Code* and paste it into a terminal, or *Copy for Claude Desktop* and paste it into `claude_desktop_config.json`. Then restart Claude. If you already have a `mcpServers` part in that file, add only the `pocket-post` entry to it.

If Windows asks about the firewall, allow private networks. If the 3DS can't be found, give Claude the address from the top right of its bottom screen. A VPN can get in the way.

Pocket Post never asks for your Claude login or an API key.

To remove it, use Windows' list of installed apps. Your pairing, settings and anything copied off the 3DS stay.

<details>
<summary>Without the setup program, using your own Python</summary>

Install [Python](https://www.python.org/downloads/) 3.9 or newer, download this project, and keep it somewhere permanent. `Pocket Post Office.bat` opens the window. Nothing outside Python itself is needed. For Claude Code:

```
claude mcp add --scope user pocket-post -- python "C:\path\to\pc\pocket_post.py"
```

</details>

### Your first build

With a project that makes a `.cia`:

1. In the **Projects** tab, press *Add a project*, choose its folder, and give your build command and the `.cia` it makes.
2. Turn it on, then save a source file. It builds, installs and starts on the 3DS.
3. Add the [helper library](library/) to your game to get its log, speed and pictures in the other tabs. No project yet? `library/example` is a small one to start from.

### Tell me how it goes

It has only been tried on one New 3DS. If you have another model, or something breaks, please [open a report](https://github.com/Puppyderg/pocket-post/issues/new?template=beta.yml). "It all works" helps too. Reports are public, so leave out saves and pairing files.

### Without Claude

Open Pocket Post Office from the Start menu: drop `.cia` files on it, and pause, reorder or stop what is in line. It uses Microsoft Edge to draw the window, and only your PC can reach it.

Its other tabs are for making games:

- **Projects**: give it your source folder, your build command and the `.cia` it makes, then turn it on. Each time you save, it builds and starts the new build on the 3DS. A failed build shows its errors and sends nothing. It closes the last build of that same game first, so anything unsaved in it is lost, but never a different game. It can also copy changed files to a folder on the SD card, for mods. It never deletes there.
- **Crashes**: the newest reports from Luma. For projects with an `.elf`, they show the function and line. That needs devkitPro and a build made with `-g`.
- **Log and speed**: the running game's log, frames a second, and processor and graphics time, live. Needs the [helper library](library/) in the game. With only the screen plugin you get frames a second.
- **Pictures**: what both screens show, and which games may be seen and played from the PC.
- **Tools**: try a `.cia` in [Azahar](https://azahar-emu.org) on the PC, take games from programs that send to FBI (point them at `127.0.0.1`), copy what Claude needs, and check for updates.

To send a build from a script or an editor:

```
pocketpost send game.cia --start
```

It waits its turn, installs over the older version and starts it. Add `--close` to close this same game first if a test build of it is still running (anything unsaved in it is lost), or `--keep` to leave an installed version alone. It answers 0 when done, 1 when something went wrong, 2 for a mistyped command and 3 when `--keep` found it already installed. The setup program can put `pocketpost` on your PATH. Otherwise use the full path to `pocketpost.bat`.

For everything else:

```
python pc\pocket_post.py help
python pc\pocket_post.py pair_3ds code=123456
python pc\pocket_post.py list_files path=/
```

In Git Bash, set `MSYS_NO_PATHCONV=1` first, or it rewrites paths that start with `/`.

## What it can do

| | |
|---|---|
| Files | List, search, copy both ways, make folders, move, delete |
| Titles | List, install from the PC or SD card, launch, uninstall |
| Saves | Back up and restore, including game cards and the extra data some games keep outside their save. Backups go in `/3ds/PocketPost-saves` |
| Mods | Drop a folder or zip on Pocket Post Office and switch each mod on and off. Turning one off keeps its files, in `/3ds/PocketPost-mods`. If it isn't sure what something is or which game it's for, it asks |
| Save editing | Edit backs a save up, opens it in your own editor, and puts it back when you say so. Saves the 3DS can't open as files, such as Game Boy Advance ones, can only be backed up |
| Homebrew | Install a new build, launch it, then read the crash dump if it crashed. Give it the matching `.elf` (built with `-g`) to see the function and line |
| On your PC | Keep dated copies of every save, copy new Luma screenshots as PNGs, and get a report of what fills the SD card (it deletes nothing) |
| Any game | Turn on *see and play* for a game, and Claude can look at both screens, press buttons, move the sticks, touch the screen and close it again. Press Y in Pocket Post for the switches |
| Your own games | With the [helper library](library/README.md): live log, speed, pictures, button presses and automatic test runs |
| SD card | Copy it to the PC, then only what changed |
| Extras | Game patches, battery and space, notes for the panda to deliver |

![Dropping a mod, choosing its game, and switching it on and off](art/release/mods-tour.gif)

*A made-up mod, in Pocket Post Office.*

![Every screen, as drawn by the test build](art/screens-preview.png)

### Several chats at once

Chats on the same PC take turns with the 3DS by themselves. Ask Claude "who is using the 3DS?" to see the queue, or ask it to move something to the front. Restart chats that were open before you updated, or they won't know about the queue. Scripts can share a chat's turn by setting `POCKETPOST_CHAT` to the same name for each command.

### Pausing and dropped connections

Press X on the 3DS, tap the seal, or ask Claude to pause an install or upload. It carries on from the same place. If the Wi-Fi drops, it reconnects and carries on by itself. If the chat that was sending it has closed, ask any other chat to resume it. Keep Pocket Post open, because closing it throws the unfinished part away.

## Good to know

- It only works while it's open on the screen. Launching a title closes it, so you have to reopen it afterwards. Claude can bring it back if the title has *see and play* turned on or is a test build with the helper library.
- *See and play* is new. It has been tried in one homebrew game and one small commercial game, on a New 3DS only. Leave it off for games you play online, and save before you let Claude close a game.
- It needs Luma3DS 13 or so with its plugin loader turned on: hold L, press Down and SELECT, and look for *Plugin Loader*. Each switch adds or removes one file, `/luma/plugins/<title id>/PocketPost.3gx`. The game and its save are never changed. Luma loads one plugin per game, so a game that already has another is left alone.
- B stops a transfer. L + Y forgets every paired PC (hold L to see the hint).
- Sending runs at about 1 MB/s on the one console it was tried on (0.2 to 0.5 MB/s before 0.3.1). Copying back is about 1.5 MB/s.
- From 0.3.0 it can update itself over Wi-Fi with `update_pocket_post`. A small helper app appears on the HOME Menu while that runs, then removes itself. Older versions need FBI.
- From 0.8.0, the 3DS and Pocket Post Office each offer new versions and install one once you say yes. They only accept releases signed with the author's key, which isn't on GitHub. Files you send from your own paired PC aren't checked this way, so your own builds still install. A copy made with `git clone` is never replaced: use `git pull`.
- Game Boy Advance Virtual Console saves can be copied off, in the console's raw format, but not put back yet. DS game cards aren't supported.
- Files copied off the console go in `Pocket Post` in your own user folder, or in `from 3DS` if you run it from a download of this project. Don't publish what's in there.
- The setup program includes Python 3.15. Updates from the window don't change that part, so run a newer setup program over the old one now and then.

## Build it

You need [devkitPro](https://devkitpro.org/wiki/Getting_Started) with the 3DS tools, ImageMagick, Python, and `makerom` from [Project_CTR](https://github.com/3DSGuy/Project_CTR/releases).

```
powershell -ExecutionPolicy Bypass -File 3ds\build.ps1 -Makerom C:\path\to\makerom.exe
```

The tests run the console's real server code on the PC against a pretend SD card. They need a Windows gcc such as [w64devkit](https://github.com/skeeto/w64devkit), and Git Bash:

```
bash test/build_host.sh /c/path/to/w64devkit/bin
test/build/host.exe unit
python test/test_all.py test/build/host.exe T
python test/test_all.py test/build/host.exe Library
python test/test_turns.py
python test/test_office.py test/build/host.exe Office
python test/test_players.py test/build/host.exe
python test/test_signed.py test/build/host.exe
```

To make the setup program and try it as a PC without Python would:

```
python setup/build.py PocketPost-Setup.exe
python setup/build.py --portable PocketPostOffice.exe
python test/test_setup.py test/build/host.exe PocketPost-Setup.exe
```

| Folder | |
|---|---|
| `3ds` | The console app |
| `plugin` | The Luma plugin behind *see and play* |
| `library` | The helper for your own games, with an example |
| `pc` | The connector, window and command line |
| `setup` | The setup program |
| `art` | Pictures |
| `test` | Tests and screen previews |
| `web-demo` | The playable demo, in one file |

## How pairing works

The six digits choose the starting point of a Curve25519 key exchange, following the idea behind CPace. Both sides work out the same key, and it is never sent. Someone listening learns nothing they can test codes against, and a wrong guess uses up the attempt. The code is in `3ds/source/pake.c`. It was written for this project and has not been independently reviewed.

## Credits and licence

- Code: MIT, see [LICENSE](LICENSE). Written with Claude.
- Secure connections: [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 3.6.8, used under [Apache 2.0](3ds/mbedtls/LICENSE).
- The setup program includes [Python](https://www.python.org), under [its own licence](https://docs.python.org/3/license.html), a copy of which is installed with it.
- Art: made with PixelLab, under [its own terms](art/LICENSE.md).
- Built on [libctru](https://github.com/devkitPro/libctru), [citro2d](https://github.com/devkitPro/citro2d) and [citro3d](https://github.com/devkitPro/citro3d). The Curve25519 arithmetic follows [TweetNaCl](https://tweetnacl.cr.yp.to).
- The banner's card shape comes from Wanderisle, a game by the same author.

Not affiliated with Nintendo or Anthropic. For your own homebrew, files and saves; it contains no Nintendo code, keys or games.
