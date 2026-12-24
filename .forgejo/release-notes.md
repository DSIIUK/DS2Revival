# DS2 Revival {tag} · Performance and HD mod support

This is a beta. Please report problems, and mention which of the experimental switches you had on.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## What changed

- **Four experimental performance switches**, all off by default, under **Options → Revival → Performance**. They only help when the processor limits your frame rate. In that case all four together gave about 14 to 22% more frames per second on our two test PCs, most of it from the last one. At 4K with the default image settings on an RTX 4070 they made no difference, because the graphics card was the limit. Restart after changing them.
  - **Faster character animation** and **Faster character lighting** use newer processor instructions for work the game does for every visible character. The lighting switch needs AVX2.
  - **Skip repeated graphics calls** drops calls that set what is already set.
  - **Skip the graphics device lock** removes a lock the game takes around every graphics call. Turn this one off first if textures look wrong or the game freezes.
- **Companions no longer miss quest skill points.** Seven quests in the Dungeon Siege II campaign only paid the companions who were with you at the time. Companions who join later or return from the Inn now get those points too. Thanks to Klim for the report.
- **HD portraits.** Hero, companion and pet portraits in the party interface are now sharp when the interface is scaled up, instead of enlarged 64-pixel pictures. This is on by default.
- **Optional 3D portraits.** Companion and pet portraits can also be drawn from their 3D models. Turn on **3D companion and pet portraits** under **Options → Revival → Interface** and restart.
- **Optional HD artwork.** [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) is a separate download with painted side panels for the loading screens of both games and for the Broken World main menu on wide screens. Extract it beside `DungeonSiege2.exe` after the main ZIP. Then turn on **Wide menus** and **Native menu resolution**, set **Menu backdrop** to **Painted wings** under **Options → Revival → Menus**, and restart. It needs borderless mode.
- **Better support for HD glTF mods.** Models can keep larger textures and bring their own lighting maps (**HD material lighting**, on by default, only affects mods that supply them). Very detailed models no longer lose sections in Dungeon Siege II.
- **New image options, both off by default,** under **Options → Revival → Image quality**. **Contact shadows** can now be set to **On + world light**, which adds directional light and sky colour (`SSAO=lit`). **Anti-aliasing** can be set to **4x supersampling**. It draws the world at double width and height (`AntiAliasing=ssaa4`) and needs a strong graphics card.
- **Multiplayer:** the game list shows which edition a host is running, and the message for a game that does not match yours names the host's version.
- **The news banner** disappears once the update it announces is installed, and no longer stays behind the portraits in game. To do this, the version check now sends your installed DS2 Revival version.
- **Photo Mode:** terrain no longer disappears when you turn the free camera.
- **The RTX Remix profile has been removed** from the mod.

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
