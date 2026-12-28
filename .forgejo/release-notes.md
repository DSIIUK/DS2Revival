# DS2 Revival {tag} · Much faster, clearer water, loot beams and damage per second

This page lists what changed since [v1.6.2]({repo_url}/releases/tag/v1.6.2).

**Multiplayer does not need OpenSpy**, whose public servers shut down in December 2026. DS2 Revival runs on its own free server and relay, so its multiplayer works as before.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork has a new picture for Broken World's menus.** If you use the artwork, download it again: extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## The game starts three times as fast

On our test PC the main menu of Dungeon Siege II is there after 3 seconds instead of 10, and Broken World's after 5 seconds instead of 16. The game used to compile all of its scripts at every start, including those of every spell effect. The compiled scripts are now kept in `scripts\cache` (about 20 MB for both games, 50 MB on Linux). The mod also reads the game's files in larger pieces, and Broken World's main menu no longer stands still for a few seconds after it has opened. Compiled shaders are kept in the same place, which also saves a moment each time you load a game.

A changed script or mod is noticed, and you can delete `scripts\cache` at any time. To go back to the game's own start, turn off **Options → Revival → Performance → Faster game start**. We measured this on one Windows PC with a fast drive, and not right after switching the PC on. It also passed a short test in both games on Linux with DXVK.

## Teleports take two to three seconds instead of ten

A town portal or teleporter used to take exactly ten seconds on every PC, and often textures and objects still appeared in front of you afterwards. Now you arrive as soon as the new area is loaded, and nothing is left to appear. We measured 2.0 to 3.2 seconds on one Windows PC with a fast drive. If loading takes longer on yours, the teleport waits, up to the game's ten seconds. On a slower Linux machine the first trip took 3.6 seconds instead of 10.5.

This works in single player and in multiplayer: for the host, and for everyone who joins with this version when the host has it, too. In our tests with two games on one PC, joining players arrived after 2.2 to 3.8 seconds, and the host's picture stayed as smooth as with the ten seconds. With a slow connection simulated between the two games (up to 0.4 seconds there and back, 3% of the packets lost) it was 2.3 to 3.9 seconds. We have not tested it over the real internet yet. If one side plays without it, the joining player's trips take the game's ten seconds as before. To go back, turn off **Options → Revival → Performance → Fast teleports**.

## Faster by default

The game draws more frames per second when your processor is the limit, without any setup. We compared it with v1.6.2 on one test PC with anti-aliasing and contact shadows off: about 20% more in Broken World, and 9 to 47% more in Dungeon Siege II, depending on the scene. With a frame rate limit you notice it as fewer drops.

- **Contact shadows cost the graphics card much less.** The gain is largest on NVIDIA cards. On an RTX 4070 at 4K, with the default settings and no frame limit, the test scenes went from about 145 to more than 350 frames per second. v1.6.2 announced a faster method for NVIDIA cards, but it never worked in the default window mode. Now it does. With DXVK the same card draws about three times as many frames as before. Other cards gain less.
- **Skip the graphics device lock.** The game takes a lock around every graphics call, and this removes it. Both games ran for up to 23 minutes at a time with it, without a crash or a wrong texture, on one AMD and one NVIDIA card in Windows. It also passed a short test in both games on Linux with DXVK. A player with it and one without can play together.
- **Draw text a line at a time.** The game draws every letter on its own. With 60 item names on the ground this gave 20% more frames per second.
- **Faster character animation** and **Faster character lighting.** The results are identical to the game's own.
- **Faster ground in Broken World.** Many areas have ground that shines, and the game spent much time on saving and restoring graphics settings around every piece of it. In those areas this saves 4 to 9% of the processor's work per frame, with the same picture.

If your settings file still has the old default for these, it is changed once. All of them are under **Options → Revival → Performance**. If textures look wrong or the game freezes, turn off **Skip the graphics device lock**, restart, and please tell us.

## New options, off by default

All of these are under **Options → Revival** and work without a restart, in both games.

- **Second thread for drawing** (Performance). The game makes all of its graphics calls on one processor core. With this setting a second core makes them. When your processor is the limit, a frame took 13 to 21% less time in our tests, on one AMD and one NVIDIA card in Windows. When the graphics card or the frame rate limit is the limit, it gains nothing. It needs a borderless or normal window, Windows' own Direct3D 9 and at least 4 logical processor cores; the settings page says so if it cannot work. The preset **Best performance** leaves it off. We have not tested it on Intel graphics.
- **Cleaner shadows** (Image quality). The game smears the shadows of characters and objects. With this setting they are crisp, with smooth edges. It applies the next time you load a game. The presets **Recommended** and **HD UI** switch it on. We tested it on one AMD card in Windows; if the frame rate drops, turn it off.
- **Light beams on valuable items** (Interface). A column of light stands on items on the ground: gold for unique, green for set and pale yellow for rare. Choose **Unique and set** or **Rare, set, unique**.
- **Damage per second on weapons** (Interface). Adds a line to weapon tooltips: the damage divided by the weapon's attack time. Use it to compare weapons of the same kind.
- **Loading screen size** (Interface). Enlarges the loading picture to the full height of your screen. Beside it you can have the wall of the picture itself, black or a dark blur.
- **Sword mouse pointer** (Interface). A pointer in the style of Dungeon Siege 1.
- **Pause during conversations** (Game fixes). In single player, the game waits while the reply choices are open. Multiplayer is never paused.
- **Keep running in background** (Window). The game continues when you switch to another window, instead of stopping.
- **Community Server button** (Multiplayer). The button that says GameSpy says Community Server. It always led to the revived server.

