# DS2 Revival {tag} · Regenerated portraits and settings without restarts

This is a test build, and this page lists only what changed since [v1.6.2-beta1]({repo_url}/releases/tag/v1.6.2-beta1). Please report problems, and mention which of the experimental switches you had on.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

For the new portraits and the painted panels, also extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder.

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## What changed since beta 1

- **Regenerated companion and pet portraits**, in the optional DS2Revival-HD.zip. All 31 pictures, 19 for Dungeon Siege II and 12 for Broken World, are made new at 256×256 and were checked against the originals, so that every head sits, turns and looks the same way. They appear when the interface is scaled up, without changing a setting. Without this download, the plugin enlarges the game's own 64-pixel pictures, which adds no new detail.
- **The optional 3D portraits** now use the same camera angle as the game's own pictures. In beta 1, some companions such as Drevin looked straight at you. Turn them on with **3D companion and pet portraits** under **Options → Revival → HD features**.
- **One switch for everything HD.** The new category **Options → Revival → HD features** has **All HD features**: **Off** turns every HD feature off, **On** turns every one on, and **My choices** (the default) leaves it to the single switches below it. **HD portraits** switches all heroes, companions and pets together. **HD menu panels** replaces the three settings that the painted side panels needed before. All of them work while you play.
- **The painted side panels are now on when DS2Revival-HD.zip is installed**, in borderless mode. They fill the sides of the loading screens in both games and of the Broken World main menu, and the menus then use the full width of the screen. To go back to the 4:3 menus, turn off **HD menu panels**.
- **The game tells you when the HD pack is missing.** If you turn on an HD feature that needs DS2Revival-HD.zip and it is not installed, the settings page explains how to install it, with buttons for the download page and the game folder. It also notices a ZIP that is not extracted yet, a pack in the wrong folder and an older pack.
- **Settings apply at once.** Most switches under **Options → Revival** no longer need a restart. The few that still do say so on the page. They are mostly the switches that load or unload a whole plugin or a mod.
- **Settings presets.** The new first category, **Presets**, sets everything in one go: **Recommended**, **Just multiplayer**, **Just the Bestiary**, **Just the fixes**, **Original look** and **Best performance**. You can also save and load three presets of your own.
- **A rare multiplayer crash is fixed.** The game could crash when you joined or hosted an internet game, just as the staging area opened. The original game uses the staging screens before they are loaded if the server answers unusually early. DS2 Revival now loads them first.
- **The news check no longer sends your DS2 Revival version**, as it did in beta 1. Your game compares the versions itself. The news banner only shows on the main menu, where a click removes it.

**Still in this build from beta 1:** the four experimental performance switches, quest skill points for companions who join later, hero portraits at 256×256, the painted side panels for wide screens, better support for HD glTF mods, the new image options, the clearer multiplayer version messages and the Photo Mode terrain fix. The [beta 1 page]({repo_url}/releases/tag/v1.6.2-beta1) describes them.

## What HD means here

The goal is the game you remember, one to one in look and feel, only sharper.

- **Regenerated, not upscaled.** The artwork in DS2Revival-HD.zip is made new at a higher resolution with AI image tools. It is not the old files run through an upscaler. The aim is to match the original picture as exactly as possible, 1:1: the same pose, camera angle, shapes and colours, with more detail.
- **Curated.** The original game is the reference. Each piece is picked by hand and checked in the game, and anything that changes the character of the original stays out.
- **Piece by piece.** This is not a full HD remake. So far the pack has the companion and pet portraits and the side panels for the loading screens and the Broken World menu hall. The panels fill the space beside the original 4:3 picture, which stays as it was.

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
