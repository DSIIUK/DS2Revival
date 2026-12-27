# DS2 Revival {tag} · Contact shadows that cost far less, above all on NVIDIA cards

This is a test build, and this page lists what changed since [v1.6.3-beta5]({repo_url}/releases/tag/v1.6.3-beta5). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork is the same as in v1.6.2 and the earlier 1.6.3 test builds.** If you already have it, there is nothing to download again. Otherwise extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Faster

We measured these in one scene per game on an RTX 4070 at 4K, with the default settings and no frame limit, and compared them with beta 5. With a frame limit, the graphics card simply has less to do.

- **NVIDIA cards: more than twice the frame rate where the graphics card is the limit.** Dungeon Siege II went from about 150 to 350 frames per second, and Broken World from about 140 to 385. To know where the contact shadows belong, the mod drew the whole world a second time. v1.6.2 announced a faster method for NVIDIA cards, but it never worked in the default window mode. That was our mistake, and it works now.
- **NVIDIA cards with DXVK** no longer draw the world twice either. Both games now draw more than 300 frames per second, about three times as many as before. The mod tests the new method on your card first and keeps the old one if the test fails.
- **Contact shadows are cheaper on every card.** The calculation itself takes about a third less time on our AMD card (RX 7900 XTX, 3440x1440). The effect on the frame rate is much smaller there, because AMD cards never drew the world twice.

## Better picture

- **Contact shadows without rings.** Characters and barrels stood in faint circles of shadow. The shadow is even now, and just as strong as before.

## Please test

We ran both games on an RTX 4070 through several regions and back to the main menu, and Dungeon Siege II also with DXVK. We also played both games in multiplayer between two copies on one PC, and tried both briefly on Linux with an AMD card. Dungeon Siege II ran on Intel graphics for the first time, but only with DXVK in Windows. Reports help most from **Intel graphics without DXVK** and from **Linux with an NVIDIA card**, because we have tested neither. If shadows look wrong or flicker, please send a screenshot, tell us which graphics card you have, and send us `scripts\logs\DS2Revival.log` from the game folder. Until then you can turn off **Options → Revival → Image quality → Contact shadows**.

**Still in this build from the earlier test builds:** clearer water and ice, no contact shadows over smoke, a shorter start and two fixes for beta 4 ([v1.6.3-beta5]({repo_url}/releases/tag/v1.6.3-beta5)). The game starts three times as fast, optional cleaner shadows, the preset HD UI and steady motion on PCs that have been on for days ([v1.6.3-beta4]({repo_url}/releases/tag/v1.6.3-beta4)). Faster ground in Broken World and inventory pages that keep every item ([v1.6.3-beta3]({repo_url}/releases/tag/v1.6.3-beta3)). The fix for the crash on the Camera page of the settings, text drawn a line at a time, faster character animation and lighting, and smooth motion without a frame limit ([v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2)). The graphics device lock is skipped by default, and there are light beams on valuable items, damage per second on weapons, the full-height loading screen and more ([v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
