# DS2 Revival {tag} · Missing shadows in Broken World on AMD graphics cards

This is a test build, and this page lists what changed since [v1.6.4-beta1]({repo_url}/releases/tag/v1.6.4-beta1). To go back to the last full release, extract [v1.6.3]({repo_url}/releases/tag/v1.6.3) over it. Before you do that in Dungeon Siege II, read the warning at **Places in the Inn** on the [page of beta 1]({repo_url}/releases/tag/v1.6.4-beta1). Please report problems.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork** has no new pictures. If you have it from beta 1, you do not need to download it again. If you want to add it, or if yours is from v1.6.3 and you want the dragons on the loading screen, extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder.

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Fixed: characters without a shadow

In Broken World on an AMD graphics card, many characters had no shadow, or only a part of one. Fighters in shiny armour had one, while archers, mages and many people in town did not.

This is a bug of the original game. When it draws a shadow, it asks for a second picture that only shiny armour has. AMD's driver answers "nothing here" for everything else, and so cloth, faces and many weapons were left out. Now every part of a character is in its shadow. Dungeon Siege II does not have this bug, and nothing changes there. Thanks to Artyom for the report.

- **It is on by default.** To compare, switch **Options → Revival → Game fixes → Missing shadows** while you play.
- **The game decides who has a shadow.** If you want one for everybody and not only for your party, set **Options → Video → Shadows** to **All Complex**.
- **We tested it on an AMD card.** We have not tried it on NVIDIA and Intel cards or on Linux. If a shadow is missing or looks wrong there, please tell us which graphics card you have.

Still in this build from the earlier test build: more places in the Inn, auto-engage, dragons on the loading screen, a search box for the settings and four game bugs ([v1.6.4-beta1]({repo_url}/releases/tag/v1.6.4-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
