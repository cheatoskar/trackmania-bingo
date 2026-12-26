# Trackmania Bingo Plugin

A bingo card made of TMX maps, played inside the old TrackMania games: alone, or with friends on a shared board. Finish a map, take its tile, get a row.

Runs in TrackMania Original, Sunrise, Nations ESWC, Nations Forever and United Forever. It is a plugin for the [Horizon Client](https://github.com/cheatoskar/horizon-client).

> Not released yet.

## What it does

- **Solo**: a card of random TMX maps, 3x3 to 5x5. Pick the goal for a tile (finish or a medal), length, difficulty and style.
- **Online**: boards of [100tmx.com](https://100tmx.com). Make one in the game, copy the link, and up to four teams play for the tiles. A board can mix maps from all five games; with [TM Horizon](https://github.com/cheatoskar/tm-horizon) open, a tile starts the right game.
- **A finish takes the tile.** Boards can also ask for a replay on TMX instead.
- **Old replays**: a board can count runs you drove before it started.
- **A small card on the screen** while you drive, with the time to beat.

It never writes into the game and does nothing with a run on a server.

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
