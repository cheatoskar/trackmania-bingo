# Bingo

Plugin id `bingo`, version 0.1.0. ESWC, Sunrise, Original, TMNF and TMUF, online-ok, live toggle. A card of TMX maps, played in the game, alone or on the boards of [100tmx.com](https://100tmx.com). It takes over the bingo part of my older [100% TMX & Bingo Plugin](https://github.com/cheatoskar/100-TMX-Bingo-Plugin) (TMNF/TMUF only); that one's 100% TMX side (marking maps as being driven, the list of maps without a replay) is not in here.

## Solo

The plugin draws the card itself; nothing but the map requests to TMX leaves the PC.

- **New card**: 3x3, 4x4 or 5x5, the goal for a tile (Finish, Bronze, Silver, Gold, Author), length, difficulty, style. TMUF also picks between TMUF-X and TMNF-X maps.
- TMX has no random order, it hands out the newest maps. So the plugin asks once per row for 100 maps uploaded up to a random day and takes about as many from each answer. Races only (`primarytype=0`), maps without an author time are left out. If the filters leave too few, it asks once more without a day, then says "Too few maps with these filters" and keeps the old card.
- A finish that meets the goal takes the tile. The medal times are the map's own, read by the game. A map without that medal time counts with any finish.
- 1 point per tile, 5 more per full row, column or diagonal, as on 100tmx.com. "Driven" counts the time in races on the card's maps, until the card is full.
- **Swap** puts another map on a tile that is not taken (a broken map, a map you hate).
- The card is saved in `horizon\data\bingo\solo.json`, one per game.

## Online

- **Connect** shows a code; type it on `100tmx.com/link`, signed in there. The key the site hands back is stored encrypted for the Windows user (DPAPI) in `%APPDATA%\Horizon Client\bingo.dat`, so one code is enough for all games and for the 100% TMX module, which follows at once, connected or disconnected. It is never in the settings, an exported setup or a log. **Disconnect** forgets it here; on the website you can remove the PC too.
- **New board** makes one here: maps from this game or from all five, 3x3 to 5x5, two to four teams, open for 30 minutes up to a week. "Finish" lets a finish in the game take the tile (nobody needs a TMX account), "TMX replay" wants the replay uploaded there.
- **Old replays** (New board, with "Finish"): "Count" makes a board where runs from before it count too. Each player's plugin reads the headers of the autosaves on the PC, asks TMX once for the ids of the board's maps and sends the best time for every tile it would take. Nothing is uploaded to TMX, only the times go to 100tmx.com. Replays with "TAS" in the file or driver name are left out. The date and the driver are not checked: it is a board for friends.
- **Invite** copies the board's link, **Join** takes one. On a board with teams the player picks a side first. Packs, single maps picked by hand and larger boards are on the website (**Website**).
- The page shows your running boards, the holders in their colours, full lines, teams and standings, and refreshes every 45 s while it or the widget is on screen.
- **End** (only for the one who made the board, after a question) closes it for everybody. An ended board stays on the page for a day with its result: who won, the standings, the tiles.
- **Play** starts a tile's map. A tile of another game is dark and says where it plays; **Start** lets TM Horizon start that game with the map. If TM Horizon is closed, it is opened first. It has to be new enough, and the game installed. **TMX page** opens the map on TMX.
- Which times count is the board's choice (`verify` on the website):
  - `trust` and `game` boards take the time from the game: a finish that beats the holder is sent at once. If the site is busy or away, the time is kept and sent again, up to five times.
  - `board` and `any` boards want a replay on TMX: **Upload** opens the map's upload page, **Check** lets the site look for it. A finish on such a tile says so.
- A toast tells when a tile is taken, and when somebody takes one of yours.

## The widget

"Bingo card" (off at first, switch it on at the top right of the Bingo page or in layout mode): the card in small while you drive, with the map pictures, the taken tiles in their colours, full lines and the points. The running map is outlined, with the time to beat below. Move the mouse onto it to pick a tile and press "Play" without opening the menu. It shows the board you opened last, also after a restart; when a board is over it shows the result, or your solo card if you have one.

## Play

As in the TMX Browser ([its page](https://github.com/cheatoskar/horizon-client/blob/main/docs/plugins/tmx-browser.md)). ESWC, Sunrise and Original: the map is downloaded into `Downloaded\_Horizon\` and started with the host's `play_map_file`; in a solo race the plugin leaves the race first. TMNF/TMUF: TMX's one-time `tmtp` link goes to the game, from the main menu; pressed in a race, the plugin leaves the race first. With Competition Patch you leave it yourself.

## Rules

- Only the player's own finishes in solo count: no server, no test drive in the editor, no replay. The host sends the finish when the game itself says so. The old plugin watched for the race clock to stop, and a pause looked the same.
- On a server no map and no time is sent to the site.
- The site is asked for the running map (`/api/game/now-playing`) with `track: false`: it answers which boards have the map and does not list you as driving it.
- Nothing is written into the game.

## Requests

- Autosaves: TMNF/TMUF `Tracks\Replays\Autosaves` in the user folder, the older games `GameData\Tracks\Replays\My Replays`, with subfolders, at most 30000 files, read once per start on a thread of its own at lowest priority. 8352 replays took 61 s the first time and 1.3 s once Windows had them cached.
- TMX: the exchange of the running game (and TMNF-X in TMUF), one request at a time, at least 1 s apart; pictures as in the TMX Browser, cached in `horizon\data\bingo\thumbs\` (at most 400).
- 100tmx.com: https only, never redirected, at least 2.1 s apart. The key goes to this host and no other.

## Tests

`tests`: the rules, picking maps, saving and the site's answers (`bingo_test`), and the DLL in the fake host on all five games with a fake TMX and a fake 100tmx.com (`bingo_fakehost`): drawing, playing, tiles by finishes, connecting, sending times, a busy site, a refused key, servers and the editor.
