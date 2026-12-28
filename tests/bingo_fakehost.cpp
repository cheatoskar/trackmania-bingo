// Bingo against the fake host (plugins\client-common\tests\client_host): loads the real DLL and drives it through its
// test hook with a fake TMX and a fake 100tmx.com: draws a card, starts its maps, takes tiles by finishes, connects by
// code, reads a board, sends times and checks, and keeps out of online races. Exit code = failures.
// Usage: bingo_fakehost.exe [game ...]
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "client_host.h"
#include "fake_site.h"
#include "imgui.h"
#include "tmx_logic.h"

typedef int32_t(__cdecl* HookFn)(const char*, char*, int32_t);
typedef const HorizonPluginInfo*(__cdecl* InfoFn)(void);
typedef int32_t(__cdecl* InitFn)(const HorizonHostApi*);
typedef void(__cdecl* VoidFn)(void);
typedef void(__cdecl* IntFn)(int32_t);
typedef void(__cdecl* EventFn)(const HorizonEvent*);
typedef void(__cdecl* FolderFn)(const char*);

static int g_fail = 0, g_pass = 0;
static std::string g_game;
static HookFn pHook;
static EventFn pEvent;
static void check(bool ok, const std::string& name) {
    printf("%s [%s] %s\n", ok ? "PASS" : "FAIL", g_game.c_str(), name.c_str());
    if (ok) g_pass++;
    else g_fail++;
}
static std::string hook(const std::string& cmd) {
    char buf[2048] = "";
    pHook(cmd.c_str(), buf, sizeof(buf));
    return buf;
}
static int field(const std::string& st, const char* key) {
    const std::string k = std::string(" ") + key + "=";
    const size_t p = (" " + st).find(k);
    return p == std::string::npos ? -9999 : atoi(st.c_str() + p + k.size() - 1);
}
static std::string strField(const std::string& st, const char* key) {
    const std::string k = std::string(key) + "=\"";
    const size_t p = st.find(k);
    if (p == std::string::npos) return "";
    const size_t e = st.find('"', p + k.size());
    return st.substr(p + k.size(), e - p - k.size());
}
static void frame(const char* key, int times = 1) {
    for (int i = 0; i < times; i++) {
        ImGui::GetIO().DisplaySize = ImVec2(1600, 900);
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(1200, 800));
        ImGui::Begin("Bingo test", nullptr, ImGuiWindowFlags_NoSavedSettings);
        for (const chost::Panel& p : chost::panels)
            if (p.key == key) p.draw(p.user);
        ImGui::End();
        ImGui::Render();
        chost::endFrame();
    }
}
static void mapLoaded(const std::string& uid, uint32_t mode = HORIZON_MODE_SOLO) {
    static HorizonMapInfo mi;
    static std::string u;
    u = uid;
    mi = chost::mapInfo("Test map", u.c_str(), 20000);
    mi.gold_time = 22000;
    mi.play_mode = mode;
    HorizonEvent e = chost::event(HORIZON_EVENT_MAP_LOADED);
    e.map = &mi;
    e.play_mode = mode;
    e.is_online = mode == HORIZON_MODE_NET;
    chost::gameState = mode == HORIZON_MODE_NET ? HORIZON_STATE_NET_RACE : HORIZON_STATE_SOLO_RACE;
    pEvent(&e);
}
static void finish(int ms, uint32_t mode = HORIZON_MODE_SOLO) {
    HorizonEvent e = chost::event(HORIZON_EVENT_FINISH);
    e.play_mode = mode;
    e.time_ms = ms;
    e.is_local_player = 1;
    e.is_online = mode == HORIZON_MODE_NET;
    pEvent(&e);
}
static void menu() {
    HorizonEvent e = chost::event(HORIZON_EVENT_MENU_ENTERED);
    chost::gameState = HORIZON_STATE_MAIN_MENU;
    pEvent(&e);
}

