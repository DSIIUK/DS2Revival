# DS2 Revival {tag} · Clearer water, no contact shadows over smoke, and two fixes for beta 4

This is a test build, and this page lists what changed since [v1.6.3-beta4]({repo_url}/releases/tag/v1.6.3-beta4). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork is the same as in v1.6.2 and the earlier 1.6.3 test builds.** If you already have it, there is nothing to download again. Otherwise extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Fixed

- **No more crash when Windows runs out of memory.** Since beta 4 the mod keeps the game's compiled scripts for the next start. If Windows had no memory left while they were being written, the game stopped. We saw this once on our own PC. The mod now skips the writing and the game goes on.
- **The first start after an update writes far less.** Beta 4 wrote the kept scripts about 40 times in two seconds, now it is once or twice.
- **Contact shadows no longer show through smoke, spells and names.** The dark edges in corners and under objects were drawn on top of everything in front of them. This works with the default anti-aliasing. With `AntiAliasing=off` or `smaa` they still show through.

## Better picture

- **Clearer water and ice** (on by default). What you see below the surface is drawn at twice the width and height, so stones and plants under water are no longer a smear. Waves and colours stay the same. We could not measure a cost. To go back, set **Water and ice detail** under **Options → Revival → Image quality** to **The game's own**.

## Faster

- **Compiled shaders are kept too**, next to the scripts in `scripts\cache`. Together with a faster way to load the reflections on water, this saves about 0.15 seconds at the start and again when you load a game.
- **A shorter start.** On our test PC the main menu came about 0.5 seconds earlier in Dungeon Siege II and 0.7 seconds earlier in Broken World than with beta 4.
- **Faster character animation, second step.** It saves another 4% of the processor's work per frame in a fight, and the result is identical to the game's own.

## Safer loading

- **Safer loading thread** (Game fixes, on by default). The game loads textures and objects in the background and guards its lists with a lock. That lock has a very small gap, in which the game can read a list while it is being changed. The mod closes it. We found this in the game's code. We do not know whether it caused any crash that a player reported.

## Please test

We tested this in both games on Windows, in single player and multiplayer, on one AMD and one NVIDIA card. Reports help most about the first start after switching the PC on, games on a hard disk, translated games, Intel graphics and the Steam Deck. If a game does not start, set `FastStart=0` in `DS2Revival.ini` and tell us whether that helps. If water or smoke looks wrong, please send a screenshot and tell us which graphics card you have. Please send us `scripts\logs\DS2Revival.log` from the game folder with your report.

**Still in this build from the earlier test builds:** the game starts three times as fast, optional cleaner shadows, the preset HD UI and steady motion on PCs that have been on for days ([v1.6.3-beta4]({repo_url}/releases/tag/v1.6.3-beta4)). Faster ground in Broken World and inventory pages that keep every item ([v1.6.3-beta3]({repo_url}/releases/tag/v1.6.3-beta3)). The fix for the crash on the Camera page of the settings, text drawn a line at a time, faster character animation and lighting, and smooth motion without a frame limit ([v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2)). The graphics device lock is skipped by default, and there are light beams on valuable items, damage per second on weapons, the full-height loading screen and more ([v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
