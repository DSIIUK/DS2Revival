# DS2 Revival {tag} · HD portraits, presets and settings without restarts

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**For the HD artwork,** also extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. It is optional.

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## What changed since 1.6.1

### HD artwork

- **HD portraits**, on by default when the interface is scaled up. Hero portraits are now rendered at 256×256 instead of 64×64. With DS2Revival-HD.zip, every companion and pet in both games also has a portrait at that size. All 31 are made new and were checked against the originals, so that every head sits, turns and looks the same way. Without that download, the plugin enlarges the game's own 64-pixel pictures more cleanly, which adds no new detail.
- **Painted side panels for wide screens**, also in DS2Revival-HD.zip. They fill the sides of the loading screens in both games and of the Broken World main menu. In borderless mode they are on as soon as the pack is installed, and the menus then use the full width of the screen. To go back to the 4:3 menus, turn off **HD menu panels** under **Options → Revival → HD features**.
- **One switch for everything HD.** **All HD features** on the same page: **Off** turns every HD feature off, **On** turns every one on, and **My choices** (the default) leaves it to the single switches below it. **HD portraits** switches all heroes, companions and pets together.
- **The game tells you when the HD pack is missing.** If you turn on an HD feature that needs DS2Revival-HD.zip and it is not installed, the settings page explains how to install it, with buttons for the download page and the game folder. It also notices a ZIP that is not extracted yet, a pack in the wrong folder and an older pack.
- **Optional 3D portraits.** Companion and pet portraits can also be drawn from their 3D models, seen from the same angle as the game's own pictures. Turn on **3D companion and pet portraits** under **HD features**.
- **Better support for HD glTF mods.** Models can keep larger textures and bring their own lighting maps (**HD material lighting**, on by default, only affects mods that supply them). Very detailed models no longer lose sections in Dungeon Siege II.

### Settings

- **Settings apply at once.** Most switches under **Options → Revival** no longer need a restart. The few that still do say so on the page. They are mostly the switches that load or unload a whole plugin or a mod.
- **Presets.** The new first category sets everything in one go: **Recommended**, **Just multiplayer**, **Just the Bestiary**, **Just the fixes**, **Original look** and **Best performance**. You can also save and load three presets of your own.

### Fixes

- **A rare multiplayer crash.** The game could crash when you joined or hosted an internet game, just as the staging area opened. The original game uses the staging screens before they are loaded if the server answers unusually early. DS2 Revival now loads them first.
- **The portrait of a player who joins you.** With multisampling on (the default), the host could see a scrap of the loading screen where the other player's face belongs. That is fixed in both games.
- **Black behind the portraits again.** In the base game, hero portraits could stand on dark red when the menus were drawn at your screen's resolution, as they are with the HD pack.
- **Contact shadows cost far less on NVIDIA cards.** With the default image settings at 4K on an RTX 4070, our three test scenes run at about 245 to 350 frames per second, compared with 155 to 185 the old way. AMD cards already had the faster way.
- **Contact shadows are cleaner.** The top edge of the screen no longer darkens when the camera is close, the grain on dark surfaces is gone, and thin things such as poles no longer get dashed outlines. A tree that the game fades out in front of your hero no longer leaves the shadows of its leaves on the ground. The strength is unchanged.
- **Companions no longer miss quest skill points.** Seven quests in the Dungeon Siege II campaign only paid the companions who were with you at the time. Companions who join later or return from the Inn now get those points too. Thanks to Klim for the report.
- **Multiplayer versions are clearer.** The game list marks hosts that run another edition. In Dungeon Siege II, the message for a game that does not match yours now names the host's version.
- **The news banner** disappears once the update it announces is installed, and only ever shows on the main menu, where a click removes it. Your game compares the versions itself and does not send yours.
- **Photo Mode:** terrain no longer disappears when you turn the free camera.

### New options, off by default

- **Four experimental performance switches** under **Options → Revival → Performance**. They only help when the processor limits your frame rate. In that case all four together gave about 14 to 22% more frames per second on our two test PCs, most of it from the last one. At 4K with the default image settings on an RTX 4070 they gave about 33% more in one of three test scenes. In the other two the graphics card was the limit and they made no difference. Only the last one needs a restart.
  - **Faster character animation** and **Faster character lighting** use newer processor instructions for work the game does for every visible character. The lighting switch needs AVX2.
  - **Skip repeated graphics calls** drops calls that set what is already set.
  - **Skip the graphics device lock** removes a lock the game takes around every graphics call. Turn this one off first if textures look wrong or the game freezes.
- **Two image options** under **Options → Revival → Image quality**. **Contact shadows** can be set to **On + world light**, which adds directional light and sky colour (`SSAO=lit`). **Anti-aliasing** can be set to **4x supersampling**. It draws the world at double width and height (`AntiAliasing=ssaa4`) and needs a strong graphics card.

### Removed

- **The RTX Remix profile** is no longer part of the mod.

## What HD means here

The goal is the game you remember, one to one in look and feel, only sharper.

- **Regenerated, not upscaled.** The artwork in DS2Revival-HD.zip is made new at a higher resolution with AI image tools. It is not the old files run through an upscaler. The aim is to match the original picture as exactly as possible, 1:1: the same pose, camera angle, shapes and colours, with more detail.
- **Curated.** The original game is the reference. Each piece is picked by hand and checked in the game, and anything that changes the character of the original stays out.
- **Piece by piece.** This is not a full HD remake. So far the pack has the companion and pet portraits and the side panels for the loading screens and the Broken World menu hall. The panels fill the space beside the original 4:3 picture, which stays as it was.

The main download alone does not meet that goal for companion and pet portraits, because it can only enlarge the original pictures.

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
