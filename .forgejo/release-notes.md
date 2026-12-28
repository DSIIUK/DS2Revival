# DS2 Revival {tag} · Fast teleports for players who join, and a second thread for drawing

This is a test build, and this page lists what changed since [v1.6.3-beta9]({repo_url}/releases/tag/v1.6.3-beta9). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork** has no new pictures. If you have it from beta 9, you do not need to download it again. If you want to add it, extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Fast teleports for players who join

Since beta 8 a town portal or teleporter takes about two seconds instead of ten, but only in single player and for the host of a multiplayer game. Players who join now get it, too. In our test with two games on one PC they arrived after 2.2 to 3.6 seconds, in both games.

**Both sides need this build.** If the host or the joining player has an older version, that player's trips take the game's ten seconds as before, and everything else works as usual. The host's picture stays as smooth as before while others travel. To go back, turn off **Options → Revival → Performance → Fast teleports**.

## New option: a second thread for drawing

The game makes all of its graphics calls, about 20,000 for every frame, on one processor core. **Options → Revival → Performance → Second thread for drawing** gives them to a second core. It is off by default and works at once, without a restart.

- **What it gains.** When your processor is the limit, a frame took 13 to 21% less time in our tests, on one AMD and one NVIDIA card. That is about 15 to 25% more frames per second.
- **When it gains nothing.** When the graphics card or the frame rate limit is the limit, the frame rate stays the same. With the frame rate limit off, on an RTX 4070 at 4K, the slowest frames of a fight even took longer. With the default limit they did not.
- **What it needs.** A borderless or normal window, Windows' own Direct3D 9 (not DXVK, Wine or Proton) and at least 4 logical processor cores. If it cannot work on your PC, the settings page says so.
- **Not in a preset.** The preset **Best performance** leaves it off, so switch it on yourself.
- **One open question.** An early version of it crashed once, when a game was continued from the main menu. We repeated the same steps 72 times, half of them with the setting on, and it did not happen again. We do not know whether this setting was the cause.

## Please test

- **Multiplayer over the internet.** We tested the teleports with two games on one PC only. We would like to know how long a joining player's teleport takes over a real connection, and with three or four players.
- **Second thread for drawing.** We have not tested it on Intel graphics, together with real overlays such as Steam's, or for hours at a time. If the game crashes or the picture looks wrong with it, turn it off and tell us your graphics card.

In both cases please send us `scripts\logs\DS2Revival.log` from the game folder.

**Still in this build from the earlier test builds:** sliders that keep what you set, the wall on both sides of the loading picture, and no flicker behind the Steam overlay ([v1.6.3-beta9]({repo_url}/releases/tag/v1.6.3-beta9)). Teleports in two to three seconds, settings that apply at once, smooth leaves and grass, and no hidden frame rate limit ([v1.6.3-beta8]({repo_url}/releases/tag/v1.6.3-beta8)). Contact shadows that stay behind smoke with every anti-aliasing setting ([v1.6.3-beta7]({repo_url}/releases/tag/v1.6.3-beta7)). Contact shadows that cost far less, above all on NVIDIA cards, and no longer form rings ([v1.6.3-beta6]({repo_url}/releases/tag/v1.6.3-beta6)). Clearer water and ice, no contact shadows over smoke with the default anti-aliasing, a shorter start and two fixes for beta 4 ([v1.6.3-beta5]({repo_url}/releases/tag/v1.6.3-beta5)). The game starts three times as fast, optional cleaner shadows, the preset HD UI and steady motion on PCs that have been on for days ([v1.6.3-beta4]({repo_url}/releases/tag/v1.6.3-beta4)). Faster ground in Broken World and inventory pages that keep every item ([v1.6.3-beta3]({repo_url}/releases/tag/v1.6.3-beta3)). The fix for the crash on the Camera page of the settings, text drawn a line at a time, faster character animation and lighting, and smooth motion without a frame limit ([v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2)). The graphics device lock is skipped by default, and there are light beams on valuable items, damage per second on weapons, the full-height loading screen and more ([v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
