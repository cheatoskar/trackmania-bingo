// Bingo: tests of the logic (lines, goals, picking maps, saving, the site's answers). No game, no network.
#include <windows.h>
#include <cstdio>
#include <set>
#include <string>

#include "bingo_logic.h"
#include "earlier_runs.h"
#include "common/json.h"
#include "fake_site.h"

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const char* name) {
    if (ok) g_pass++;
    else {
        g_fail++;
        printf("FAIL %s\n", name);
    }
}

using namespace bingo;

static std::vector<tmx::Track> pool(int from, int n) {
    std::vector<tmx::Track> v;
    for (int i = 0; i < n; i++) {
        tmx::Track t;
        t.id = from + i;
        t.name = "Map " + std::to_string(t.id);
        t.uid = "uid" + std::to_string(t.id);
        t.authorTime = 30000;
        v.push_back(t);
    }
    return v;
}

int main(int argc, char** argv) {
    // lines
    check(linesOf(5).size() == 12 && linesOf(3).size() == 8, "rows, columns and two diagonals");
    check(linesOf(3)[6].cells == std::vector<int>({0, 4, 8}) && linesOf(3)[7].cells == std::vector<int>({2, 4, 6}), "diagonals");

    // goals
    Medals m;
    m.author = 20000;
    m.gold = 22000;
    m.silver = 25000;
    m.bronze = 30000;
    check(goalMet(kFinish, m, 99999) && goalMet(kGold, m, 22000) && !goalMet(kGold, m, 22010) && goalMet(kAuthor, m, 20000) && !goalMet(kAuthor, m, 20010), "medal times");
    check(goalMet(kAuthor, Medals(), 50000) && !goalMet(kFinish, m, 0), "no medal time: any finish; no time: nothing");

    // picking
    Rng rng;
    rng.s = 4711;
    const std::vector<std::vector<tmx::Track>> pools = {pool(100, 50), pool(130, 50), pool(1000, 50)}; // the first two overlap
    const std::vector<tmx::Track> maps = pickMaps(pools, 25, rng, {1000, 1001});
    std::set<int> ids;
    int old = 0, last = 0;
    for (const tmx::Track& t : maps) {
        ids.insert(t.id);
        old += t.id < 1000 ? 1 : 0;
        last += t.id >= 1000 ? 1 : 0;
    }
    check(maps.size() == 25 && ids.size() == 25 && !ids.count(1000) && !ids.count(1001), "25 different maps, none of the excluded ones");
    check(old >= 14 && last >= 7, "about as many from every pool");
    check(pickMaps({pool(1, 4)}, 25, rng).size() == 4, "a small pool gives what it has");

    // a card
    SoloCard c;
    c.active = true;
    c.site = "tmnf";
    c.size = 3;
    c.goal = kGold;
    for (const tmx::Track& t : pool(1, 9)) {
        SoloTile s;
        s.t = t;
        c.tiles.push_back(s);
    }
    c.spares = pool(50, 2);
    check(finishSolo(c, "nope", m, 1000).idx == -1 && finishSolo(c, "", m, 1000).idx == -1, "a map that is not on the card");
    SoloHit h = finishSolo(c, "uid1", m, 23000);
    check(h.idx == 0 && !h.taken && score(c).tiles == 0, "gold missed: no tile");
    h = finishSolo(c, "uid1", m, 21500);
    check(h.taken && !h.firstBingo && score(c).points == 1, "gold: tile taken, 1 point");
    h = finishSolo(c, "uid1", m, 21800);
    check(!h.taken && !h.better && c.tiles[0].time == 21500, "a slower run keeps the time");
    h = finishSolo(c, "uid1", m, 21000);
    check(!h.taken && h.better && c.tiles[0].time == 21000, "a faster run improves the time");
    c.drivenMs = 90000;
    finishSolo(c, "uid2", m, 21000);
    h = finishSolo(c, "uid3", m, 21000);
    check(h.firstBingo && h.newLines == 1 && c.bingoAtMs == 90000 && score(c).points == 3 + 5, "a full row: bingo, 3 tiles + 5");
    for (int i = 4; i <= 9; i++) h = finishSolo(c, "uid" + std::to_string(i), m, 21000);
    check(h.full && !h.firstBingo && score(c).lines == 8 && score(c).points == 9 + 40, "full card");

    // saving
    SoloCard d;
    c.tiles[4].t.name = "Quote \" and \\ $o\xc3\xa4";
    check(soloFromJson(soloToJson(c), d) && d.size == 3 && d.goal == kGold && d.tiles.size() == 9 && d.tiles[4].t.name == c.tiles[4].t.name && d.tiles[0].done &&
              d.tiles[0].time == 21000 && d.spares.size() == 2 && d.bingoAtMs == 90000 && d.active,
          "a card survives saving");
    check(!soloFromJson("", d) && !soloFromJson("{\"site\":\"tmnf\",\"size\":3,\"goal\":0,\"tiles\":[]}", d) && !soloFromJson("[1]", d), "a broken file is refused");

    // times and colours
    check(parseIsoTime("2026-12-25T00:00:00.000Z") == 1798156800 && parseIsoTime("1970-01-01T00:01:00Z") == 60 && parseIsoTime("soon") == 0, "ISO time");
    check(parseColour("#3987e5") == 0x3987e5 && parseColour("red") == -1 && parseColour("#12345g") == -1, "colour");
    check(timeLeft(2 * 86400 + 3 * 3600) == "2 d 3 h" && timeLeft(3700) == "1 h 1 min" && timeLeft(20) == "1 min" && timeLeft(0) == "closed", "time left");
    {
        Board b;
        const auto who = [](const char* name, int points) { Standing s; s.name = name; s.points = points; return s; };
        check(resultLine(b) == "Nobody took a tile", "result: nobody");
        b.players = {who("ann", 7), who("bob", 4)};
        check(resultLine(b) == "ann wins", "result: a winner");
        b.players[1].points = 7;
        check(resultLine(b) == "ann and bob tie", "result: a tie");
        b.teams = {who("Red", 3), who("Blue", 9)};
        check(resultLine(b) == "Blue wins", "result: the teams count on a team board");
    }
    check(driven(65000) == "1:05" && driven(3725000) == "1:02:05", "driven");

    // the site
    std::vector<BoardInfo> bs;
    check(parseBoards("{\"ok\":true,\"boards\":[{\"id\":\"x\",\"kind\":\"weekly\",\"title\":null,\"size\":10,\"endsAt\":\"2026-12-28T00:00:00Z\",\"teams\":2},{\"id\":\"\"}]}", bs) &&
              bs.size() == 1 && bs[0].title == "Weekly board" && bs[0].size == 10 && bs[0].teams == 2,
          "board list");
    check(!parseBoards("<html>", bs) && !parseBoards("{\"error\":\"x\"}", bs), "no board list");
    fakesite::state().thief = false;
    Board before, now;
    check(parseBoard(fakesite::board("b1", "tmnf"), before) && before.tiles.size() == 25 && before.lines.size() == 1 && before.players.size() == 2 && before.takesTimes() &&
              before.tiles[0].holder.ours && before.tiles[20].holder.held && !before.tiles[20].holder.ours && !before.tiles[1].holder.held && before.tiles[1].t.id == 1001,
          "board");
    fakesite::state().thief = true;
    parseBoard(fakesite::board("b1", "tmnf"), now);
    check(lostTiles(before, now) == std::vector<int>({0}) && lostTiles(before, before).empty() && lostTiles(Board(), now).empty(), "a tile somebody took from me");
    check(!parseBoard("{\"board\":{\"id\":\"x\",\"size\":500},\"tiles\":[]}", now) && !parseBoard("{}", now), "a board of nonsense is refused");
    std::vector<Hit> hits;
    check(parseHits("{\"ok\":true,\"map\":null}", hits) && hits.empty(), "a map on no board");
    check(parseHits("{\"boards\":[{\"boardId\":\"b\",\"idx\":3,\"myTeam\":1,\"verify\":\"trust\",\"holder\":{\"name\":\"a\",\"replayTime\":5,\"mine\":false,\"team\":1}}]}", hits) &&
              hits.size() == 1 && hits[0].takesTimes && hits[0].holder.ours,
          "a tile of my team is ours");
    std::string tok;
    check(parsePoll("{\"status\":\"pending\"}", tok) == "pending" && parsePoll("{\"status\":\"approved\",\"token\":\"abc\"}", tok) == "approved" && tok == "abc" &&
              parsePoll("nonsense", tok).empty(),
          "sign-in answers");
    CheckAnswer a = parseCheck(200, "{\"ok\":true,\"captured\":true,\"replayTime\":21000}");
    check(a.ok && a.captured && a.time == 21000, "tile taken");
    a = parseCheck(200, "{\"ok\":true,\"captured\":false,\"reason\":\"too-slow\",\"best\":1}");
    check(a.ok && !a.captured && a.text == "Not faster", "too slow");
    a = parseCheck(400, "{\"error\":\"This board has closed.\",\"reason\":\"closed\"}");
    check(!a.ok && a.text == "This board has closed.", "the site's own words");

    // links and ids
    check(webLinkOk("https://100tmx.com/link") && webLinkOk("https://tmnf.exchange/replayupload/1") && !webLinkOk("http://100tmx.com/") && !webLinkOk("https://100tmx.com.evil.com/") &&
              !webLinkOk("https://evil.com/?100tmx.com") && !webLinkOk("https://100tmx.com/a b") && !webLinkOk("file:///c:/x.exe") && !webLinkOk("https://100tmx.com@evil.com/"),
          "only the site and the exchanges are opened");
    check(uidOk("qhIhWI_ehrvqfNS_dN4Y_hdk4kk") && !uidOk("a\"b") && !uidOk(""), "map uid");
    // making and entering boards
    check(boardIdFrom(" https://100tmx.com/events/bingo/p-aB_3-x?a=1 \n") == "p-aB_3-x" && boardIdFrom("p-aB_3-x") == "p-aB_3-x" && boardIdFrom("100tmx.com/events/bingo/x1/") == "x1" &&
              boardIdFrom(boardLink("p-1")) == "p-1",
          "board out of a link");
    check(boardIdFrom("https://100tmx.com/events/bingo/new").empty() && boardIdFrom("https://100tmx.com.evil.com/events/bingo/p-1").empty() && boardIdFrom("https://100tmx.com/tmnf").empty() &&
              boardIdFrom("a b").empty() && boardIdFrom("").empty() && boardIdFrom("x\"y").empty(),
          "no board out of anything else");
    NewBoard nb;
    nb.sites = {"tmnf", "tmn"};
    nb.title = "a \"b\"";
    nb.length = 1;
    nb.difficulty = 2;
    nb.teams = 2;
    horizon::Json jb;
    std::string jerr;
    check(horizon::JsonParser::parse(createBody(nb), jb, jerr) && createBody(nb).find("\"sites\":{\"tmnf\":100,\"tmn\":100},\"difficulties\":[2],\"maxLength\":1,\"teams\":2,\"verify\":\"game\"") != std::string::npos,
          "a new board's settings");
    check(createBody(nb).find("\"hours\":24.00,") != std::string::npos, "open for a day");
    nb.minutes = 30;
    check(createBody(nb).find("\"hours\":0.50,") != std::string::npos, "open for half an hour");
    nb.length = nb.teams = 0;
    nb.difficulty = -1;
    nb.gameTimes = false;
    check(createBody(nb).find("\"difficulties\":[],\"maxLength\":null,\"teams\":0,\"verify\":\"any\"") != std::string::npos, "any length, any difficulty, replays");
    check(joinBody("p-1", 0) == "{\"action\":\"join\",\"board\":\"p-1\"}" && joinBody("p-1", 2).find(",\"team\":2}") != std::string::npos, "entering a board");
    Entered en = parseEntered(200, "{\"ok\":true,\"board\":\"p-1\",\"team\":2}");
    check(en.ok && en.joined && en.board == "p-1", "entered");
    en = parseEntered(400, "{\"error\":\"Pick\",\"board\":\"p-1\",\"sides\":[{\"team\":1,\"name\":\"\",\"full\":true}]}");
    check(en.ok && !en.joined && en.sides.size() == 1 && en.sides[0].full && en.sides[0].name == "Team 1", "sides to pick from");
    check(!parseEntered(404, "{\"error\":\"x\"}").ok && !parseEntered(200, "<html>").ok && !parseEntered(200, "{\"board\":\"../x\"}").ok, "no board");
    // earlier runs
    check(looksTas("[TAS]cheatoskar") && looksTas("map_TAScheatoskar(00'12''27).Replay.Gbx") && looksTas("x tas.Replay.gbx") && !looksTas("Fantastic") && !looksTas("Task 1") &&
              !looksTas("player_StadiumA1.Replay.gbx") && !looksTas("tasty") && !looksTas("ta"),
          "tool-assisted runs are told by their name");
    BestTimes bt;
    addTime(bt, "a", 5000);
    addTime(bt, "a", 4000);
    addTime(bt, "a", 6000);
    addTime(bt, "b", 0);
    addTime(bt, "", 5);
    check(bt.size() == 1 && bt["a"] == 4000, "the best time of a map");
    setTimes(bt);
    check(scanDone() && earlierTime("a") == 4000 && earlierTime("b") == -1, "found by the map");
    stopScan();
    check(!scanDone() && earlierTime("a") == -1, "forgotten");
    // random days
    bool days = true;
    for (uint32_t i = 0; i < 3000; i += 7) {
        const std::string day = tmx::randomDate("tmnf", i * 7919u, 1798156800);
        days = days && day.size() == 10 && day >= "2008-06-01" && day <= "2026-12-25" && day.substr(5, 2) >= "01" && day.substr(5, 2) <= "12" && day.substr(8) >= "01" && day.substr(8) <= "31";
    }
    check(days && tmx::randomDate("tmo", 0, 1798156800) == "2004-05-02", "random days lie in the exchange's time");

    // bingo_test.exe with a folder: how many replays, how long
    if (argc > 1) {
        const std::string dir = argv[1];
        const ULONGLONG t0 = GetTickCount64();
        startScan(std::wstring(dir.begin(), dir.end()));
        while (!scanDone()) Sleep(20);
        printf("%d replays read in %llu ms\n", scanCount(), GetTickCount64() - t0);
        if (argc > 2) printf("%s: %d\n", argv[2], earlierTime(argv[2]));
        stopScan();
    }
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail;
}