int main(int argc, char** argv) {
    char cwd[MAX_PATH];
    GetCurrentDirectoryA(MAX_PATH, cwd);
    HMODULE dll = LoadLibraryA((std::string(cwd) + "\\plugin\\bingo.dll").c_str());
    if (!dll) {
        printf("FAIL cannot load bingo.dll (error %lu)\n", GetLastError());
        return 1;
    }
    const InfoFn pInfo = reinterpret_cast<InfoFn>(GetProcAddress(dll, "HorizonPlugin_Info"));
    const InitFn pInit = reinterpret_cast<InitFn>(GetProcAddress(dll, "HorizonPlugin_Init"));
    const VoidFn pShutdown = reinterpret_cast<VoidFn>(GetProcAddress(dll, "HorizonPlugin_Shutdown"));
    const IntFn pSetEnabled = reinterpret_cast<IntFn>(GetProcAddress(dll, "HorizonPlugin_SetEnabled"));
    const FolderFn pFolder = reinterpret_cast<FolderFn>(GetProcAddress(dll, "HorizonClient_TestFolder"));
    pEvent = reinterpret_cast<EventFn>(GetProcAddress(dll, "HorizonPlugin_OnEvent"));
    pHook = reinterpret_cast<HookFn>(GetProcAddress(dll, "HorizonClient_TestHook"));
    const faketmx::TestNetFn pNet = reinterpret_cast<faketmx::TestNetFn>(GetProcAddress(dll, "HorizonClient_TestNet"));
    if (!pInfo || !pInit || !pShutdown || !pSetEnabled || !pFolder || !pEvent || !pHook || !pNet) {
        printf("FAIL missing exports\n");
        return 1;
    }
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DisplaySize = ImVec2(1600, 900);
    ImGui::GetIO().Fonts->AddFontDefault();
    unsigned char* px = nullptr;
    int fw = 0, fh = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&px, &fw, &fh);

    const struct {
        uint32_t game;
        const char* code;
        const char* site;
    } games[] = {{HORIZON_GAME_ESWC, "eswc", "tmn"}, {HORIZON_GAME_SUNRISE, "sunrise", "tms"}, {HORIZON_GAME_ORIGINAL, "original", "tmo"}, {HORIZON_GAME_TMNF, "tmnf", "tmnf"}, {HORIZON_GAME_TMUF, "tmuf", "tmuf"}};
    for (const auto& g : games) {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; i++) wanted = wanted || !strcmp(argv[i], g.code);
        if (!wanted) continue;
        g_game = g.code;
        const bool forever = (g.game & HORIZON_GAME_FOREVER) != 0;
        const std::string root = std::string(cwd) + "\\test-data\\" + g.code + "\\", data = root + "bingo\\";
        system(("rd /s /q \"" + root + "\" 2>nul").c_str());
        tmx::createDirs(data);
        chost::setup(g.game, root, "bingo");
        faketmx::state() = faketmx::State();
        fakesite::state() = fakesite::State();
        HorizonHostApi api = chost::api();
        pFolder(data.c_str()); // the key never goes near the real AppData
        pNet(&fakesite::fetch, &faketmx::link);
        const HorizonPluginInfo* info = pInfo();
        check(info && !strcmp(info->id, "bingo") && (info->games & g.game) && (info->flags & HORIZON_FLAG_ONLINE_OK), "Info");
        check(pInit(&api) == 0 && chost::panels.size() == 3, "Init, three panels");
        check(faketmx::state().urls.empty() && fakesite::state().requests.empty(), "no request at the start");
        frame("solo", 2);
        frame("online", 2);
        frame("card", 2);
        check(fakesite::state().requests.empty(), "not connected: opening the pages asks nobody");

        // ---- solo
        hook("solo size=3 goal=3");
        std::string st = hook("draw");
        check(field(st, "solo") == 1 && field(st, "size") == 3 && field(st, "done") == 0 && field(st, "spares") == 10, "a 3x3 card with ten spare maps");
        check(faketmx::count("uploadedbefore=") == 3 && faketmx::count("primarytype=0") == 3, "three requests, each up to a random day, races only");
        for (int i = 0; i < 4; i++) {
            frame("card");
            hook("pump");
        }
        check(field(hook("state"), "thumbs") > 0, "the widget loads its pictures without the page");
        frame("solo", 4);
        st = hook("state");
        check(field(st, "thumbs") == 9, "pictures");
        const std::string first = hook("uid 4");
        hook("swap 4");
        check(hook("uid 4") != first && field(hook("state"), "spares") == 9, "Swap takes a spare map");
        chost::gameState = HORIZON_STATE_MAIN_MENU;
        hook("playsolo 4");
        for (int i = 0; i < 4; i++) hook("pump");
        if (forever) check(faketmx::state().links.size() == 1 && chost::playedMaps.empty(), "Play hands TMX's link to the game");
        else check(chost::playedMaps.size() == 1 && chost::playedMaps[0].find("\\_Horizon\\") != std::string::npos, "Play downloads the map and starts it");
        // tiles
        mapLoaded(hook("uid 0"));
        finish(23000);
        check(field(hook("state"), "done") == 0 && chost::toasts.back().title == "Gold missed", "slower than gold: no tile");
        finish(21000);
        check(field(hook("state"), "done") == 1 && chost::toasts.back().title == "Tile taken", "gold: tile taken");
        Sleep(30);
        hook("pump");
        Sleep(30);
        check(field(hook("state"), "driven") > 0, "the driving time runs in a race on the card");
        // in a race: it is left (legacy: once the map is there), the map starts in the menu
        const size_t played = chost::playedMaps.size(), links = faketmx::state().links.size();
        const int returns = chost::menuReturns;
        hook("playsolo 1");
        for (int i = 0; i < 4; i++) hook("pump");
        check(field(hook("state"), "later") != 0 && chost::playedMaps.size() == played && faketmx::state().links.size() == links, "Play in a race waits");
        check(chost::menuReturns == returns + 1, "the race is left");
        menu();
        hook("pump");
        if (forever) check(faketmx::state().links.size() == links, "the menu opens first");
        Sleep(650);
        for (int i = 0; i < 4; i++) hook("pump");
        check(forever ? faketmx::state().links.size() == links + 1 : chost::playedMaps.size() == played + 1, "it starts in the menu");
        mapLoaded(hook("uid 1"));
        finish(21000);
        mapLoaded(hook("uid 2"));
        finish(21000);
        st = hook("state");
        check(field(st, "lines") == 1 && field(st, "points") == 8 && chost::toasts.back().title == "Bingo!", "a full row is a bingo");
        // online: never
        // TMNF/TMUF: the map comes while the game still loads, the race a moment later
        const auto loading = [&](int state) {
            const std::string u = hook("uid 3");
            mapLoaded(u, HORIZON_MODE_UNKNOWN);
            HorizonMapInfo mi = chost::mapInfo("Test map", u.c_str(), 20000);
            HorizonEvent e = chost::event(HORIZON_EVENT_GAME_STATE);
            e.map = &mi;
            e.game_state = static_cast<uint32_t>(state);
            chost::gameState = state;
            pEvent(&e);
            return strField(hook("state"), "map");
        };
        check(loading(HORIZON_STATE_REPLAY).empty(), "a replay's map does not count");
        check(!loading(HORIZON_STATE_SOLO_RACE).empty(), "a map picked in the game's menu counts once the race is there");
        mapLoaded(hook("uid 3"), HORIZON_MODE_NET);
        finish(1000, HORIZON_MODE_NET);
        check(field(hook("state"), "done") == 3, "a finish on a server takes nothing");
        mapLoaded(hook("uid 3"), HORIZON_MODE_EDITOR_TEST);
        finish(1000, HORIZON_MODE_EDITOR_TEST);
        check(field(hook("state"), "done") == 3, "nor does a test drive in the editor");
        frame("solo", 2);
        frame("card", 2);
        menu();
        pShutdown();
        chost::panels.clear();
        check(pInit(&api) == 0 && field(hook("state"), "done") == 3, "the card survives a restart");
        faketmx::state().poolSize = 1;
        hook("solo size=5 goal=0");
        st = hook("draw");
        check(field(st, "size") == 3 && field(st, "done") == 3 && strField(st, "msg") == "Too few maps with these filters", "too few maps: says so and keeps the old card");
        faketmx::state().forceStatus = 429;
        st = hook("draw");
        check(field(st, "size") == 3 && !strField(st, "msg").empty() && strField(st, "msg").find("Too few") == std::string::npos, "TMX busy: its reason is shown");
        faketmx::state().forceStatus = 0;
        check(fakesite::state().requests.empty(), "solo never talks to 100tmx.com");

        // ---- online: connect
        st = hook("connect");
        check(field(st, "connecting") == 1 && strField(st, "code") == "K7QX-M2PA", "a code to type");
        check(fakesite::count("Authorization") == 0, "no key sent before there is one");
        hook("pollnow");
        check(field(hook("state"), "linked") == 0, "pending");
        hook("pollnow");
        st = hook("pump");
        check(field(st, "linked") == 1 && field(st, "boards") == 2 && field(st, "board") == 1 && field(st, "tiles") == 25, "approved: boards are listed, the first one opens");
        // connected or disconnected in 100% TMX: Bingo follows
        hook("token ");
        check(field(hook("key"), "linked") == 1, "connected in 100% TMX: connected here too");
        {
            const std::string keyFile = data + "bingo.dat", away = data + "bingo.away";
            MoveFileA(keyFile.c_str(), away.c_str());
            check(field(hook("key"), "linked") == 0, "disconnected there: here too");
            MoveFileA(away.c_str(), keyFile.c_str());
            st = hook("key");
            for (int k = 0; k < 6; k++) st = hook("pump");
            check(field(st, "linked") == 1 && field(st, "boards") == 2, "and back, with its boards");
        }
        std::string raw;
        check(tmx::readFile(data + "bingo.dat", raw) && !raw.empty() && raw.find("key-1") == std::string::npos, "the key is saved encrypted");
        bool leaked = chost::logs.find("key-1") != std::string::npos;
        for (const auto& kv : chost::settings) leaked = leaked || kv.second.find("key-1") != std::string::npos;
        check(!leaked, "the key is in no log and no setting");
        for (const std::string& u : faketmx::state().urls) leaked = leaked || u.find("key-1") != std::string::npos;
        check(!leaked, "and never goes to TMX");
        frame("online", 3);
        hook("sel 3");
        frame("online", 2);
        frame("card", 2);

        // a finish on a board that takes times
        mapLoaded("OnlineUid1");
        check(field(hook("pump"), "hits") == 1 && fakesite::count("\"track\":false") == 1, "the map is a tile (asked without reporting the player as driving)");
        finish(25000);
        for (int i = 0; i < 3; i++) hook("pump");
        check(fakesite::state().mine[3] == 25000 && chost::toasts.back().title == "Tile taken", "the time is sent, the tile is mine");
        finish(26000);
        for (int i = 0; i < 4; i++) hook("pump");
        check(fakesite::state().mine[3] == 25000 && fakesite::count("\"time\":26000") == 0, "a slower run is not sent");
        // the site is busy: the time is kept
        fakesite::state().forceStatus = 429;
        finish(24000);
        for (int i = 0; i < 3; i++) hook("pump");
        check(fakesite::state().mine[3] == 25000 && (field(hook("state"), "finish") == 1 || field(hook("state"), "checks") == 1), "site busy: nothing lost");
        fakesite::state().forceStatus = 0;
        for (int i = 0; i < 4; i++) hook("retrynow");
        check(fakesite::state().mine[3] == 24000, "sent when the site answers again");
        // somebody takes a tile
        fakesite::state().thief = true;
        hook("reload");
        hook("pump");
        check(chost::toasts.back().title == "Hefest took your tile", "a lost tile is told");
        // a board that wants replays
        fakesite::state().verify = "any";
        fakesite::state().hitIdx = 9;
        mapLoaded("OnlineUid2");
        hook("pump");
        const int checks = fakesite::count("\"action\":\"check\"");
        finish(20000);
        for (int i = 0; i < 3; i++) hook("pump");
        check(fakesite::count("\"action\":\"check\"") == checks && chost::toasts.back().title == "Bingo tile", "replay board: no time is sent, the player is told to upload");
        hook("check 9");
        for (int i = 0; i < 2; i++) hook("pump");
        check(fakesite::count("\"action\":\"check\"") == checks + 1 && strField(hook("state"), "msg") == "No replay on TMX yet", "Check asks the site");
        // on a server: nothing
        const size_t reqs = fakesite::state().requests.size();
        mapLoaded("OnlineUid3", HORIZON_MODE_NET);
        finish(1000, HORIZON_MODE_NET);
        for (int i = 0; i < 3; i++) hook("pump");
        check(fakesite::state().requests.size() == reqs, "on a server the site is told nothing");
        menu();
        // a map of another game: TM Horizon starts that game, or says why not
        chost::bridgeStateValue = HORIZON_BRIDGE_SEARCHING;
        hook("playboard 24");
        const std::string om = strField(hook("state"), "msg");
        check(om == "Opening TM Horizon..." || om == "Needs TM Horizon", "a map of another game opens TM Horizon, or says that it is missing");
        const bool opened = om == "Opening TM Horizon...";
        chost::bridgeHandler = [](const std::string&, const std::string&, std::string* type, std::string* body) {
            *type = "application/json";
            *body = "{\"ok\":true}";
            return 200;
        };
        chost::bridgeCalls.clear();
        hook("pump");
        check(chost::bridgeCalls.empty(), "nothing is asked before TM Horizon is there");
        chost::bridgeStateValue = HORIZON_BRIDGE_CONNECTED;
        frame("online", 2);
        for (int i = 0; i < 3; i++) hook("pump");
        size_t starts = 0;
        for (const auto& c : chost::bridgeCalls) starts += c.path == "/v1/map/start" ? 1 : 0;
        check(starts == (opened ? 1u : 0u), "the map follows once, when TM Horizon is connected");
        static int answer;
        static std::string error;
        chost::bridgeHandler = [](const std::string&, const std::string&, std::string* type, std::string* body) {
            *type = "application/json";
            *body = answer == 200 ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"" + error + "\"}";
            return answer;
        };
        chost::bridgeCalls.clear();
        answer = 200;
        hook("playboard 24");
        frame("online", 2);
        check(chost::bridgeCalls.size() == 1 && chost::bridgeCalls[0].method == "POST" && chost::bridgeCalls[0].path == "/v1/map/start", "asks TM Horizon once");
        check(strField(hook("state"), "msg").rfind("Starting ", 0) == 0, "the other game starts");
        answer = 404;
        error = "This game is not installed";
        hook("playboard 24");
        frame("online", 2);
        check(strField(hook("state"), "msg").find(" is not installed") != std::string::npos, "says that the game is missing");
        error = "not found";
        hook("playboard 24");
        frame("online", 2);
        check(strField(hook("state"), "msg") == "Needs a newer TM Horizon", "an old TM Horizon");
        chost::bridgeHandler = nullptr;
        // boards made and entered in the game
        hook("form 1");
        frame("online", 3);
        hook("newboard 0");
        for (int i = 0; i < 3; i++) hook("pump");
        st = hook("state");
        check(field(st, "form") == 0 && field(st, "board") == 1 && strField(st, "boardid") == "p-new" && fakesite::count("\"verify\":\"game\"") == 1, "a new board opens at once");
        frame("online", 3);
        const size_t toasts = chost::toasts.size();
        hook("end");
        for (int i = 0; i < 4; i++) hook("pump");
        check(fakesite::count("\"action\":\"end\"") == 1 && chost::toasts.size() == toasts + 1 && chost::toasts.back().title.find(" is over") != std::string::npos && chost::toasts.back().text == "riolu wins",
              "its maker ends it: the result is said once");
        frame("online", 3);
        for (int i = 0; i < 3; i++) hook("pump");
        check(chost::toasts.size() == toasts + 1 && field(hook("state"), "board") == 1, "and the board stays on the page");
        frame("card", 2);
        check(field(hook("state"), "widget") == 1, "over: the widget goes back to the solo card");
        hook("nosolo");
        frame("card", 2);
        check(field(hook("state"), "widget") == 3, "without a solo card it shows the result");
        hook("form 2");
        frame("online", 3);
        hook("join https://100tmx.com/events/bingo/p-friend");
        for (int i = 0; i < 3; i++) hook("pump");
        check(strField(hook("state"), "boardid") == "p-friend" && chost::toasts.back().title == "You are in", "a friend's link: entered");
        hook("join p-teams");
        for (int i = 0; i < 2; i++) hook("pump");
        st = hook("state");
        check(field(st, "form") == 2 && field(st, "sides") == 2 && strField(st, "boardid") == "p-friend", "a board with teams: pick a side first");
        frame("online", 3);
        hook("join p-teams 1");
        for (int i = 0; i < 3; i++) hook("pump");
        st = hook("state");
        check(field(st, "form") == 0 && field(st, "sides") == 0 && strField(st, "boardid") == "p-teams", "side picked: entered");
        hook("newboard 2");
        for (int i = 0; i < 2; i++) hook("pump");
        check(field(hook("state"), "sides") == 2, "a new board with teams asks its maker too");
        hook("join p-gone");
        for (int i = 0; i < 2; i++) hook("pump");
        check(strField(hook("state"), "err") == "That board does not exist.", "a board that is gone: the site's words");
        fakesite::state().oldSite = true;
        hook("newboard 0");
        for (int i = 0; i < 2; i++) hook("pump");
        check(strField(hook("state"), "err") == "Use the website for this", "a site without this: told so");
        const int joins = fakesite::count("\"action\":\"join\"");
        hook("join https://evil.com/events/bingo/p-friend");
        hook("pump");
        check(fakesite::count("\"action\":\"join\"") == joins, "a link of another site is not taken");
        hook("form 0");
        // earlier runs: a time out of the player's autosaves takes its tile, once
        fakesite::state().oldSite = false;
        fakesite::state().verify = "game";
        fakesite::state().earlier = true;
        fakesite::state().mine.clear();
        hook("earlier FakeUid00000000000000001005 15000");
        hook("board b2");
        for (int i = 0; i < 6; i++) hook("pump");
        check(fakesite::count("\"idx\":5,\"time\":15000") == 1 && fakesite::state().mine[5] == 15000 && chost::toasts.back().title == "1 tile taken", "an earlier run takes its tile");
        hook("reload");
        for (int i = 0; i < 4; i++) hook("pump");
        check(fakesite::count("\"idx\":5,\"time\":15000") == 1, "and is sent once");
        fakesite::state().earlier = false;
        // started again: the widget has its board without the page being opened
        const std::string openId = strField(hook("state"), "boardid");
        menu();
        pShutdown();
        chost::panels.clear();
        check(pInit(&api) == 0 && field(hook("state"), "linked") == 1, "connected after a restart");
        hook("nosolo");
        hook("pump");
        check(field(hook("state"), "board") == 0, "nothing is asked while no window is on screen");
        frame("card", 2);
        for (int i = 0; i < 4; i++) hook("pump");
        frame("card", 2);
        st = hook("state");
        check(field(st, "board") == 1 && field(st, "widget") == 2 && strField(st, "boardid") == openId, "the widget loads the board from last time");
        // last time's board is over by now, another one runs
        menu();
        pShutdown();
        chost::panels.clear();
        chost::settings["Board"] = fakesite::state().ended = "p-new";
        pInit(&api);
        hook("nosolo");
        frame("card", 2);
        for (int i = 0; i < 4; i++) hook("pump");
        frame("card", 2);
        st = hook("state");
        check(field(st, "widget") == 2 && strField(st, "boardid") == "b1", "last time's board is over: the running one");
        // the key was removed on the website
        fakesite::state().token = "key-2";
        hook("reload");
        st = hook("pump");
        check(field(st, "linked") == 0 && strField(st, "err") == "Connect again" && GetFileAttributesA((data + "bingo.dat").c_str()) == INVALID_FILE_ATTRIBUTES, "refused key: forgotten, connect again");
        frame("online", 2);
        pSetEnabled(0);
        const size_t r2 = fakesite::state().requests.size();
        mapLoaded("OnlineUid1");
        finish(1000);
        check(fakesite::state().requests.size() == r2, "switched off: silent");
        pSetEnabled(1);
        menu();
        pShutdown();
    }
    ImGui::DestroyContext();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail;
}
