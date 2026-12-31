# DS2 Revival {tag} · An online world (early test), a mod manager in the game, one click between both games, walking with W, A, S and D, a camera behind your hero, and parties of up to twelve

This is a test build. The first list is what changed since [v1.6.5-beta2]({repo_url}/releases/tag/v1.6.5-beta2); after it comes everything that is new in 1.6.5 so far. To go back, extract [v1.6.4]({repo_url}/releases/tag/v1.6.4) over it. Please report problems.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork** has no new pictures. If you have it from v1.6.4, you do not need to download it again. If you want to add it, extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder.

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Changed since beta 2

- **New features now say (Beta)** in the game, so you know what is still being tested. More about it below.
- **Walking with W, A, S and D goes straight.** The hero no longer sways from side to side, stops at once when you let go, and walks round rocks and trees instead of through their edges. On uneven ground the hero could run on for five metres; in 40 test stops in each game it was 8 cm in the middle, and 63 cm at most.
- **Attacking with the camera behind your hero works as in World of Warcraft.** A right click on an enemy starts the attack: its outline blinks, you walk, and your hero strikes whenever the enemy is close enough. A left click on the ground ends it.
- **No extra swings.** Turning or walking in the middle of a swing and clicking again could make the hero hit faster than their weapon allows.
- **The view no longer turns by itself** when the pointer touches the left or right edge of the screen with the camera behind your hero.
- **Tab** also chooses an enemy who has somebody else standing in front of them.
- **Different map files:** when a player joins with another version of a map, the message now names the files that differ. The host needs this version for that, and it does not work in LAN games.
- **Dungeon Siege 2 Legendary Mod:** quest chests open again, and a player who joins no longer crashes at Gom. There is nothing to switch on. More under Fixed.
- **Making an account:** the game now asks you to use a random password that you use nowhere else. GameSpy's sign-in is from 2005 and not secure, and our server has to store the password in a form that can be read. **If your account already has a password that you use elsewhere, change it there.**
- **The MMO says what it is:** at your first visit, a box tells you that it is a brand new experiment, made for fun, and where to send your feedback.
- **Ilvane the Herald** stands beside the teleporter in Eirulan in the MMO and tells you who is online, and whether something is going on.
- **The MMO knows what your character has already done.** The first time a character comes in, teleporters and gates are open as far as its story has got, and companions you have already hired no longer stand in the town a second time.
- **The MMO runs at the same speed for everybody:** no pause, no speed keys and no cheat words, as in any multiplayer game.
- **Many players in one place** cost the MMO much less than before.
- **A chat line that starts with +** could end Broken World. That was our own mistake.

## Beta features: please try them, and tell us

