# Trackmania Bingo Plugin

A bingo card made of TMX maps, played inside the old TrackMania games: alone, or with friends on a shared board. Finish a map, take its tile, get a row.

Runs in TrackMania Original, Sunrise, Nations ESWC, Nations Forever and United Forever. There are two ways to get the same bingo:

- **As a mod of its own.** Nations Forever and United Forever: its own entry in the ModLoader. Original, Sunrise and Nations ESWC: one zip with everything in it.
- **As a module of the [Horizon Client](https://github.com/cheatoskar/horizon-client)**, if you play with that already.

The menu and the card on the screen are drawn by the Horizon Client in both. It is in the zip for the three older games; in the ModLoader you tick *Horizon Host* along with the mod. None of its other modules are needed.

![The bingo card in a race: taken tiles in the players' colours, a full diagonal, the points, and Play for the picked map](images/cover.jpg)

> Not released yet.

## What it does

- **Solo**: a card of random TMX maps, 3x3 to 5x5. Pick the goal for a tile (finish or a medal), length, difficulty and style.
- **Online**: boards of [100tmx.com](https://100tmx.com). Make one in the game, copy the link, and up to four teams play for the tiles. A board can mix maps from all five games; with [TM Horizon](https://github.com/cheatoskar/tm-horizon) open, a tile starts the right game.
- **A finish takes the tile.** Boards can also ask for a replay on TMX instead.
- **Old replays**: a board can count runs you drove before it started.
- **A small card on the screen** while you drive, with the points and the time to beat. Pick a tile on it and press **Play**, without opening the menu.

It never writes into the game and does nothing with a run on a server.

## Play alone

No account needed.

1. Press **Insert** in the game and open **Bingo**, then the tab **Solo**.
2. Pick size, goal, length, difficulty and style, and press **New card**.
3. Click a tile and press **Play**. Finish the map with the goal you picked and the tile is yours.
4. 1 point per tile, 5 more for every full row, column or diagonal. **Swap** replaces a map you do not like.

## Play with friends

Everybody needs this plugin and a connection to [100tmx.com](https://100tmx.com) (next chapter). You can play in different old games on the same board.

1. **One of you makes the board**: tab **Online**, **New board**. Pick the maps, teams and how long it stays open (30 minutes to a week), then **Create**.
2. Press **Invite**. The link is now in your clipboard, send it to your friends.
3. **The others** press **Join**, then **Paste**, then **Join** again. On a board with teams they pick a side.
4. Click a tile and press **Play**. With "Finish" as the rule, your finish takes the tile at once, and a faster one by somebody else takes it away again.
5. The page shows who holds which tile, the teams and the points. **End** closes the board early; the result stays for a day.

![A running board in the menu: who holds which tile, a full diagonal and the points](images/online.jpg)

The game only has the quick settings. For everything else (map packs, maps picked by hand, larger boards, a win rule, other proofs) make the board on [100tmx.com/events/bingo/new](https://100tmx.com/events/bingo/new). It then shows up in the game under **Online**, for everybody who is on it.

## Connect to 100tmx.com

Needed for online boards only, and only once per PC:

1. Tab **Online**, **Connect**. The game shows a code like `ABCD-2345`.
2. **Open** brings you to [100tmx.com/link](https://100tmx.com/link). Sign in with Discord, enter the code, confirm.

All five games on this PC are connected then, and so is the [100% TMX](https://github.com/cheatoskar/100-TMX-Bingo-Plugin) module of the Horizon Client. The 100% TMX mod of its own (F9 menu) has its own connection.

## Do I have to upload replays?

Not on a board with the rule "Finish": the game sends your time, nobody needs a TMX account.

A board with the rule "TMX replay" wants your replay on TMX. Three ways to get it there:

| Way | You need | How |
|---|---|---|
| By hand | a TMX account | **Upload** on the tile opens the map's upload page |
| [TM Horizon](https://github.com/cheatoskar/tm-horizon), the launcher | the launcher open, signed in to TMX | switch on **Settings > TMX upload** for the game |
| Browser extension [TMX Universal Track Downloader](https://github.com/cheatoskar/TMX-Downloader) | a browser signed in to TMX | switch on the module **TMX Upload** in the Horizon menu, then press connect in the extension's box on TMX's upload page |

One of them is enough. TMX does not take a replay that is slower than the one you already have there, so such a board is best played on maps you have not finished yet.

How everything works in detail: [docs/bingo.md](docs/bingo.md).

## Install

**Original, Sunrise, Nations ESWC**, without Horizon Client: unzip `Trackmania-Bingo-<version>-<game>-with-Horizon-Client.zip` into the game folder, double-click `Horizon-Install.cmd`, start the game and press **Insert**.

**You already have Horizon Client**: unzip `Trackmania-Bingo-<version>-plugin.zip` into the game folder, so that the files land in `horizon\plugins\bingo\`.

**Nations Forever and United Forever**, as a mod of its own in the ModLoader (TMLoader): unzip `Trackmania-Bingo-<version>-ModLoader.zip` into `%LOCALAPPDATA%\TMLoader\database\TmForever\products\`, tick *Trackmania Bingo Plugin* and *Horizon Host* (0.4.7 or newer), press Play and then **Insert** in the game. The mod hands the plugin to the Horizon Client, so there is only one overlay in the game.

## More for TMX maps

- [Legacy Randomizer](https://github.com/cheatoskar/legacy-randomizer): random maps against the clock.
- [100% TMX](https://github.com/cheatoskar/100-TMX-Bingo-Plugin): is this map still without a replay?

## Build

`build.cmd` (MSVC Build Tools, x86), then `scripts\test.ps1`. `scripts\package.ps1` makes the zips. `horizon-client/` holds the parts of Horizon Client the plugin is built with, see [horizon-client/README.md](horizon-client/README.md).

## Licence

MIT, see [LICENSE](LICENSE). Third-party software: [packaging/THIRD-PARTY.txt](packaging/THIRD-PARTY.txt).
