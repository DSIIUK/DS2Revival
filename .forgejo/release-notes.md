# DS2 Revival {tag} · Companions join in, and no arrows through walls when you click fast

This is a test build, and this page lists what changed since [v1.6.4]({repo_url}/releases/tag/v1.6.4). To go back, extract v1.6.4 over it. Please report problems.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork** has no new pictures. If you have it from v1.6.4, you do not need to download it again. If you want to add it, extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder.

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Fixed: companions stood still with "Attack by itself"

With **Attack by itself** on and the party order **Mirror**, only the character you control attacked. Your companions waited for a click. Now they attack the same enemy, as they do when you click on it. When you walk away from a fight, nobody is sent back into it, and a companion that holds a healing spell is left alone.

With the other party orders nothing changes: in **Rampage** your companions choose their own enemies, in **Defend** they protect the party, and with **Wait** they stay where they are. The setting is under **Options → Revival → Combat** and is off by default. Thanks to Klim for the report.

## Fixed: a shot through a wall when you click fast

With **No shooting through walls** on, a character could still shoot through a wall now and then if you clicked on the enemy very quickly. Each click started a new attack, and the check for the wall came a moment too late. Now every new attack is checked before the shot can leave, and clicking again does not interrupt the way to a clear spot. The setting is under **Options → Revival → Combat** and is off by default. Thanks to Artyom for testing it so carefully.

## Multiplayer: one realm for everybody

The server used to list nine portals, which split up the few people who play. Now there is one, **DS2Revival**, for both the Internet and the GameSpy mode. This is already live and works with every version of DS2 Revival: you do not need this build for it.

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
