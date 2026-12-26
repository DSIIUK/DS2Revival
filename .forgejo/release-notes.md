# DS2 Revival {tag} · Faster Broken World areas, and inventory pages keep every item

This is a test build, and this page lists what changed since [v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork is the same as in v1.6.2 and the earlier 1.6.3 test builds.** If you already have it, there is nothing to download again. Otherwise extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Faster

- **Broken World areas with shining ground need less processor time.** The game saved the graphics card's settings and put them all back around every piece of that ground, often more than 200 times a frame. Now only what really changed is put back, and the picture is the same. In the areas we measured (Dryad Outpost, Arinth's Gorge and Glorydeep) this saves 4 to 9% of the processor's work per frame. Other areas and the original game are not affected. The switch is **Faster ground in Broken World** under **Options → Revival → Performance**. It is on by default and works without a restart.

## Fixed

- **Inventory pages keep every item.** If you use more than one inventory page (off by default), a page change made items disappear that the game never writes into a save, such as Drevin's own resurrect spell. They came back with the next load. They stay now.

## Please test

We tested the new ground code in Broken World on an AMD card in Windows, in single player and multiplayer. Reports help most from NVIDIA and Intel cards, and from Linux and Steam Deck. If the ground or the water in Broken World looks wrong, turn off **Faster ground in Broken World** and tell us whether that helps. Please send us `scripts\logs\DS2Revival.log` from the game folder with your report.

**Still in this build from the earlier test builds:** the fix for the crash on the Camera page of the settings, text drawn a line at a time, faster character animation and lighting, and smooth motion without a frame limit ([v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2)). The graphics device lock is skipped by default, and there are light beams on valuable items, damage per second on weapons, the full-height loading screen and more ([v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
