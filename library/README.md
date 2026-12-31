# The Pocket Post helper library

Put this in your own 3DS homebrew and Claude, or you, can test it from the PC: read its log, measure its speed, see its screens, press its buttons and close it. When it closes, Pocket Post opens again by itself, ready for the next build.

It only answers PCs already paired with Pocket Post on the same console. **It is for test builds.** Without `-DPOCKETPOST` every call turns into nothing, so the version you give to players has none of this in it.

## Add it

1. Add `pocketpost.c` to your build, and compile **every** file with `-DPOCKETPOST`.
2. Include the header after `3ds.h`, in each file that reads buttons or calls `aptMainLoop`:

   ```c
   #include <3ds.h>
   #include "pocketpost.h"

   gfxInitDefault();
   pp_start("My Game");
   while (aptMainLoop()) {         // once per frame, as usual
       hidScanInput();
       ...
   }
   pp_stop();
   gfxExit();
   ```

3. If you build a CIA, its `.rsf` needs the `soc:U` service and `DirectSdmc` file access.

The header takes over `aptMainLoop` and the `hid` button, touch, Circle Pad and C-Stick calls. That is how it counts frames and presses buttons for you. A second thread that watches the buttons should call the real functions, so include the header after that code.

Optional: `pp_log("Loaded %d trees", n)` writes to the log, and `pp_value("trees", n)` reports a number to watch.

If your game uses the network itself, call `socInit` before `pp_start` and `socExit` after `pp_stop`.

## Use it

- **`test_game`** does the whole round: install, start, play steps, compare pictures with the approved ones, then report speed, log and crashes.
- **`game_log`**, **`game_performance`**, **`game_screenshot`**, **`game_press`** and **`close_game`** do one thing each while the game runs.
- After a crash, `game_log` reads the last run's log from `/3ds/PocketPost-logs`, and `latest_crash` explains the crash.
- **`debug_game`** stops at a function or line using Luma's own debugger. It works without this library, but needs two switches in Luma's menu first.

`example/main.c` is a small app that uses all of it. `3ds/build.ps1` builds it as `ParcelTest.cia`.