The new features in this list are still being tested, and they can go wrong. In the game their names end in **(Beta)**, and **Options → Revival → Beta features** has all of their settings on one page. If one of them bothers you, switch it off there. We would like to hear how it goes, good or bad: [dsii.uk/beta](https://dsii.uk/beta) says what we want to know and where to write.

<!-- beta features: written by tools/beta.py -->
| Beta feature | Where | At first |
|---|---|---|
| The online world (MMO) | Multiplayer → MMO | on |
| Your mods, in the game | Options → Revival → Mods | on |
| Hero editor | Options → Revival → Menus → Developer tools, then Options → Revival → Hero editor | off |
| Walking with W, A, S and D | Options → Revival → Movement | off |
| A camera behind your hero | Options → Revival → Movement | off |
| Parties of up to twelve | Options → Revival → Saves and items | off |
| Companions who help each other | Options → Revival → Combat | off |
| More spells that cast by themselves, and your own limits for buffs and curses | Options → Revival → Combat | off |
| A second thread for drawing | Options → Revival → Performance | off |
<!-- end of beta features -->

## New: your mods, in the game

**Options → Revival → Mods** lists the mods in your `Mods` folder. Switch them on and off, change their order, and see which ones replace the same files and which ones change the rules of the game. Pictures, models and sounds change the next time you load your hero; for everything else the page offers a restart. If a mod keeps the game from working, hold **Ctrl** while the game starts, and it starts without mods.

## New: choose which game starts

If you have Broken World, **Options → Revival → Broken World** now asks which game should start, and has a button that closes this game and opens the other one. Holding **Shift** at the start opens the other one, too.

## New: a hero editor, for trying things out

Turn on **Options → Revival → Menus → Developer tools**, load a hero in single player, and open **Options → Revival → Hero editor**. It changes gold, level, skill points, skills and attributes of your hero and companions, and adds any item of the game. Nothing changes before you have seen the list of your changes and said yes. You can undo the last change while you play, and go back to an earlier save later. Your saves are copied before every change. Off by default, and not available in multiplayer.

## New: an online world that is always there (early test)

The Multiplayer menu has a new button, **MMO**. You sign in with your multiplayer account, choose a character, and walk into a world where everybody else who is online walks around, too. You see each other with your own equipment and spells, and talk with **Enter**. Players of Dungeon Siege II and Broken World meet in the same world.

Your characters are safe: you play copies of them, and the originals, single player, Internet and LAN games stay as they are. For now everybody has their own monsters, quests and loot, and there are no parties in it yet. It is an early test, so expect faults, and please report them. The game does not connect to it before you choose the button. If you do not want the button, switch it off under **Options → Revival → Multiplayer**.

## New: walk with W, A, S and D

Turn on **Options → Revival → Movement → Walk with W, A, S and D**. Your party walks along, and clicking works as before. While it is on, these keys no longer turn the camera; the arrow keys and the middle mouse button still do. It works for the host and for players who join. Off by default.

## New: a camera behind your hero

It is on the same page: **Camera behind the hero**, and **Home** switches between it and the normal camera. The mouse works as in World of Warcraft: drag with the left button to look around, drag with the right one to turn your hero, hold both to run. A left click selects. A right click talks, picks up or opens, and on an enemy it starts an attack that goes on while you walk. **Tab** chooses the next enemy. If you prefer the game's own mouse buttons, you can choose them on the same page. Off by default.

## New: parties of up to twelve

**Options → Revival → Saves and items → Party size** goes up to 12 in single player: the hero, the companions and the pets together. Members seven to twelve get small portraits beside the party panel. Click them like the large ones, or press **Shift+F1** to **Shift+F6**. Nobody gets lost: the game without DS2 Revival opens such a save as well, with six members in the party and the others waiting at the Inn with everything they carry. Off by default.

**Party size in multiplayer**, on the same page, is for the games you host: 2 to 6 characters for each player. Only the host needs to set it. **With three or more players and more than three characters each, everybody needs this version**, or the game of somebody with an older one can end when the world starts. The game's own rows of portraits for other players are short, so with several large parties not every member of the others has one. Off by default.

## New: companions who help each other

All three are in **Options → Revival → Combat**, and off by default:

- **Help members below** sends companions to a party member who is attacked while their health is below the number you choose. Your own orders always count first.
- **Always help the healer** does the same for whoever heals, at any health.
- **Spells only where they help** gives buffs and curses that cast by themselves only to those they do something for: no critical hits for a mage, no curse against magic on a wolf.

## New: more spells that cast by themselves

**Options → Revival → Combat → Places that cast by themselves** lets four or all six of the lower places of the spell book cast by themselves. The game itself uses two of them in Dungeon Siege II and four in Broken World. Only spells that the game lets cast by themselves do so: healing, buffs, curses and summoned creatures. Off by default.

## New: how many buffs and curses a character can hold

On the same page, **Buffs at the same time** and **Curses at the same time** go from 0 to 8. The game allows two buffs and one curse, and it stays that way unless you change it, because this changes the balance of the game. In multiplayer the host's numbers count.

## New: more frames when the processor is the limit

Two more speed-ups are on for everybody, **Faster characters** and **Send meshes once** in **Options → Revival → Performance**. The picture stays exactly the same. In our tests on a Radeon RX 7900 XTX and a GeForce RTX 4070, a frame took 6 to 17% less time. If your graphics card is the limit, for example in 4K, you will hardly notice them. Should something look wrong, switch them off there and please tell us.

## Fixed

- **Teleports that stood still for a moment or took a few seconds longer**, above all on Linux and the Steam Deck. This was our own mistake, since v1.6.3-beta1.
- **Monsters and bosses missing for a player who joins.** It happens in Dungeon Siege II when the two players have different versions of a map, for example of a map mod, and the game never said so. Now a message tells the player who joins, and names the files. Both players need this version for that.
- **Quest chests that stayed shut in the Dungeon Siege 2 Legendary Mod,** such as the Elddim coffin. If you had seen one and left without opening it, it never opened again. Chests that are already stuck open now, too. In multiplayer, the host needs this version.
- **A crash at Gom in the same mod.** When a player who had joined stepped on Gom's platform first, their game ended and Gom stayed friendly. The player who joins needs this version.
- **Attack by itself** sometimes skipped its short pause before a new fight.
- **Clicks beside what you see.** On a screen wider than 4:3, a click could land beside the enemy or the item under the pointer, more so near the edges.
- **Freeze on AMD graphics cards.** With contact shadows and anti-aliasing on, the game could stop at a loading screen.

## Already in beta 1

Companions join in with **Attack by itself** in the party order Mirror, no shot through a wall when you click fast, and one realm for everybody on the server. [More about beta 1]({repo_url}/releases/tag/v1.6.5-beta1)

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
