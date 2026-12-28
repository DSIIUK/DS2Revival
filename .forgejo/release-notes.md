# DS2 Revival {tag} · Sliders keep your settings, and calmer loading screens

This is a test build, and this page lists what changed since [v1.6.3-beta8]({repo_url}/releases/tag/v1.6.3-beta8). To go back to the last full release, turn off **Skip the graphics device lock** under **Options → Revival → Performance**, then extract [v1.6.2]({repo_url}/releases/tag/v1.6.2) over it.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork** has no new pictures. If you have it from beta 8, you do not need to download it again. If you want to add it, extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Sliders keep what you set

If you dragged the handle of a number slider under **Options → Revival** and let go, the setting jumped back to its default. The page took one press on the handle for a double-click, which is meant to reset a slider. This has been in every version since v1.6.0-beta3, v1.6.2 included. Dragging now keeps your value.

A double-click still resets a slider, and it now works on the bar as well as on the handle. **If a setting never seemed to stick, please set it again.**

## Loading screens

- **The wall goes on to both sides.** With the wide menus, the loading picture used to sit between two painted dragons that did not match it. The wall in the picture now continues across the whole screen, made from the game's own stones while the game runs.
- **The same without the wide menus** (off by default). Choose **wall** for **Options → Revival → Interface → Loading screen size**.
- **It keeps its size.** At the end of a multiplayer load the picture could jump small into the top left corner for a moment. On 4:3 screens with the wide menus it was small the whole time.
- **It is no longer black** when **Resolution** is set below your screen's own.
- **No flash at the start.** Between the menu and the loading picture there could be a few black or wrong frames.

## Fixed

- **No flicker behind the Steam overlay.** In borderless mode the game could flicker while the overlay was open, because some frames got the overlay's dark layer twice. Other overlays that work the same way are covered, too.

## Please test

We tested both games on Windows, on an AMD and an NVIDIA card, in single player and as the host of a multiplayer game. On Linux with DXVK both games load, and we checked the new loading picture in Dungeon Siege II only. We have not tested exclusive fullscreen, or the loading screen of a player who joins a game that is already running. Reports help most about **settings that do not stay as you set them** and about **loading screens** that look wrong. Please tell us your screen's resolution, and send us `scripts\logs\DS2Revival.log` from the game folder.

**Still in this build from the earlier test builds:** teleports in two to three seconds, settings that apply at once, smooth leaves and grass, and no hidden frame rate limit ([v1.6.3-beta8]({repo_url}/releases/tag/v1.6.3-beta8)). Contact shadows that stay behind smoke with every anti-aliasing setting ([v1.6.3-beta7]({repo_url}/releases/tag/v1.6.3-beta7)). Contact shadows that cost far less, above all on NVIDIA cards, and no longer form rings ([v1.6.3-beta6]({repo_url}/releases/tag/v1.6.3-beta6)). Clearer water and ice, no contact shadows over smoke with the default anti-aliasing, a shorter start and two fixes for beta 4 ([v1.6.3-beta5]({repo_url}/releases/tag/v1.6.3-beta5)). The game starts three times as fast, optional cleaner shadows, the preset HD UI and steady motion on PCs that have been on for days ([v1.6.3-beta4]({repo_url}/releases/tag/v1.6.3-beta4)). Faster ground in Broken World and inventory pages that keep every item ([v1.6.3-beta3]({repo_url}/releases/tag/v1.6.3-beta3)). The fix for the crash on the Camera page of the settings, text drawn a line at a time, faster character animation and lighting, and smooth motion without a frame limit ([v1.6.3-beta2]({repo_url}/releases/tag/v1.6.3-beta2)). The graphics device lock is skipped by default, and there are light beams on valuable items, damage per second on weapons, the full-height loading screen and more ([v1.6.3-beta1]({repo_url}/releases/tag/v1.6.3-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