## The settings page

- **Changes apply at once.** You see what a setting does while the menu is open. **OK** keeps it, **Cancel** puts back what you had. The few settings that need a restart say so.
- **Presets keep your settings safe.** Before a preset replaces them, your settings are saved as the first free one of your own three presets, and the button becomes **Undo** until you close the menu.
- **All categories in one list.** Press the name of the category to see them all. The arrows still go one by one.
- **The menu opens where you left it**, until you close the game.
- **Default** now says what it stands for, for example **Default: 1**.

## Better picture

- **Broken World's menus on wide screens** (optional HD artwork). The pictures beside the menu did not match the hall in the middle. They now continue it without a visible seam.
- **Loading screens on wide screens.** With the wide menus, the wall behind the picture now goes on to both sides. The painting with the dragons, which did not match it, is gone from the HD pack.
- **Clearer water and ice** (on by default). What you see below the surface is drawn at twice the width and height, so stones and plants under water look sharper. Waves and colours stay the same. To go back, set **Water and ice detail** under **Options → Revival → Image quality** to **The game's own**.
- **Smooth leaves, grass, fur and cloth** (on by default). Anti-aliasing used to smooth the edges of models only. Leaves and grass are pictures with holes, and the edges of these holes stayed hard. They are smooth now, and thin twigs no longer break up into dots. It cost no frame rate in our tests. It needs one of the MSAA settings, which are the default. To go back, turn off **Smooth leaves and grass** under **Options → Revival → Image quality**.
- **Supersampling is more than twice as fast.** With `AntiAliasing=ssaa4` and contact shadows, two test scenes at 4K on an RTX 4070 went from 143 to 294 and from 120 to 305 frames per second.
- **Contact shadows no longer show through smoke, spells and names.** This works with every anti-aliasing setting.
- **Contact shadows without rings.** Characters and barrels stood in faint circles of shadow. The shadow is even now.

## Fixed

- **A freeze of about five seconds.** The game could stand still when it stopped its loading thread, because both waited for each other. We found this in the original game's code and could repeat it with a test.
- **Broken World: the host's camera at the start.** The host of a new multiplayer game sometimes began with the camera about 3 m behind the hero. It starts at the normal distance now.
- **Safer loading thread.** The game loads textures and objects in the background and guards its lists with a lock that has a very small gap. The mod closes it. We found this in the game's code and do not know whether it caused any crash that a player reported.
- **Health and mana bars at your characters.** With an interface size above 1.0, the bars you switch on with U were drawn to the lower right of the characters. The names of party members and followers were off in the same way. They are in the right place now, in both games. Thanks to Klim for the report.
- **The loading screen keeps its size.** At the end of a multiplayer load it could jump small into the top left corner. On 4:3 screens with the wide menus it was small all the time, and with a resolution below your screen's it stayed black.
- **Sliders keep what you set.** In Options > Revival a number slider went back to its default when you dragged its handle and let go, in every version since v1.6.0-beta3. A double-click still resets a slider, now on the bar too.
- **No flicker behind the Steam overlay.** In borderless mode the game could flicker while the overlay was open, because some frames were darkened twice.
- **Two short stutters of our own are gone.** The game stopped for up to a tenth of a second about every 3,600 frames, and for up to 0.8 seconds when a text size appeared for the first time.
- **No more uneven motion without a frame limit.** In borderless mode with the frame rate limit off, the picture stuttered when the graphics card was the limit. In one Broken World scene at 4K the frame rate went from 160 to 198.
- **No hidden limit at the screen's refresh rate.** With the frame rate limit off, or set above the refresh rate, some graphics cards still held the game at the refresh rate in borderless mode. The frame rate limit also changes at once now, even with `maxfps=` in the launch options.
- **Inventory pages keep every item.** If you use more than one inventory page (off by default), a page change made items disappear that the game never writes into a save, such as Drevin's own resurrect spell. They came back with the next load. They stay now.

## Improved

- **New preset: HD UI.** Under **Options → Revival → Presets**, one press turns on the HD portraits, menus and text, the cleaner shadows and smooth edges. The world keeps the game's own textures and models. If the HD pack is missing, the page shows how to install it.
- **Type a number in the settings.** Every number setting has a box beside its slider, and the sliders have finer steps.
- **An item on the cursor stays in your hand** when you change the inventory page. You can carry items from one page to another, also for companions.
- **Better crash reports.** When the game stops with an error, the DS2 Revival log now says what went wrong and where. We saw one crash in the Broken World multiplayer lobby and could not make it happen again. If it happens to you, please send us `scripts\logs\DS2Revival.log` from the game folder.

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
