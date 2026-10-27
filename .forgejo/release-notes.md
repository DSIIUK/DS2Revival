DS2 Revival {tag} for Dungeon Siege II (Steam v2.3) and Broken World.

**Install or update:** drag the contents of `DS2Revival.zip` into the folder with `DungeonSiege2.exe` and allow it to
replace files. No installer, no Python. Your settings are kept: they live in `scripts\DS2Revival.ini`, which the plugins
create on the first start (your values from the old per-plugin `.ini` files are moved there once). Don't own Broken World?
Delete the `Broken World` folder from the zip. Linux / Steam Deck: set the Steam launch option
`WINEDLLOVERRIDES="version=n,b" %command%`.

## New in this release
- **No DirectPlay install needed.** Multiplayer brings its own DirectPlay replacement when Windows has none (also Linux and
  Steam Deck); players with and without Windows' DirectPlay can be in the same game.
- **Bigger, crisper interface at every resolution:** sized like a 720p screen (1.5x at 1080p, 2x at 1440p, 3x at 4K), with
  item labels, the overlay map and the loading screens following it. Any scale from 1 to 4 can be set.
- **DS2Graphics.asi:** anti-aliasing (SMAA), sharpening, SSAO, anisotropic filtering, the Shaders fix and shadow size are
  now their own plugin, and they work without borderless mode too. Sharpening is softer by default (0.2).
- **Finer glow:** the glow around crystals, lanterns and magic is drawn at twice the resolution, built from your own game
  files in memory. Players with and without it can play together.
- **Photo mode** (Insert): hides the interface, pauses single player, frees the camera; Return saves a picture, Delete
  detaches a free camera.
- **One settings file**, `scripts\DS2Revival.ini`: every setting with its default and a short explanation.
- **In-game news:** the game's own "new patch" banner shows DS2 Revival news.
- **Mods:** a mod can say which game it is for (`modinfo.ini`, `Games=ds2|bw|both`); Dungeon Siege II mods no longer
  replace files Broken World changed.

## Fixes
- Broken World: old single-player heroes saved on other game data are no longer hidden.
- Broken World multiplayer: the host no longer runs out of memory when someone joins on 1440p+ screens.
- Broken World: item labels at the item again, the overlay map and the "loading multiplayer" screen scaled, intro movies no
  longer flash black.
- Long sessions: the memory each newly visited region kept for good is released (Dungeon Siege II; Broken World later).
- Save folders with Cyrillic or Chinese user names, and blocked Documents folders.
- Cyrillic text with Windows' UTF-8 setting.
- The Gas Powered Games sign-up form and the minimum-spec warning are skipped.

Full list and evidence: {repo_url}
