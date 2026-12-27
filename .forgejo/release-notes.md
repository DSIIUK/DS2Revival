# DS2 Revival {tag} · Contact shadows stay behind smoke with every anti-aliasing setting

This is a test build, and this page lists what changed since [v1.6.3-beta6]({repo_url}/releases/tag/v1.6.3-beta6). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork is the same as in v1.6.2 and the earlier 1.6.3 test builds.** If you already have it, there is nothing to download again. Otherwise extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Fixed

- **Contact shadows no longer show through smoke, spells and names when anti-aliasing is off or set to SMAA.** The default setting has had this fix since beta 5. If you play with `AntiAliasing=off` or `smaa`, the dark edges in corners still showed through everything in front of them. In the same two modes, trees that fade out in front of your character no longer leave the shadows of their leaves on the ground.
- **DXVK on NVIDIA cards keeps its speed after you change a setting.** In beta 6, changing anti-aliasing, contact shadows or the resolution during the game brought back the slower method until the next start. The picture was right, but the frame rate fell back to that of beta 5.

If you play with the default anti-aliasing and without DXVK, nothing changes for you in this build.

## Please test

We compared pictures with and without smoke in both games, on an AMD and an NVIDIA card, and also with DXVK on the NVIDIA card. We changed settings and the resolution during the game, and played both games in multiplayer between two copies on one PC. Reports help most from **Intel graphics without DXVK** and from **Linux with an NVIDIA card**, because we have tested neither. If shadows look wrong or flicker, please send a screenshot, tell us which graphics card you have, and send us `scripts\logs\DS2Revival.log` from the game folder. Until then you can turn off **Options → Revival → Image quality → Contact shadows**.

**Still in this build from the earlier test builds:** contact shadows that cost far less, above all on NVIDIA cards, and no longer form rings ([v1.6.3-beta6]({repo_url}/releases/tag/v1.6.3-beta6)). Clearer water and ice, no contact shadows over smoke with the default anti-aliasing, a shorter start and two fixes for beta 4 ([v1.6.3-beta5]({repo_url}/releases/tag/v1.6.3-beta5)). The game starts three times as fast, optional cleaner shadows, the preset HD UI and steady motion on PCs that have been on for days ([v1.6.3-beta4]({repo_url}/releases/tag/v1.6.3-beta4)). Faster ground in Broken World and inventory pages that keep every item ([v1.6.3-beta3]({repo_url}/releases/tag/v1.6.3-beta3)). The fix for the crash on the Camera page of the settings, text drawn a line at a time, faster character animation and lighting, and smooth motion without a frame limit ([v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2)). The graphics device lock is skipped by default, and there are light beams on valuable items, damage per second on weapons, the full-height loading screen and more ([v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
