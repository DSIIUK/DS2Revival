# DS2 Revival {tag} · Teleports in about two seconds, and settings that apply at once

This is a test build, and this page lists what changed since [v1.6.3-beta7]({repo_url}/releases/tag/v1.6.3-beta7). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork has a new picture for Broken World's menus.** If you use the artwork with Broken World, download it again: extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Teleports take two to three seconds instead of ten

A town portal or teleporter used to take exactly ten seconds on every PC, and often textures and objects still appeared in front of you afterwards. Now you arrive as soon as the new area is loaded. We measured 2.0 to 3.2 seconds on one Windows PC with a fast drive. If loading takes longer on yours, the teleport waits, up to the game's ten seconds. On a slower Linux machine the first trip took 3.6 seconds instead of 10.5.

This works in single player and for your own trips in a multiplayer game that you host. Other players' trips keep the game's own time. To go back, turn off **Options → Revival → Performance → Fast teleports**.

## The settings page

- **Changes apply at once.** You see what a setting does while the menu is open. **OK** keeps it, **Cancel** puts back what you had. A few settings wait for **OK**, such as the resolution and the window mode, and the few that need a restart say so.
- **Presets keep your settings safe.** Before a preset replaces them, your settings are saved as the first free one of your own three presets, and the button becomes **Undo** until you close the menu.
- **All categories in one list.** Press the name of the category to see them all. The arrows still go one by one.
- **The menu opens where you left it**, until you close the game.
- **Default** now says what it stands for, for example **Default: 1**.

## Better picture

- **Smooth leaves, grass, fur and cloth** (on by default). Anti-aliasing used to smooth the edges of models only. Leaves and grass are pictures with holes, and the edges of these holes stayed hard. They are smooth now, and thin twigs no longer break up into dots. It cost no frame rate in our tests. It needs one of the MSAA settings, which are the default. To go back, turn off **Smooth leaves and grass** under **Options → Revival → Image quality**.
- **Broken World's menus on wide screens** (optional HD artwork). The pictures beside the menu did not match the hall in the middle. They now continue it without a visible seam.
- **Supersampling is more than twice as fast.** With `AntiAliasing=ssaa4` and contact shadows, two test scenes at 4K on an RTX 4070 went from 143 to 294 and from 120 to 305 frames per second.

## Fixed

- **No hidden limit at the screen's refresh rate.** With the frame rate limit off, or set above the refresh rate, some graphics cards still held the game at the refresh rate in borderless mode. The frame rate limit also changes at once now, even with `maxfps=` in the launch options.
- **A freeze of about five seconds.** The game could stand still when it stopped its loading thread, because both waited for each other. We found this in the original game's code and could repeat it with a test.
- **Short standstills while files load.** With **Skip the graphics device lock** on, which is the default since beta 1, the game could stop for a tenth of a second or longer when textures were loaded.
- **Safer device lock setting.** A few graphics calls did not wait for the loading thread. We found this in a review and do not know whether it caused any crash that a player reported.
- **Broken World: the host's camera at the start.** The host of a new multiplayer game sometimes began with the camera about 3 m behind the hero. It starts at the normal distance now.
- **For mod makers: the light of HD models works.** Lighting maps of glTF models never had an effect before.

## Please test

We tested both games on Windows, on an AMD and an NVIDIA card, in single player and in multiplayer between two copies on one PC. Both also passed a short test on Linux with DXVK. We have not tested a game over the internet, and we started most teleports with a command, not at a teleporter. Reports help most about **teleports**, above all from PCs with a hard disk, and about **the frame rate without a limit** on AMD cards. If you arrive and the area is not complete, or the game freezes, please tell us where you came from and where you went, and send us `scripts\logs\DS2Revival.log` from the game folder.

**Still in this build from the earlier test builds:** contact shadows that stay behind smoke with every anti-aliasing setting ([v1.6.3-beta7]({repo_url}/releases/tag/v1.6.3-beta7)). Contact shadows that cost far less, above all on NVIDIA cards, and no longer form rings ([v1.6.3-beta6]({repo_url}/releases/tag/v1.6.3-beta6)). Clearer water and ice, no contact shadows over smoke with the default anti-aliasing, a shorter start and two fixes for beta 4 ([v1.6.3-beta5]({repo_url}/releases/tag/v1.6.3-beta5)). The game starts three times as fast, optional cleaner shadows, the preset HD UI and steady motion on PCs that have been on for days ([v1.6.3-beta4]({repo_url}/releases/tag/v1.6.3-beta4)). Faster ground in Broken World and inventory pages that keep every item ([v1.6.3-beta3]({repo_url}/releases/tag/v1.6.3-beta3)). The fix for the crash on the Camera page of the settings, text drawn a line at a time, faster character animation and lighting, and smooth motion without a frame limit ([v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2)). The graphics device lock is skipped by default, and there are light beams on valuable items, damage per second on weapons, the full-height loading screen and more ([v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
