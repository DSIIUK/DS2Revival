# DS2 Revival {tag} · The game starts three times as fast, and cleaner shadows

This is a test build, and this page lists what changed since [v1.6.3-beta3]({repo_url}/releases/tag/v1.6.3-beta3). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork is the same as in v1.6.2 and the earlier 1.6.3 test builds.** If you already have it, there is nothing to download again. Otherwise extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## The game starts three times as fast

On our test PC the main menu of Dungeon Siege II is there after 3.5 seconds instead of 10, and Broken World's after 5 seconds instead of 16. This is on by default.

- **Compiled scripts are kept.** The game compiled all of its scripts at every start, including those of every spell effect. The results now stay in `scripts\cache` (about 20 MB for both games, 50 MB on Linux). A changed script or mod is noticed, and you can delete `scripts\cache` at any time.
- **Files are read in larger pieces** and unpacked faster. This also helps a little when you load a game.
- **Broken World's main menu no longer stands still** after it has opened. The game looked up a nonsense host name there, which took 2.7 seconds on our PC.

To go back to the game's own start, turn off **Faster game start** under **Options → Revival → Performance**. A player with it and one without can play together.

## Cleaner shadows

- **Cleaner shadows** (Image quality, off by default). The game smears the shadows of characters and objects. With this setting they are crisp, with smooth edges. It applies the next time you load a game.
- **New preset HD UI.** It turns on the HD portraits, menus and text, the cleaner shadows and smooth edges in one go. If the HD pack is missing, it shows how to install it. The preset **Recommended** also turns on the cleaner shadows.

## Fixed

- **Frame pacing without a frame limit, when your PC has been on for days.** Beta 2 made borderless mode smoother without a frame limit. That worked less and less the longer Windows had been running, because our clock became too coarse. It no longer depends on that.

## Please test

We tested the faster start in both games on Windows, in single player and multiplayer, and on one Linux machine with DXVK. Reports help most about the first start after switching the PC on, games on a hard disk, translated games and the Steam Deck. If a game does not start, set `FastStart=0` in `DS2Revival.ini` and tell us whether that helps. We tested the cleaner shadows on one AMD card in Windows. If the frame rate drops or a shadow looks wrong, turn them off and tell us which graphics card you have. Please send us `scripts\logs\DS2Revival.log` from the game folder with your report.

**Still in this build from the earlier test builds:** faster ground in Broken World and inventory pages that keep every item ([v1.6.3-beta3]({repo_url}/releases/tag/v1.6.3-beta3)). The fix for the crash on the Camera page of the settings, text drawn a line at a time, faster character animation and lighting, and smooth motion without a frame limit ([v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2)). The graphics device lock is skipped by default, and there are light beams on valuable items, damage per second on weapons, the full-height loading screen and more ([v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
