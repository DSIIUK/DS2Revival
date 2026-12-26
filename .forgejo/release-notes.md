# DS2 Revival {tag} · The Camera page no longer crashes, and more frames per second

**If you have v1.6.3-beta1, please update.** That build crashes in both games as soon as you open **Options → Revival → Camera**. This one fixes it.

This is a test build, and this page lists what changed since [v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork is the same as in v1.6.2 and v1.6.3-beta1.** If you already have it, there is nothing to download again. Otherwise extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Fixed

- **The Camera page of the settings no longer crashes the game.** The new number boxes were slightly too narrow for the word "Default", and the game crashes when a short text does not fit its box. The boxes now fit their text, and a text that is too wide can no longer crash the game. We opened every settings page in both games, from the main menu and while playing. Thanks to Finoderi and Klim for the reports.
- **Two short stutters of our own are gone.** The game stopped for up to a tenth of a second about every 3,600 frames, and for up to 0.8 seconds when a text size appeared for the first time.
- **No more uneven motion without a frame limit.** In borderless mode with the frame rate limit off, the picture stuttered when the graphics card was the limit. In one Broken World scene at 4K the frame rate went from 160 to 198.

## Faster

We measured the same scenes on two PCs and removed what slowed both down. On an RTX 4070 PC without a frame limit, the typical gain over beta 1 was 14% with anti-aliasing and contact shadows off, and 13% with the default image settings at 4K. It ranged from nothing to 31%, depending on the scene. With the default frame limit you notice it where the game used to fall below your screen's refresh rate.

- **A line of text is drawn at once** instead of letter by letter. With 60 item names on the ground that gave 20% more frames per second. The switch is **Draw text a line at a time**.
- **Faster character animation** and **Faster character lighting** are now on by default. The results are identical to the game's own. If your settings file still has the old default for them, it is changed once.

All three switches are under **Options → Revival → Performance**.

## Please test

Reports are most useful from Linux and Steam Deck, with the Steam or Discord overlay, on Intel graphics, with a translated game and from long games over the internet. If something looks wrong or the game freezes, please mention whether **Skip the graphics device lock** was on, and send us `scripts\logs\DS2Revival.log` from the game folder.

**Still in this build from beta 1:** the graphics device lock is skipped by default, light beams on valuable items, damage per second on weapons, the full-height loading screen, the sword pointer, a pause during conversations, running in the background, the Community Server button, number boxes in the settings, and bars and names at your characters with a larger interface. See the [v1.6.3-beta1 page]({repo_url}/releases/tag/v1.6.3-beta1).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
