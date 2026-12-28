// Bingo - a Horizon Host plugin: a card of TMX maps, played in the game. Two ways to play:
//
// Solo: the plugin draws the card itself from random maps of the exchange (size, goal medal, difficulty, length,
// style). A finish that meets the goal takes the tile. Nothing leaves the PC but the map requests to TMX.
//
// Online: the boards of 100tmx.com. Boards are made and joined on the website; the plugin is connected once with a
// code (100tmx.com/link), shows the board live (holders, lines, standings) and starts its maps. On a board that takes
// times from the game ("trust", "game") a finish is sent at once, on the others the site looks for the replay on TMX
// ("Check"). The site decides about every tile, the plugin only asks.
//
// Play goes the way of the TMX Browser: ESWC, Sunrise and Original download the map and start it with play_map_file
// (out of a solo race too), TMNF/TMUF hand TMX's one-time tmtp link to the game, from the main menu.
//
// Only the player's own solo finishes count (HORIZON_EVENT_FINISH, solo mode): the host sends that event when the
// game itself says the run is finished, so a pause is never taken for one.
//
// Threads: everything here runs on the game thread; network answers are picked up in pump() once a frame.
#define HORIZON_PLUGIN_BUILD
#define IMGUI_DEFINE_MATH_OPERATORS
#include <windows.h>

#include <shellapi.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"
#include "ckui.h"
#include "widgethead.h"
#include "common/json.h"
#include "bingo_logic.h"
#include "earlier_runs.h"
#include "tmx_logic.h"
#include "tmx_net.h"
#include "token_store.h"

using tmx::Track;

namespace {

constexpr char kVersion[] = "0.1.0";
constexpr char kSiteHost[] = "100tmx.com";
constexpr char kSite[] = "https://100tmx.com";
// The site takes tiles only from programs that know a finish from a pause (its own mod learned that in 0.8.1).
constexpr char kSiteHeader[] = "x-tmx-mod: 1.0.0\r\n";
constexpr size_t kMaxTextures = 110; // a 10x10 board
constexpr int kMaxThumbsInFlight = 6;
constexpr size_t kThumbCacheFiles = 400;
constexpr uint64_t kBoardRefreshMs = 45000; // while the board is on screen
constexpr int kMaxCheckTries = 5;

const HorizonHostApi* g_host = nullptr;
bool g_enabled = false;
bool g_forever = true;
unsigned g_gen = 1;
std::string g_gameSite;
std::vector<std::string> g_sites;
tmx::Net g_net;     // the exchanges
tmx::Net g_siteNet; // 100tmx.com (requests at least 2.1 s apart, the site asks for 2 s)
std::string g_thumbDir;
bool g_openLinks = true; // off in tests

enum Kind { kPool, kThumb, kMap, kPlayLink, kSendLink, kDevice, kPoll, kBoards, kBoard, kHits, kCheck, kCreate, kJoin, kUids, kEnd };
struct Pending {
    Kind kind = kPool;
    unsigned gen = 0;
    int id = 0;
    std::string site, name, key; // key: board id, map uid
    bool later = false;
    unsigned serial = 0;
};
std::unordered_map<uint64_t, Pending> g_pending;
uint64_t g_nextReq = 1;

struct Msg {
    std::string text;
    int kind = 0; // 0 info, 1 ok, 2 warn
    uint64_t at = 0;
} g_msg;

// ---- maps: download, start, "in the main menu"
bool g_mapBusy = false;
bool g_otherBusy = false; // TM Horizon is asked to start another game
int g_otherSerial = 0;
std::string g_otherSite;
bool g_seenOver = false; // the open board had ended when it was last read
bool g_endAsk = false; // "End this board?"
struct Later {
    bool active = false, ready = false, leave = false, left = false;
    std::string site;
    Track t;
    std::string file;
} g_later;
struct Start {
    int frames = 0;
    std::string file, name;
} g_start;
int g_links = 0;
std::string g_lastFile, g_lastUrl;

// ---- the running map
struct Running {
    std::string uid, name;
    bingo::Medals medals;
} g_map;

// ---- solo
struct Setup {
    int size = 5, goal = bingo::kFinish;
    tmx::Form form;
    std::string site;
} g_setup;
bingo::SoloCard g_solo;
struct Draw { // a card (or a swap) being drawn
    bool active = false;
    bool plain = false; // the last try, without dates
    int waiting = 0, asked = 0;
    int swapIdx = -1;
    unsigned serial = 0;
    std::vector<std::vector<Track>> pools;
    std::string netErr;
} g_draw;
unsigned g_serial = 0;
bool g_showSetup = false;
int g_selSolo = -1, g_selBoard = -1;
uint64_t g_icon = 0; // the module's picture, for the widget
bool g_iconTried = false;
int g_pick = 0; // the tile clicked in the widget: its TMX id, 0 none
uint64_t g_lastTick = 0, g_lastSave = 0;
bool g_soloDirty = false;
bingo::Rng g_rng;

// ---- online
std::string g_token;
struct Connecting {
    bool active = false;
    bingo::Device d;
    uint64_t nextPoll = 0, until = 0;
} g_conn;
std::vector<bingo::BoardInfo> g_boards;
bool g_boardsKnown = false, g_haveBoard = false, g_boardForce = false, g_loadingBoard = false;
uint64_t g_boardsAt = 0, g_boardAt = 0, g_drawnOnline = 0;
uint64_t g_widgetAt = 0; // the widget was last on screen
int g_widgetShows = 0; // 0 no card, 1 solo, 2 a running board, 3 the result of one that is over
std::string g_boardId, g_onlineErr;
bingo::Board g_board;
std::string g_hitsUid;
std::vector<bingo::Hit> g_hits;
uint64_t g_hitsRetry = 0;
int g_hitsTries = 0;
struct Finish {
    bool active = false;
    std::string uid, name;
    int time = 0;
} g_finish;
struct Check {
    std::string board, name;
    int idx = -1, time = -1, tries = 0;
    uint64_t at = 0; // not before
    bool sent = false, byHand = false;
    bool earlier = false; // out of an old replay: told once for all of them
};
std::vector<Check> g_checks;
std::unordered_map<std::string, std::string> g_uids; // "site:id" of a board's tile -> the map's uid
std::set<std::string> g_earlierSent;                 // "board:idx:time"
std::string g_uidsAsked;                             // the board they were asked for
int g_earlierTaken = 0;
enum Form { kFormNone, kFormNew, kFormJoin };
int g_form = kFormNone; // shown instead of the board
struct MakeBoard {
    bingo::NewBoard b;
    bool allGames = false;
    char title[64] = "";
} g_new;
char g_joinText[200] = "";
std::string g_joinId; // the board whose teams are to pick from
std::vector<bingo::Side> g_sides;

int g_mode = 0; // what the widget shows: 0 solo, 1 online

// ---- thumbnails (key: site + id)
struct Thumb {
    uint64_t tex = 0;
    int w = 0, h = 0;
};
tmx::Lru<Thumb> g_thumbs(kMaxTextures);
std::unordered_set<int> g_noThumb, g_thumbInflight;
struct Wanted {
    int key;
    std::string site;
    Track t;
};
std::vector<Wanted> g_wanted;
std::vector<uint64_t> g_deferred;
int g_frame = -1;
uint64_t g_thumbPause = 0;

// ---------------------------------------------------------------- helpers
uint64_t tickMs() { return GetTickCount64(); }
int64_t unixNow() { return static_cast<int64_t>(time(nullptr)); }

void logf(int level, const char* fmt, ...) {
    if (!g_host || !g_host->log) return;
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_host->log(g_host->plugin, level, "%s", buf);
}

void setMsg(const std::string& text, int kind) {
    g_msg.text = text;
    g_msg.kind = kind;
    g_msg.at = tickMs();
}

std::string dataFile(const char* name) { return std::string(g_host->data_folder(g_host->plugin)) + name; }
int thumbKey(const std::string& site, int id) {
    const int s = site == "tmnf" ? 0 : site == "tmuf" ? 1 : site == "tmn" ? 2 : site == "tms" ? 3 : 4;
    return id * 8 + s;
}
bool playable(const std::string& site) { return std::find(g_sites.begin(), g_sites.end(), site) != g_sites.end(); }
bool linked() { return !g_token.empty(); }
bool g_keyStored = false; // the key is in the file, so its end there ends it here
uint64_t g_keyAt = 0;

void openLink(const std::string& url) {
    if (!bingo::webLinkOk(url)) return;
    g_lastUrl = url;
    if (!g_openLinks) return;
    const std::wstring w(url.begin(), url.end()); // webLinkOk: plain ASCII or percent codes
    ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

uint64_t send(tmx::Net& net, Pending p, tmx::NetJob job) {
    const uint64_t key = g_nextReq++;
    p.gen = g_gen;
    g_pending[key] = p;
    job.id = key;
    net.submit(job);
    return key;
}
tmx::NetJob apiJob(const std::string& url, size_t maxBytes, bool follow = true) {
    tmx::NetJob j;
    j.url = url;
    j.maxBytes = maxBytes;
    j.follow = follow;
    return j;
}

// ---------------------------------------------------------------- starting maps (as in the TMX Browser)
std::string playBlock() {
    if (!g_host) return "Not ready";
    if (g_host->is_online && g_host->is_online()) return "Leave the server first";
    const int st = g_host->get_game_state ? g_host->get_game_state() : HORIZON_STATE_UNKNOWN;
    if (st == HORIZON_STATE_NET_RACE) return "Leave the server first";
    if (st == HORIZON_STATE_SOLO_RACE || st == HORIZON_STATE_END_RACE) return "Leave the race first";
    if (g_host->actions_allowed && !g_host->actions_allowed(g_host->plugin)) return "Run in progress";
    if (st != HORIZON_STATE_MAIN_MENU) return "Main menu only";
    return "";
}
bool canLeaveRace() {
    if (!g_host || !g_host->return_to_menu) return false;
    if (g_host->is_online && g_host->is_online()) return false;
    const int st = g_host->get_game_state ? g_host->get_game_state() : HORIZON_STATE_UNKNOWN;
    if (st != HORIZON_STATE_SOLO_RACE && st != HORIZON_STATE_END_RACE) return false;
    return !g_host->actions_allowed || g_host->actions_allowed(g_host->plugin);
}

void askPlayLink(const std::string& site, const Track& t) {
    Pending p;
    p.kind = kPlayLink;
    p.id = t.id;
    p.name = t.name;
    g_mapBusy = true;
    setMsg("Opening...", 0);
    send(g_net, p, apiJob(tmx::playUrl(site, t.id), 64 * 1024, false));
}

void download(const std::string& site, const Track& t, bool later) {
    Pending p;
    p.kind = kMap;
    p.id = t.id;
    p.site = site;
    p.name = t.name;
    p.later = later;
    g_mapBusy = true;
    setMsg("Downloading...", 0);
    send(g_net, p, apiJob(tmx::gbxUrl(site, t.id), tmx::kMaxMapBytes));
}

// A tile of another game: TM Horizon fetches its map and starts that game (POST /v1/map/start on the host's bridge).
const char* gameName(const std::string& site) {
    return site == "tmo" ? "Original" : site == "tms" ? "Sunrise" : site == "tmn" ? "Nations ESWC" : site == "tmuf" ? "United Forever" : "Nations Forever";
}
bool launcherThere() {
    return ck::abiAtLeast(g_host, 3) && g_host->bridge_request && g_host->bridge_state && g_host->bridge_state() == HORIZON_BRIDGE_CONNECTED;
}
void HORIZON_CALL otherGameAnswer(void* user, int32_t status, const char*, const void* body, uint32_t len) {
    if (static_cast<int>(reinterpret_cast<intptr_t>(user)) != g_otherSerial || !g_host) return;
    g_otherBusy = false;
    if (status == 200) {
        setMsg(std::string("Starting ") + gameName(g_otherSite) + "...", 1);
        return;
    }
    horizon::Json j;
    std::string bad, error;
    if (body && horizon::JsonParser::parse(std::string(static_cast<const char*>(body), len), j, bad) && j.get("error")) error = j.get("error")->asString();
    logf(HORIZON_LOG_INFO, "starting another game -> %d %s", status, error.c_str());
    setMsg(status == 404 && error != "not found" ? std::string(gameName(g_otherSite)) + " is not installed"
           : status == 404                       ? "Needs a newer TM Horizon"
           : status == 429                       ? "Already starting"
                                                 : "Could not start the game",
           2);
}
// TM Horizon is closed: its own link opens it, and the map follows once it is connected (tickOther).
struct OtherWait {
    bool active = false;
    std::string site;
    Track t;
    uint64_t until = 0;
} g_otherWait;
constexpr uint64_t kOpenLauncherMs = 60000;
#pragma comment(lib, "advapi32.lib") // the registry
bool launcherInstalled() {
    static uint64_t asked = 0;
    static bool there = false;
    if (asked && tickMs() - asked < 5000) return there;
    asked = tickMs() | 1;
    HKEY k = nullptr;
    there = RegOpenKeyExW(HKEY_CLASSES_ROOT, L"tmhub\\shell\\open\\command", 0, KEY_READ, &k) == ERROR_SUCCESS;
    if (k) RegCloseKey(k);
    return there;
}
void playOther(const std::string& site, const Track& t) {
    if (!launcherThere()) {
        if (!ck::abiAtLeast(g_host, 3) || !g_host->bridge_state || g_host->bridge_state() == HORIZON_BRIDGE_OFF || !launcherInstalled()) {
            setMsg("Needs TM Horizon", 2);
            return;
        }
        g_otherWait.active = true;
        g_otherWait.site = site;
        g_otherWait.t = t;
        g_otherWait.until = tickMs() + kOpenLauncherMs;
        setMsg("Opening TM Horizon...", 0);
        // the page of that game: a link without a target is an error there
        const std::string id = site == "tmo" ? "tm-original" : site == "tms" ? "tm-sunrise" : site == "tmn" ? "tmn-eswc" : site == "tmuf" ? "tmuf" : "tmnf";
        g_lastUrl = "tmhub://game/" + id;
        if (g_openLinks) ShellExecuteA(nullptr, "open", g_lastUrl.c_str(), nullptr, nullptr, SW_SHOWNOACTIVATE);
        return;
    }
    g_otherWait.active = false;
    if (g_otherBusy) return;
    g_otherBusy = true;
    g_otherSite = site;
    setMsg("Asking TM Horizon...", 0);
    const std::string body = "{\"site\":\"" + site + "\",\"id\":" + std::to_string(t.id) + "}";
    if (g_host->bridge_request(g_host->plugin, "POST", "/v1/map/start", body.data(), static_cast<uint32_t>(body.size()), &otherGameAnswer,
                               reinterpret_cast<void*>(static_cast<intptr_t>(++g_otherSerial))) != HORIZON_OK) {
        g_otherBusy = false;
        setMsg("Could not start the game", 2);
    }
}

void tickOther() {
    if (!g_otherWait.active) return;
    if (launcherThere()) {
        const OtherWait w = g_otherWait;
        playOther(w.site, w.t);
    } else if (tickMs() > g_otherWait.until) {
        g_otherWait.active = false;
        setMsg("TM Horizon did not answer", 2);
    }
}

// Play now, out of the running solo race, or as soon as the player is in the main menu.
void play(const std::string& site, const Track& t) {
    if (!playable(site)) {
        playOther(site, t);
        return;
    }
    if (g_mapBusy) {
        setMsg("Busy", 2);
        return;
    }
    if (playBlock().empty()) {
        g_later = Later();
        if (g_forever) askPlayLink(site, t);
        else download(site, t, false);
        return;
    }
    g_later = Later();
    g_later.active = true;
    g_later.site = site;
    g_later.t = t;
    g_later.leave = canLeaveRace();
    if (g_forever) {
        g_later.ready = true;
        setMsg("", 0);
    } else {
        download(site, t, true);
    }
}

void scheduleStart(const std::string& file, const std::string& name) {
    g_start.frames = 2; // "Loading map" is on screen first: the game rescans its map list
    g_start.file = file;
    g_start.name = name;
    setMsg("Loading map...", 0);
}
void runStart() {
    const std::string file = g_start.file, name = g_start.name;
    g_start = Start();
    const std::string block = playBlock();
    if (!block.empty()) {
        setMsg(block, 2);
        return;
    }
    const HorizonResult r = g_host->play_map_file(g_host->plugin, file.c_str(), 0);
    logf(HORIZON_LOG_INFO, "play_map_file -> %d", r);
    const std::string text = tmx::playResultText(r);
    setMsg(text, r == HORIZON_OK ? 1 : 2);
    if (r != HORIZON_OK) ck::toast(g_host, HORIZON_TOAST_WARN, "Map not started", text.c_str());
}

void handleMap(const Pending& p, const tmx::NetResult& res) {
    g_mapBusy = false;
    std::string err = tmx::netErrorText(res.r.status);
    if (err.empty()) tmx::checkMapFile(res.r.body.data(), res.r.body.size(), err);
    std::string path;
    if (err.empty()) {
        const HorizonGameInfo* gi = g_host->game_info();
        path = tmx::downloadFolder(g_forever, gi && gi->user_folder ? gi->user_folder : "", gi && gi->game_folder ? gi->game_folder : "") +
               tmx::mapFileName(p.name, p.id);
        if (!tmx::createDirs(path) || !tmx::writeFile(path, res.r.body.data(), res.r.body.size())) err = "Could not save the map";
    }
    if (!err.empty()) {
        setMsg(err, 2);
        if (p.later) g_later = Later();
        return;
    }
    g_lastFile = path;
    if (p.later) {
        if (g_later.active && g_later.t.id == p.id) {
            g_later.file = path;
            g_later.ready = true;
            setMsg("", 0);
        }
        return;
    }
    const std::string block = playBlock();
    if (!block.empty()) setMsg(block, 2);
    else scheduleStart(path, p.name);
}

void handlePlayLink(const Pending& p, const tmx::NetResult& res) {
    g_mapBusy = false;
    const int st = res.r.status;
    if ((st == 301 || st == 302 || st == 303 || st == 307) && tmx::tmtpLinkOk(res.r.location)) {
        const std::string block = playBlock();
        if (!block.empty()) {
            setMsg(block, 2);
            return;
        }
        Pending q;
        q.kind = kSendLink;
        q.name = p.name;
        tmx::NetJob j;
        j.sendLink = res.r.location;
        j.window = tmx::gameWindow(g_host->device ? g_host->device() : nullptr);
        g_mapBusy = true;
        send(g_net, q, j);
        return;
    }
    const std::string err = tmx::netErrorText(st);
    setMsg(err.empty() || st < 300 ? std::string("No play link from TMX") : err, 2);
}

uint64_t g_menuSince = 0;
constexpr uint64_t kMenuSettleMs = 600;
void pumpStart() {
    if (g_start.frames > 0 && --g_start.frames == 0) runStart();
    if (!g_later.active || !g_later.ready) return;
    if (g_later.leave && !g_later.left && canLeaveRace()) {
        g_later.left = true;
        const HorizonResult r = g_host->return_to_menu(g_host->plugin);
        logf(HORIZON_LOG_INFO, "leaving the race for the next map -> %d", r);
        setMsg(r == HORIZON_OK ? "Leaving the race..." : "Leave the race first", r == HORIZON_OK ? 0 : 2);
    }
    if (!playBlock().empty()) g_menuSince = tickMs();
    if (g_forever && g_later.left && tickMs() - g_menuSince < kMenuSettleMs) return; // the menu opens first
    if (!g_mapBusy && g_start.frames == 0 && playBlock().empty()) {
        const Later l = g_later;
        g_later = Later();
        if (g_forever) askPlayLink(l.site, l.t);
        else scheduleStart(l.file, l.t.name);
    }
}

// ---------------------------------------------------------------- solo
void saveSolo() {
    g_soloDirty = false;
    g_lastSave = tickMs();
    if (!g_solo.active) return;
    const std::string text = bingo::soloToJson(g_solo);
    if (!tmx::writeFile(dataFile("solo.json"), text.data(), text.size())) logf(HORIZON_LOG_WARN, "could not write solo.json");
}
void loadSolo() {
    std::string text;
    g_solo = bingo::SoloCard();
    if (!tmx::readFile(dataFile("solo.json"), text)) return;
    if (!bingo::soloFromJson(text, g_solo) || !playable(g_solo.site)) {
        g_solo = bingo::SoloCard();
        logf(HORIZON_LOG_WARN, "solo.json could not be read, no card");
    }
}
void saveSetup() {
    const auto set = [](const char* k, int v) { g_host->set_int(g_host->plugin, k, v); };
    set("SoloSize", g_setup.size);
    set("SoloGoal", g_setup.goal);
    set("SoloDifficulty", g_setup.form.difficulty);
    set("SoloLength", g_setup.form.length);
    set("SoloStyles", static_cast<int>(g_setup.form.tagMask));
    g_host->set_string(g_host->plugin, "SoloSite", g_setup.site.c_str());
}
void loadSetup() {
    const auto get = [](const char* k, int f, int mn, int mx) { return std::max(mn, std::min(mx, g_host->get_int(g_host->plugin, k, f))); };
    g_setup = Setup();
    g_setup.size = get("SoloSize", 5, 3, 5);
    g_setup.goal = get("SoloGoal", bingo::kFinish, 0, bingo::kGoalCount - 1);
    g_setup.form.difficulty = get("SoloDifficulty", -1, -1, 3);
    g_setup.form.length = get("SoloLength", 2, 0, tmx::kLengthCount - 1);
    g_setup.form.tagMask = static_cast<uint32_t>(g_host->get_int(g_host->plugin, "SoloStyles", 0));
    g_setup.site = ck::getString(g_host, "SoloSite", "");
    if (!playable(g_setup.site)) g_setup.site = g_gameSite;
}

void askPool(bool dated) {
    Pending p;
    p.kind = kPool;
    p.serial = g_draw.serial;
    const std::string& site = g_draw.swapIdx >= 0 ? g_solo.site : g_setup.site;
    const std::string before = dated ? tmx::randomDate(site, g_rng.next(), unixNow()) : std::string();
    g_draw.waiting++;
    g_draw.asked++;
    send(g_net, p, apiJob(tmx::apiRandomUrl(site, g_setup.form, before) + "&primarytype=0", tmx::kMaxJsonBytes));
}

// A new card: one request per row, each for the maps up to another random day.
void drawSolo() {
    g_draw = Draw();
    g_draw.active = true;
    g_draw.serial = ++g_serial;
    setMsg("", 0);
    for (int i = 0; i < g_setup.size; i++) askPool(true);
}

void applySwap(int idx, const Track& t) {
    bingo::SoloTile& tile = g_solo.tiles[static_cast<size_t>(idx)];
    tile = bingo::SoloTile();
    tile.t = t;
    saveSolo();
    setMsg("", 0);
}
void swapTile(int idx) {
    if (g_draw.active || idx < 0 || static_cast<size_t>(idx) >= g_solo.tiles.size() || g_solo.tiles[static_cast<size_t>(idx)].done) return;
    if (!g_solo.spares.empty()) {
        const Track t = g_solo.spares.back();
        g_solo.spares.pop_back();
        applySwap(idx, t);
        return;
    }
    g_draw = Draw();
    g_draw.active = true;
    g_draw.swapIdx = idx;
    g_draw.serial = ++g_serial;
    askPool(true);
}

void finishDraw() {
    const bool swap = g_draw.swapIdx >= 0;
    std::vector<int> without;
    if (swap)
        for (const bingo::SoloTile& t : g_solo.tiles) without.push_back(t.t.id);
    const size_t cells = swap ? 1 : static_cast<size_t>(g_setup.size) * static_cast<size_t>(g_setup.size);
    std::vector<Track> maps = bingo::pickMaps(g_draw.pools, cells + 10, g_rng, without);
    if (maps.size() < cells) {
        if (!g_draw.plain) { // strict filters: a random day may have nothing before it
            g_draw.plain = true;
            askPool(false);
            return;
        }
        setMsg(!g_draw.netErr.empty() ? g_draw.netErr : "Too few maps with these filters", 2);
        g_draw = Draw();
        return;
    }
    const int idx = g_draw.swapIdx;
    g_draw = Draw();
    if (swap) {
        g_solo.spares.assign(maps.begin() + 1, maps.end());
        applySwap(idx, maps[0]);
        return;
    }
    bingo::SoloCard c;
    c.active = true;
    c.site = g_setup.site;
    c.size = g_setup.size;
    c.goal = g_setup.goal;
    for (size_t i = 0; i < cells; i++) {
        bingo::SoloTile t;
        t.t = maps[i];
        c.tiles.push_back(t);
    }
    c.spares.assign(maps.begin() + static_cast<std::ptrdiff_t>(cells), maps.end());
    g_solo = c;
    g_selSolo = -1;
    g_showSetup = false;
    g_mode = 0;
    g_host->set_int(g_host->plugin, "Mode", g_mode);
    saveSolo();
    logf(HORIZON_LOG_INFO, "new card: %dx%d, goal %s, %s", c.size, c.size, bingo::kGoals[c.goal], tmx::siteHost(c.site).c_str());
}

void handlePool(const Pending& p, const tmx::NetResult& res) {
    if (!g_draw.active || p.serial != g_draw.serial) return;
    g_draw.waiting--;
    const std::string err = tmx::netErrorText(res.r.status);
    if (!err.empty()) {
        g_draw.netErr = err;
    } else {
        std::vector<Track> v;
        bool more = false;
        int last = 0;
        std::string perr;
        if (tmx::parseApiTracks(res.r.body, 0, v, more, last, perr)) {
            v.erase(std::remove_if(v.begin(), v.end(), [](const Track& t) { return t.authorTime <= 0; }), v.end());
            g_draw.pools.push_back(std::move(v));
        } else {
            g_draw.netErr = perr;
        }
    }
    if (g_draw.waiting <= 0) finishDraw();
}

void soloFinish(int timeMs) {
    const bingo::SoloHit h = bingo::finishSolo(g_solo, g_map.uid, g_map.medals, timeMs);
    if (h.idx < 0) return;
    const std::string line = g_map.name + "  " + ck::fmtTime(timeMs);
    if (!h.taken) {
        if (h.better) saveSolo();
        else if (!g_solo.tiles[static_cast<size_t>(h.idx)].done)
            ck::toast(g_host, HORIZON_TOAST_INFO, (std::string(bingo::kGoals[g_solo.goal]) + " missed").c_str(),
                      ("Goal " + ck::fmtTime(bingo::goalTime(g_solo.goal, g_map.medals))).c_str());
        return;
    }
    saveSolo();
    if (h.full) ck::toast(g_host, HORIZON_TOAST_OK, "Card full", ("Driven " + bingo::driven(g_solo.fullAtMs)).c_str(), HZ_ICON_TROPHY);
    else if (h.firstBingo) ck::toast(g_host, HORIZON_TOAST_OK, "Bingo!", ("Driven " + bingo::driven(g_solo.bingoAtMs)).c_str(), HZ_ICON_TROPHY);
    else ck::toast(g_host, HORIZON_TOAST_OK, h.newLines > 0 ? "Another line" : "Tile taken", line.c_str(), HZ_ICON_CHECK);
}

void tickSolo() {
    const uint64_t now = tickMs();
    const uint64_t dt = g_lastTick ? std::min<uint64_t>(now - g_lastTick, 250) : 0;
    g_lastTick = now;
    if (!g_solo.active || g_solo.fullAtMs >= 0) return;
    if (bingo::tileByUid(g_solo, g_map.uid) >= 0 && g_host->get_game_state() == HORIZON_STATE_SOLO_RACE) {
        g_solo.drivenMs += static_cast<int64_t>(dt);
        g_soloDirty = g_soloDirty || dt > 0;
    }
    if (g_soloDirty && now - g_lastSave > 30000) saveSolo();
}

// ---------------------------------------------------------------- online
void siteSend(Pending p, const std::string& path, const std::string& body, bool withToken = true) {
    tmx::NetJob j;
    j.site = true;
    j.url = std::string(kSite) + path;
    j.maxBytes = tmx::kMaxJsonBytes;
    j.body = body;
    j.headers = kSiteHeader;
    if (withToken) j.headers += "Authorization: Bearer " + g_token + "\r\n";
    send(g_siteNet, p, j);
}
std::string quoted(const std::string& s) {
    std::string o;
    horizon::jsonQuote(o, s);
    return o;
}
bool inFlight(Kind k) {
    for (const auto& kv : g_pending)
        if (kv.second.kind == k) return true;
    return false;
}

void clearOnline() {
    g_boards.clear();
    g_boardsKnown = g_haveBoard = g_boardForce = g_loadingBoard = false;
    g_boardsAt = g_boardAt = 0;
    g_board = bingo::Board();
    g_hits.clear();
    g_hitsUid.clear();
    g_hitsTries = 0;
    g_finish = Finish();
    g_checks.clear();
    g_selBoard = -1;
    g_onlineErr.clear();
    g_form = kFormNone;
    g_sides.clear();
    g_joinId.clear();
    g_uidsAsked.clear();
    g_earlierSent.clear();
    g_earlierTaken = 0;
}
void unlinkSite(const char* why) {
    if (bingo::loadToken() == g_token) bingo::forgetToken(); // not a newer one from the other module
    g_token.clear();
    g_keyStored = false;
    clearOnline();
    g_onlineErr = why;
    logf(HORIZON_LOG_INFO, "100tmx.com: not connected any more");
}
// The site no longer knows the key (removed on the website): forget it, ask the player to connect again.
bool refused(const tmx::NetResult& res) {
    if (res.r.status != 401) return false;
    if (linked()) {
        unlinkSite("Connect again");
        ck::toast(g_host, HORIZON_TOAST_WARN, "Bingo", "100tmx.com: connect again");
    }
    return true;
}
std::string siteText(const tmx::NetResult& res) {
    std::string t = res.r.status > 0 ? bingo::siteError(res.r.body) : std::string();
    if (t.empty()) { // the shared texts are about TMX, this is the other site
        t = tmx::netErrorText(res.r.status);
        if (const size_t at = t.find("TMX"); at != std::string::npos) t.replace(at, 3, "100tmx.com");
    }
    return t.empty() ? std::string("No answer from 100tmx.com") : t;
}

void connect() {
    if (g_conn.active || inFlight(kDevice)) return;
    g_onlineErr.clear();
    Pending p;
    p.kind = kDevice;
    const HorizonGameInfo* gi = g_host->game_info();
    siteSend(p, "/api/game/device", "{\"label\":" + quoted(std::string("Horizon Client") + (gi && gi->game_name ? std::string(", ") + gi->game_name : std::string())) + "}", false);
}
bool over(const bingo::BoardInfo& b) { return b.endsAt > 0 && b.endsAt <= unixNow(); }
void askBoards() {
    if (!linked() || inFlight(kBoards)) return;
    Pending p;
    p.kind = kBoards;
    siteSend(p, "/api/game/bingo?ended=1", ""); // the ones that ended today too, for their result
    g_boardsAt = tickMs();
}
void askBoard() {
    if (!linked() || g_boardId.empty() || inFlight(kBoard)) return;
    Pending p;
    p.kind = kBoard;
    p.key = g_boardId;
    g_loadingBoard = !g_haveBoard;
    g_boardForce = false;
    g_boardAt = tickMs();
    siteSend(p, "/api/game/bingo?board=" + ck::urlEscape(g_boardId), "");
}
void openBoard(const std::string& id);
void makeBoard() {
    if (!linked() || inFlight(kCreate)) return;
    g_new.b.sites.clear();
    if (g_new.allGames) g_new.b.sites = {"tmnf", "tmuf", "tmn", "tms", "tmo"};
    else g_new.b.sites.push_back(g_gameSite);
    g_new.b.title = g_new.title;
    g_onlineErr.clear();
    Pending p;
    p.kind = kCreate;
    siteSend(p, "/api/game/bingo", bingo::createBody(g_new.b));
}
void joinBoard(const std::string& id, int team) {
    if (!linked() || id.empty() || inFlight(kJoin)) return;
    g_onlineErr.clear();
    Pending p;
    p.kind = kJoin;
    p.key = id;
    siteSend(p, "/api/game/bingo", bingo::joinBody(id, team));
}
// The answer to a new board or to entering one: open it, or let the player pick a side first.
void entered(Kind kind, const tmx::NetResult& res) {
    const bingo::Entered e = bingo::parseEntered(res.r.status, res.r.body);
    if (!e.ok) {
        g_onlineErr = siteText(res);
        if (g_onlineErr == "unknown action") g_onlineErr = "Use the website for this";
        logf(HORIZON_LOG_INFO, "%s: %s (HTTP %d)", kind == kCreate ? "new board" : "join", g_onlineErr.c_str(), res.r.status);
        return;
    }
    if (!e.joined) {
        g_form = kFormJoin;
        g_joinId = e.board;
        g_sides = e.sides;
        return;
    }
    g_form = kFormNone;
    g_sides.clear();
    g_joinId.clear();
    g_joinText[0] = 0;
    g_boardId.clear(); // opened again even if it was the one on screen
    openBoard(e.board);
    askBoards();
    g_hitsUid.clear(); // the running map may be on it
    g_hitsTries = 0;
    ck::toast(g_host, HORIZON_TOAST_OK, kind == kCreate ? "Board ready" : "You are in", kind == kCreate ? "Invite copies the link for your friends." : "");
    logf(HORIZON_LOG_INFO, "%s: %s", kind == kCreate ? "new board" : "joined", e.board.c_str());
}
void endBoard() {
    g_endAsk = false;
    if (!linked() || !g_haveBoard || inFlight(kEnd)) return;
    Pending p;
    p.kind = kEnd;
    siteSend(p, "/api/game/bingo", "{\"action\":\"end\",\"board\":" + quoted(g_board.info.id) + "}");
}
void openBoard(const std::string& id) {
    if (id == g_boardId && g_haveBoard) return;
    g_boardId = id;
    g_haveBoard = false;
    g_board = bingo::Board();
    g_selBoard = -1;
    g_endAsk = false;
    g_host->set_string(g_host->plugin, "Board", id.c_str());
    askBoard();
}
// Which boards is the running map a tile of? The site finds the map by its uid. "track": false: it only answers, the
// player does not show up there as driving the map.
void askHits(const std::string& uid) {
    if (!linked() || !bingo::uidOk(uid) || inFlight(kHits)) return;
    Pending p;
    p.kind = kHits;
    p.key = uid;
    g_hitsTries++;
    siteSend(p, "/api/game/now-playing", "{\"uid\":" + quoted(uid) + ",\"game\":" + quoted(g_gameSite) + ",\"state\":\"driving\",\"track\":false}");
}
void queueCheck(const std::string& board, int idx, int timeMs, const std::string& name, bool byHand) {
    for (Check& c : g_checks)
        if (c.board == board && c.idx == idx) {
            if (!c.sent && timeMs > 0 && (c.time <= 0 || timeMs < c.time)) c.time = timeMs;
            if (!c.sent || timeMs <= 0) return;
        }
    Check c;
    c.board = board;
    c.idx = idx;
    c.time = timeMs;
    c.name = name;
    c.byHand = byHand;
    g_checks.push_back(c);
}

void handleUids(const Pending& p, const tmx::NetResult& res) {
    std::vector<Track> v;
    bool more = false;
    int last = 0;
    std::string perr;
    if (res.r.status != 200 || !tmx::parseApiTracks(res.r.body, 0, v, more, last, perr)) {
        logf(HORIZON_LOG_WARN, "earlier runs: the maps of %s were not found (HTTP %d)", p.site.c_str(), res.r.status);
        return;
    }
    for (const Track& t : v)
        if (!t.uid.empty()) g_uids[p.site + ":" + std::to_string(t.id)] = t.uid;
}
// Boards where earlier runs count: the best times out of the player's own replays, for tiles they would take.
std::wstring wideText(const char* s) {
    const int n = s ? MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0) : 0;
    std::wstring w(static_cast<size_t>(n > 0 ? n : 1), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    w.pop_back();
    return w;
}
std::wstring autosaveFolder() {
    const HorizonGameInfo* gi = g_host->game_info();
    if (!gi) return std::wstring();
    if (g_forever) return gi->user_folder && *gi->user_folder ? wideText(gi->user_folder) + L"Tracks\\Replays\\Autosaves\\" : std::wstring();
    return gi->game_folder && *gi->game_folder ? wideText(gi->game_folder) + L"GameData\\Tracks\\Replays\\My Replays\\" : std::wstring(); // where the autosave plugin saves
}
void tickEarlier() {
    if (!g_haveBoard || !g_board.earlier || !g_board.takesTimes()) return;
    if (g_uidsAsked != g_board.info.id) {
        g_uidsAsked = g_board.info.id;
        const std::wstring folder = autosaveFolder();
        if (folder.empty()) return;
        bingo::startScan(folder);
        for (const std::string& site : g_sites) {
            std::string ids;
            for (const bingo::Tile& t : g_board.tiles)
                if (t.site == site && t.t.id > 0 && !g_uids.count(site + ":" + std::to_string(t.t.id))) ids += (ids.empty() ? "" : ",") + std::to_string(t.t.id);
            if (ids.empty()) continue;
            Pending p;
            p.kind = kUids;
            p.site = site;
            send(g_net, p, apiJob(tmx::apiIdsUrl(site, ids), tmx::kMaxJsonBytes));
        }
    }
    if (!bingo::scanDone()) return;
    for (const bingo::Tile& t : g_board.tiles) {
        const auto u = g_uids.find(t.site + ":" + std::to_string(t.t.id));
        if (u == g_uids.end()) continue;
        const int ms = bingo::earlierTime(u->second);
        if (ms <= 0 || (t.holder.held && t.holder.time > 0 && t.holder.time <= ms)) continue;
        if (!g_earlierSent.insert(g_board.info.id + ":" + std::to_string(t.idx) + ":" + std::to_string(ms)).second) continue;
        queueCheck(g_board.info.id, t.idx, ms, t.t.name, false);
        g_checks.back().earlier = g_checks.back().idx == t.idx && !g_checks.back().sent;
    }
}

// The finished map's boards are known: send the time where the board takes times, else say what to do.
void finishOnline() {
    if (!g_finish.active || g_hitsUid != g_finish.uid) return;
    const Finish f = g_finish;
    g_finish = Finish();
    bool upload = false;
    for (const bingo::Hit& h : g_hits) {
        if (h.holder.held && h.holder.time > 0 && h.holder.time <= f.time) {
            if (!h.holder.ours)
                ck::toast(g_host, HORIZON_TOAST_INFO, "Tile not taken", (h.holder.name + " has " + ck::fmtTime(h.holder.time)).c_str());
            continue;
        }
        if (h.takesTimes) queueCheck(h.board, h.idx, f.time, f.name, false);
        else upload = true;
    }
    if (upload) ck::toast(g_host, HORIZON_TOAST_INFO, "Bingo tile", "Upload the replay, then press Check");
}

void handleSite(const Pending& p, const tmx::NetResult& res) {
    const int st = res.r.status;
    if (p.kind == kDevice) {
        if (st == 200 && bingo::parseDevice(res.r.body, g_conn.d)) {
            g_conn.active = true;
            g_conn.nextPoll = tickMs() + static_cast<uint64_t>(g_conn.d.interval) * 1000;
            g_conn.until = tickMs() + static_cast<uint64_t>(g_conn.d.expiresIn) * 1000;
        } else {
            g_onlineErr = siteText(res);
        }
        return;
    }
    if (p.kind == kPoll) {
        if (!g_conn.active || p.key != g_conn.d.deviceCode) return;
        g_conn.nextPoll = tickMs() + static_cast<uint64_t>(g_conn.d.interval) * 1000;
        std::string token;
        const std::string s = st == 200 ? bingo::parsePoll(res.r.body, token) : std::string();
        if (s == "approved") {
            g_conn = Connecting();
            g_token = token;
            g_keyStored = bingo::saveToken(token);
            if (!g_keyStored) logf(HORIZON_LOG_WARN, "could not save the 100tmx.com key, connected for this session only");
            clearOnline();
            ck::toast(g_host, HORIZON_TOAST_OK, "Connected", kSiteHost);
            askBoards();
        } else if (!s.empty() && s != "pending") {
            g_conn = Connecting();
            g_onlineErr = "The code has expired";
        }
        return;
    }
    if (refused(res)) return;
    if (p.kind == kCreate || p.kind == kJoin) {
        entered(p.kind, res);
        return;
    }
    if (p.kind == kEnd) {
        if (st != 200) g_onlineErr = siteText(res) == "unknown action" ? std::string("Use the website for this") : siteText(res);
        logf(HORIZON_LOG_INFO, "end the board: HTTP %d", st);
        askBoard();
        return;
    }
    if (p.kind == kBoards) {
        if (st != 200 || !bingo::parseBoards(res.r.body, g_boards)) {
            g_onlineErr = siteText(res);
            return;
        }
        const bool first = !g_boardsKnown;
        g_boardsKnown = true;
        g_onlineErr.clear();
        bool known = false;
        // after a start: the board from last time, unless it is over and another one runs (the running ones come first)
        for (const bingo::BoardInfo& b : g_boards) known = known || (b.id == g_boardId && !(first && !g_haveBoard && over(b) && !over(g_boards[0])));
        if (!known && inFlight(kBoard)) {
            // just made or entered, and this list was asked for before that
        } else if (!known) {
            g_boardId.clear();
            g_haveBoard = false;
            if (!g_boards.empty()) openBoard(g_boards[0].id); // the running ones come first
        } else if (!g_haveBoard) {
            askBoard();
        }
    } else if (p.kind == kBoard) {
        g_loadingBoard = false;
        if (p.key != g_boardId) return;
        bingo::Board b;
        if (st != 200 || !bingo::parseBoard(res.r.body, b)) {
            g_onlineErr = siteText(res);
            return;
        }
        g_onlineErr.clear();
        if (g_haveBoard)
            for (int i : bingo::lostTiles(g_board, b)) {
                const bingo::Tile& t = b.tiles[static_cast<size_t>(i)];
                ck::toast(g_host, HORIZON_TOAST_WARN, (t.holder.name + " took your tile").c_str(), (t.t.name + "  " + ck::fmtTime(t.holder.time)).c_str());
            }
        if (over(b.info) && g_haveBoard && !g_seenOver) ck::toast(g_host, HORIZON_TOAST_INFO, (b.info.title + " is over").c_str(), bingo::resultLine(b).c_str());
        g_seenOver = over(b.info);
        g_board = b;
        g_haveBoard = true;
    } else if (p.kind == kHits) {
        std::vector<bingo::Hit> hits;
        if (st == 200 && bingo::parseHits(res.r.body, hits)) {
            if (p.key == g_map.uid || (g_finish.active && p.key == g_finish.uid)) {
                g_hits = hits;
                g_hitsUid = p.key;
                g_hitsTries = 0;
            }
        } else {
            g_hitsRetry = tickMs() + 10000;
        }
        finishOnline();
    } else if (p.kind == kCheck) {
        for (size_t i = 0; i < g_checks.size(); i++) {
            Check& c = g_checks[i];
            if (!c.sent || c.board != p.key || c.idx != p.id) continue;
            // busy, asked too soon or no connection: the time is kept and sent again
            if ((st == 429 || st <= 0 || st >= 500) && ++c.tries < kMaxCheckTries) {
                c.sent = false;
                c.at = tickMs() + 11000;
                return;
            }
            const bingo::CheckAnswer a = bingo::parseCheck(st, res.r.body);
            if (c.earlier) {
                g_earlierTaken += a.captured ? 1 : 0;
                logf(HORIZON_LOG_INFO, "earlier run, tile %d of %s: %s (HTTP %d)", c.idx, c.board.c_str(), a.text.c_str(), st);
                g_checks.erase(g_checks.begin() + static_cast<std::ptrdiff_t>(i));
                bool more = false;
                for (const Check& o : g_checks) more = more || o.earlier;
                if (!more) {
                    if (g_earlierTaken > 0)
                        ck::toast(g_host, HORIZON_TOAST_OK, (std::to_string(g_earlierTaken) + (g_earlierTaken == 1 ? " tile taken" : " tiles taken")).c_str(), "With your earlier replays", HZ_ICON_CHECK);
                    g_earlierTaken = 0;
                    g_boardForce = g_boardForce || p.key == g_boardId;
                }
                break;
            }
            const std::string line = c.name + (a.captured && a.time > 0 ? "  " + ck::fmtTime(a.time) : std::string());
            if (a.captured) ck::toast(g_host, HORIZON_TOAST_OK, a.text.c_str(), line.c_str(), HZ_ICON_CHECK);
            else if (c.byHand || !a.ok || a.text == "Not faster") ck::toast(g_host, a.ok ? HORIZON_TOAST_INFO : HORIZON_TOAST_WARN, a.text.c_str(), line.c_str());
            if (c.byHand) setMsg(a.text, a.captured ? 1 : 2);
            logf(HORIZON_LOG_INFO, "tile %d of %s: %s (HTTP %d)", c.idx, c.board.c_str(), a.text.c_str(), st);
            g_checks.erase(g_checks.begin() + static_cast<std::ptrdiff_t>(i));
            if (a.ok) {
                g_boardForce = g_boardForce || p.key == g_boardId;
                g_hitsUid.clear(); // the holder may have changed: asked again
            }
            break;
        }
    }
}

void tickOnline() {
    const uint64_t now = tickMs();
    if (g_conn.active) {
        if (now > g_conn.until) {
            g_conn = Connecting();
            g_onlineErr = "The code has expired";
        } else if (now >= g_conn.nextPoll && !inFlight(kPoll)) {
            Pending p;
            p.kind = kPoll;
            p.key = g_conn.d.deviceCode;
            siteSend(p, "/api/game/device/poll", "{\"deviceCode\":" + quoted(g_conn.d.deviceCode) + "}", false);
        }
    }
    if (!linked()) return;
    if (g_finish.active) {
        if (g_hitsUid == g_finish.uid) {
            finishOnline();
        } else if (now >= g_hitsRetry && !inFlight(kHits)) {
            if (g_hitsTries < kMaxCheckTries) {
                askHits(g_finish.uid);
            } else {
                g_finish = Finish();
                ck::toast(g_host, HORIZON_TOAST_WARN, "Bingo", "100tmx.com did not answer, press Check on the tile");
            }
        }
    }
    // the running map; not for players without a board
    if (!g_finish.active && !g_map.uid.empty() && g_hitsUid != g_map.uid && g_hitsTries < 3 && now >= g_hitsRetry && (!g_boardsKnown || !g_boards.empty()))
        askHits(g_map.uid);
    if (!inFlight(kCheck))
        for (Check& c : g_checks)
            if (!c.sent && now >= c.at) {
                Pending p;
                p.kind = kCheck;
                p.key = c.board;
                p.id = c.idx;
                c.sent = true;
                siteSend(p, "/api/game/bingo", "{\"action\":\"check\",\"board\":" + quoted(c.board) + ",\"idx\":" + std::to_string(c.idx) +
                                                   (c.time > 0 ? ",\"time\":" + std::to_string(c.time) : std::string()) + "}");
                break;
            }
    tickEarlier();
    // the widget is on screen and the page was not open yet: it needs the board too
    if (!g_boardsKnown && g_widgetAt && now - g_widgetAt < 3000 && !inFlight(kBoards) && (!g_boardsAt || now - g_boardsAt > 15000)) askBoards();
    const bool shown = g_drawnOnline && now - g_drawnOnline < 3000;
    if (g_haveBoard && !inFlight(kBoard) && (g_boardForce || (shown && now - g_boardAt > kBoardRefreshMs))) askBoard();
}

// ---------------------------------------------------------------- answers, once a frame
void handleThumb(const Pending& p, tmx::NetResult& res) {
    g_thumbInflight.erase(p.id);
    if (res.r.status == 429 || res.r.status == -2) {
        g_thumbPause = tickMs() + 3000;
        return;
    }
    const uint64_t tex = res.decoded ? g_host->create_texture_rgba(g_host->plugin, static_cast<uint32_t>(res.w), static_cast<uint32_t>(res.h), res.rgba.data()) : 0;
    if (!tex) {
        g_noThumb.insert(p.id);
        return;
    }
    std::vector<Thumb> evicted;
    g_thumbs.put(p.id, Thumb{tex, res.w, res.h}, &evicted);
    for (const Thumb& e : evicted) g_deferred.push_back(e.tex);
}

// Bingo and 100% TMX share the key: connected or disconnected in one of them (or in another game), the other follows.
void syncKey() {
    if (tickMs() < g_keyAt) return;
    g_keyAt = tickMs() + 2000;
    if (linked()) {
        if (g_keyStored && !bingo::tokenStored()) unlinkSite("");
        return;
    }
    const std::string token = bingo::loadToken();
    if (token.empty()) return;
    g_token = token;
    g_keyStored = true;
    g_conn = Connecting();
    clearOnline();
    g_onlineErr.clear();
    askBoards();
    logf(HORIZON_LOG_INFO, "100tmx.com: connected, with the key that is already on this PC");
}
void pump() {
    if (!g_host || !g_enabled) return;
    syncKey();
    if (!g_iconTried) {
        g_iconTried = true;
        g_icon = widgethead::loadIcon(g_host, &g_iconTried);
    }
    for (tmx::Net* net : {&g_net, &g_siteNet}) {
        tmx::NetResult res;
        while (net->poll(res)) {
            auto it = g_pending.find(res.id);
            if (it == g_pending.end()) continue;
            const Pending p = std::move(it->second);
            g_pending.erase(it);
            if (p.gen != g_gen) continue;
            switch (p.kind) {
            case kPool: handlePool(p, res); break;
            case kUids: handleUids(p, res); break;
            case kThumb: handleThumb(p, res); break;
            case kMap: handleMap(p, res); break;
            case kPlayLink: handlePlayLink(p, res); break;
            case kSendLink:
                g_mapBusy = false;
                if (res.r.status == 200) {
                    g_links++;
                    setMsg("Opened in the game", 1);
                } else {
                    setMsg("Game did not answer", 2);
                }
                break;
            default: handleSite(p, res); break;
            }
        }
    }
    pumpStart();
    tickOther();
    tickSolo();
    tickOnline();
}

// ---------------------------------------------------------------- pictures
void releaseTex(uint64_t tex) {
    if (tex && g_host && g_host->release_texture) g_host->release_texture(g_host->plugin, tex);
}
void beginFrame() {
    const int f = ImGui::GetFrameCount();
    if (f == g_frame) return;
    g_frame = f;
    for (uint64_t t : g_deferred) releaseTex(t);
    g_deferred.clear();
    g_wanted.clear();
}
void pumpThumbs() {
    if (tickMs() < g_thumbPause) return;
    for (const Wanted& w : g_wanted) {
        if (static_cast<int>(g_thumbInflight.size()) >= kMaxThumbsInFlight) break;
        if (g_thumbInflight.count(w.key) || g_thumbs.peek(w.key) || g_noThumb.count(w.key)) continue;
        Pending p;
        p.kind = kThumb;
        p.id = w.key;
        tmx::NetJob j;
        j.lane = tmx::Lane::Image;
        j.url = tmx::imageUrl(w.site, w.t);
        j.maxBytes = tmx::kMaxThumbBytes;
        j.decode = true;
        if (!g_thumbDir.empty()) j.cacheFile = g_thumbDir + tmx::thumbCacheName(w.site, w.t.id);
        send(g_net, p, j);
        g_thumbInflight.insert(w.key);
    }
    g_wanted.clear();
}

// ---------------------------------------------------------------- drawing
float S() { return ck::uiScale(g_host); }

ImU32 rgb(int64_t c, float a) {
    return ImGui::GetColorU32(ImVec4(static_cast<float>(c >> 16 & 255) / 255.0f, static_cast<float>(c >> 8 & 255) / 255.0f, static_cast<float>(c & 255) / 255.0f, a));
}
ImVec4 holderColour(const ck::Palette& pal, const bingo::Holder& h) {
    if (h.colour < 0) return h.ours ? pal.ok : pal.warn;
    return ImVec4(static_cast<float>(h.colour >> 16 & 255) / 255.0f, static_cast<float>(h.colour >> 8 & 255) / 255.0f, static_cast<float>(h.colour & 255) / 255.0f, 1.0f);
}

std::string fitText(ImFont* f, float fs, const std::string& text, float maxW) {
    if (ck::textSize(f, fs, text).x <= maxW) return text;
    std::string t = text;
    while (!t.empty()) {
        do t.pop_back();
        while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80);
        if (ck::textSize(f, fs, t + "..").x <= maxW) return t + "..";
    }
    return std::string();
}

struct Cell {
    const Track* t = nullptr;
    const std::string* site = nullptr;
    bool held = false, current = false, faint = false; // faint: not a map for this game
    ImVec4 colour;
    std::string foot; // the time under the name
};

void drawPicture(ImDrawList* dl, const Cell& c, ImVec2 p, ImVec2 size) {
    const int key = thumbKey(*c.site, c.t->id);
    if (const Thumb* th = g_thumbs.get(key)) {
        const float aspect = static_cast<float>(th->w) / static_cast<float>(th->h), target = size.x / size.y;
        ImVec2 a(0, 0), b(1, 1);
        if (aspect > target) {
            a.x = (1.0f - target / aspect) * 0.5f;
            b.x = 1.0f - a.x;
        } else {
            a.y = (1.0f - aspect / target) * 0.5f;
            b.y = 1.0f - a.y;
        }
        dl->AddImage(static_cast<ImTextureID>(th->tex), p, p + size, a, b, c.faint ? IM_COL32(110, 110, 110, 255) : IM_COL32_WHITE);
        return;
    }
    if (tmx::knownSite(*c.site) && c.t->thumbnail && !g_noThumb.count(key) && !g_thumbInflight.count(key)) g_wanted.push_back(Wanted{key, *c.site, *c.t});
}

// The page's card. Returns the clicked tile or -1.
int drawCells(const ck::Palette& pal, const std::vector<Cell>& cells, int size, const std::vector<bingo::Line>& lines, float side, int selected) {
    const float s = S();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float gap = std::max(1.0f, (size > 6 ? 3.0f : 5.0f) * s);
    const float cw = std::floor((side - gap * static_cast<float>(size - 1)) / static_cast<float>(size));
    ImFont* f = ck::font(g_host, ck::kFontSmall);
    const float fs = ImGui::GetFontSize() * (size > 6 ? 0.72f : 0.82f);
    int clicked = -1;
    for (size_t i = 0; i < cells.size(); i++) {
        const Cell& c = cells[i];
        const ImVec2 p(p0.x + static_cast<float>(static_cast<int>(i) % size) * (cw + gap), p0.y + static_cast<float>(static_cast<int>(i) / size) * (cw + gap));
        const ImVec2 q = p + ImVec2(cw, cw);
        bool hot = false;
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::InvisibleButton("tile", ImVec2(cw, cw))) clicked = static_cast<int>(i);
        hot = ImGui::IsItemHovered();
        if (hot && ImGui::BeginTooltip()) {
            ImGui::TextUnformatted(c.t->name.c_str());
            if (!c.foot.empty()) ImGui::TextUnformatted(c.foot.c_str());
            ImGui::EndTooltip();
        }
        ImGui::PopID();
        dl->AddRectFilled(p, q, ck::u32(pal.bg2));
        dl->PushClipRect(p, q, true);
        drawPicture(dl, c, p, ImVec2(cw, cw));
        if (c.held) dl->AddRectFilled(p, q, ck::u32(c.colour, 0.38f));
        const float pad = 4.0f * s, lh = fs * 1.2f;
        const bool two = !c.foot.empty() && cw >= 66.0f * s;
        const float bar = pad * 1.5f + lh * (two ? 2.0f : 1.0f);
        if (cw >= 40.0f * s) {
            dl->AddRectFilledMultiColor(ImVec2(p.x, q.y - bar - 14.0f * s), ImVec2(q.x, q.y - bar), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 165), IM_COL32(0, 0, 0, 165));
            dl->AddRectFilled(ImVec2(p.x, q.y - bar), q, IM_COL32(0, 0, 0, 165));
            ck::text(dl, f, fs, ImVec2(p.x + pad, q.y - bar + pad * 0.5f), IM_COL32(255, 255, 255, c.faint ? 150 : 255), fitText(f, fs, c.t->name, cw - pad * 2.0f));
            if (two) ck::text(dl, f, fs, ImVec2(p.x + pad, q.y - bar + pad * 0.5f + lh), IM_COL32(210, 210, 210, 230), fitText(f, fs, c.foot, cw - pad * 2.0f));
        }
        dl->PopClipRect();
        if (c.held) dl->AddRect(p, q, ck::u32(c.colour), 0.0f, 0, 2.5f * s);
        if (c.current) dl->AddRect(p, q, IM_COL32(255, 255, 255, 255), 0.0f, 0, std::max(1.5f, 2.0f * s));
        if (hot || selected == static_cast<int>(i)) dl->AddRect(p, q, ck::u32(pal.accent), 0.0f, 0, 2.0f * s);
    }
    for (const bingo::Line& l : lines) {
        const auto centre = [&](int i) {
            return ImVec2(p0.x + static_cast<float>(i % size) * (cw + gap) + cw * 0.5f, p0.y + static_cast<float>(i / size) * (cw + gap) + cw * 0.5f);
        };
        ImVec2 a = centre(l.cells.front()), b = centre(l.cells.back());
        const ImVec2 d((b.x - a.x) * 0.5f / static_cast<float>(l.cells.size() - 1), (b.y - a.y) * 0.5f / static_cast<float>(l.cells.size() - 1));
        a = a - d * 0.7f;
        b = b + d * 0.7f;
        const float w = 5.0f * s;
        dl->AddLine(a, b, IM_COL32(0, 0, 0, 120), w + 2.0f * s);
        dl->AddLine(a, b, l.colour >= 0 ? rgb(l.colour, 0.95f) : ck::u32(pal.ok, 0.95f), w);
    }
    ImGui::SetCursorScreenPos(p0);
    const float full = cw * static_cast<float>(size) + gap * static_cast<float>(size - 1);
    ImGui::Dummy(ImVec2(full, full));
    return clicked;
}

void infoRow(const ck::Palette& pal, const char* label, const std::string& value) {
    ImGui::PushStyleColor(ImGuiCol_Text, pal.muted);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine(110.0f * S());
    ImGui::TextUnformatted(value.c_str());
}
void colouredText(const ImVec4& c, const std::string& t) {
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::TextWrapped("%s", t.c_str());
    ImGui::PopStyleColor();
}
void msgLine(const ck::Palette& pal) {
    if (g_msg.text.empty() || (tickMs() - g_msg.at > 20000 && g_msg.kind != 0)) return;
    colouredText(g_msg.kind == 1 ? pal.ok : g_msg.kind == 2 ? pal.warn : pal.muted, g_msg.text);
}

void playButton(const ck::Look& L, const ck::Palette& pal, const std::string& site, const Track& t, float width = 0) {
    const float w = width > 0 ? width : 120.0f * S();
    if (!playable(site)) {
        colouredText(pal.muted, std::string("Plays in ") + gameName(site));
        ImGui::BeginDisabled(g_otherBusy || g_otherWait.active);
        if (ck::button(L, "Start", ImVec2(w, 0), true)) playOther(site, t);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", launcherThere() ? "Starts the other game with this map." : "Opens TM Horizon, which starts the other game.");
        ImGui::SameLine();
        if (ck::button(L, "TMX page", ImVec2(w, 0))) openLink(tmx::trackUrl(site, t.id));
        return;
    }
    if (g_later.active && g_later.t.id == t.id) {
        if (ck::button(L, "Cancel", ImVec2(w, 0))) {
            g_later = Later();
            setMsg("", 0);
        }
        return;
    }
    const std::string off = playBlock();
    const bool leave = !off.empty() && canLeaveRace();
    ImGui::BeginDisabled(g_mapBusy);
    if (ck::button(L, off.empty() || leave ? "Play" : "Play later", ImVec2(w, 0), true)) play(site, t);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (leave) ImGui::SetTooltip("Leaves the race.");
        else if (!off.empty()) ImGui::SetTooltip("Starts in the main menu.");
    }
}
void playState(const ck::Palette& pal, const Track& t) {
    if (g_later.active && g_later.t.id == t.id) colouredText(pal.muted, g_later.leave ? "Starting..." : "Plays in the main menu");
    msgLine(pal);
}

// Grid left, the picked tile right; one below the other on a narrow page.
struct Layout {
    bool wide;
    float side;
};
Layout layout() {
    const float s = S();
    const ImVec2 a = ImGui::GetContentRegionAvail();
    Layout l;
    l.wide = a.x > 500.0f * s;
    l.side = l.wide ? std::min(a.x - 240.0f * s, std::max(300.0f * s, a.y - 4.0f * s)) : a.x;
    l.side = std::max(120.0f * s, std::min(l.side, 900.0f * s));
    return l;
}

// The next button stays in this row if it fits.
void sameRow(const char* label) {
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(label).x + 44.0f * S()) ImGui::NewLine();
}

// ---- solo page
// The game has the quick settings; every other rule is on the website.
void moreRules(const ck::Palette& pal, const ck::Look& L) {
    ImGui::Dummy(ImVec2(0, 10.0f * S()));
    ck::hint(pal, "More rules, map mixes and proofs: build the board on 100tmx.com, it then shows up under Online.");
    if (ck::button(L, "Website", ImVec2(120.0f * S(), 0))) openLink(std::string(kSite) + "/events/bingo/new");
}

void drawSetup(const ck::Palette& pal, const ck::Look& L) {
    const float s = S();
    const float w = std::min(ImGui::GetContentRegionAvail().x, 520.0f * s);
    bool changed = false;
    const auto label = [&](const char* t) {
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text2);
        ImGui::TextUnformatted(t);
        ImGui::PopStyleColor();
        ImGui::SameLine(110.0f * s);
    };
    const float cw = w - 110.0f * s;
    if (g_sites.size() > 1) {
        label("Maps from");
        const char* names[4] = {};
        int n = 0, sel = 0;
        for (const std::string& site : g_sites) {
            if (n == 4) break;
            if (site == g_setup.site) sel = n;
            names[n++] = tmx::siteLabel(site);
        }
        const int k = ck::segmented(L, "##site", names, n, sel, ImGui::GetFrameHeight());
        if (k != sel && k >= 0 && k < n) {
            g_setup.site = g_sites[static_cast<size_t>(k)];
            changed = true;
        }
    }
    {
        label("Size");
        static const char* const sizes[] = {"3 x 3", "4 x 4", "5 x 5"};
        const int k = ck::segmented(L, "##size", sizes, 3, g_setup.size - 3, ImGui::GetFrameHeight());
        if (k != g_setup.size - 3 && k >= 0 && k < 3) {
            g_setup.size = k + 3;
            changed = true;
        }
    }
    label("Goal");
    int k = ck::cycler(L, "##goal", bingo::kGoals, bingo::kGoalCount, g_setup.goal, cw);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes a tile.");
    if (k != g_setup.goal) {
        g_setup.goal = k;
        changed = true;
    }
    label("Length");
    const char* lens[8];
    const int nl = std::min(tmx::kLengthCount, 8);
    for (int i = 0; i < nl; i++) lens[i] = tmx::kLengths[i].label;
    k = ck::cycler(L, "##len", lens, nl, g_setup.form.length, cw);
    if (k != g_setup.form.length) {
        g_setup.form.length = k;
        changed = true;
    }
    label("Difficulty");
    const char* diffs[5] = {"Any difficulty", tmx::kDifficulties[0], tmx::kDifficulties[1], tmx::kDifficulties[2], tmx::kDifficulties[3]};
    k = ck::cycler(L, "##diff", diffs, 5, g_setup.form.difficulty + 1, cw);
    if (k != g_setup.form.difficulty + 1) {
        g_setup.form.difficulty = k - 1;
        changed = true;
    }
    label("Style");
    const char* styles[32];
    styles[0] = "Any style";
    int cur = 0;
    const int nt = std::min(tmx::kTagCount, 31);
    for (int i = 0; i < nt; i++) {
        styles[i + 1] = tmx::kTags[i].name;
        if (g_setup.form.tagMask == (1u << tmx::kTags[i].id)) cur = i + 1;
    }
    k = ck::cycler(L, "##style", styles, nt + 1, cur, cw);
    if (k != cur) {
        g_setup.form.tagMask = k <= 0 ? 0u : 1u << tmx::kTags[k - 1].id;
        changed = true;
    }
    if (changed) saveSetup();

    ImGui::Dummy(ImVec2(0, 6.0f * s));
    if (g_draw.active && g_draw.swapIdx < 0) {
        ImGui::AlignTextToFramePadding();
        colouredText(pal.muted, "Drawing maps " + std::to_string(g_draw.asked - g_draw.waiting) + "/" + std::to_string(g_draw.asked));
        return;
    }
    if (ck::button(L, "New card", ImVec2(120.0f * s, 0), true)) drawSolo();
    if (g_solo.active) {
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Replaces your card.");
        ImGui::SameLine();
        if (ck::button(L, "Back", ImVec2(90.0f * s, 0))) g_showSetup = false;
    }
    msgLine(pal);
    moreRules(pal, L);
}

void soloCells(const ck::Palette& pal, std::vector<Cell>& v) {
    for (const bingo::SoloTile& t : g_solo.tiles) {
        Cell c;
        c.t = &t.t;
        c.site = &g_solo.site;
        c.held = t.done;
        c.colour = pal.ok;
        c.current = !g_map.uid.empty() && t.t.uid == g_map.uid;
        c.foot = ck::fmtTime(t.done ? t.time : t.t.authorTime);
        v.push_back(c);
    }
}

void drawSoloScore(const ck::Palette& pal, const ck::Look& L) {
    const float s = S();
    const bingo::SoloScore sc = bingo::score(g_solo);
    ck::titleItem(L, (std::to_string(sc.points) + (sc.points == 1 ? " point" : " points")).c_str());
    infoRow(pal, "Goal", bingo::kGoals[g_solo.goal]);
    infoRow(pal, "Tiles", std::to_string(sc.tiles) + " / " + std::to_string(g_solo.tiles.size()));
    infoRow(pal, "Lines", std::to_string(sc.lines));
    infoRow(pal, "Driven", bingo::driven(g_solo.drivenMs));
    if (g_solo.bingoAtMs >= 0) infoRow(pal, "Bingo after", bingo::driven(g_solo.bingoAtMs));
    if (g_solo.fullAtMs >= 0) infoRow(pal, "Full after", bingo::driven(g_solo.fullAtMs));
    ImGui::Dummy(ImVec2(0, 4.0f * s));
    if (ck::button(L, "New card", ImVec2(120.0f * s, 0))) {
        g_showSetup = true;
        setMsg("", 0);
    }
}

void drawSoloTile(const ck::Palette& pal, const ck::Look& L) {
    const float s = S();
    const bingo::SoloTile& t = g_solo.tiles[static_cast<size_t>(g_selSolo)];
    ck::titleItem(L, t.t.name.c_str());
    infoRow(pal, "Author", t.t.author);
    infoRow(pal, "Author time", ck::fmtTime(t.t.authorTime));
    if (!t.t.difficulty.empty()) infoRow(pal, "Difficulty", t.t.difficulty);
    if (!t.t.environment.empty() && g_solo.site == "tmuf") infoRow(pal, "Environment", t.t.environment);
    if (t.done) infoRow(pal, "Your time", ck::fmtTime(t.time));
    ImGui::Dummy(ImVec2(0, 4.0f * s));
    playButton(L, pal, g_solo.site, t.t);
    if (!t.done) {
        ImGui::SameLine();
        ImGui::BeginDisabled(g_draw.active);
        const bool swap = ck::button(L, "Swap", ImVec2(80.0f * s, 0));
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Another map for this tile.");
        if (swap) {
            swapTile(g_selSolo); // t may be replaced now
            return;
        }
    }
    playState(pal, t.t);
}

void HORIZON_CALL drawSoloPage(void*) {
    if (!g_enabled || !g_host) return;
    beginFrame();
    const ck::Palette pal = ck::palette(g_host);
    const ck::Look L = ck::look(g_host);
    if (!g_solo.active || g_showSetup) {
        drawSetup(pal, L);
    } else {
        g_mode = 0;
        const Layout l = layout();
        std::vector<Cell> cells;
        soloCells(pal, cells);
        const int k = drawCells(pal, cells, g_solo.size, bingo::fullLines(g_solo), l.side, g_selSolo);
        if (k >= 0) {
            g_selSolo = k;
            setMsg("", 0);
        }
        if (l.wide) ImGui::SameLine(0, 16.0f * S());
        else ImGui::Dummy(ImVec2(0, 8.0f * S()));
        ImGui::BeginGroup();
        // the picked tile first: its Play is in sight on a small page too
        const bool picked = g_selSolo >= 0 && static_cast<size_t>(g_selSolo) < g_solo.tiles.size();
        if (picked) {
            drawSoloTile(pal, L);
            ImGui::Dummy(ImVec2(0, 10.0f * S()));
        }
        drawSoloScore(pal, L);
        if (!picked) {
            ImGui::Dummy(ImVec2(0, 10.0f * S()));
            ck::hint(pal, "Pick a tile");
            msgLine(pal);
        }
        ImGui::EndGroup();
    }
    pumpThumbs();
    pump();
}

// ---- online page
void boardCells(const ck::Palette& pal, std::vector<Cell>& v) {
    for (const bingo::Tile& t : g_board.tiles) {
        Cell c;
        c.t = &t.t;
        c.site = &t.site;
        c.held = t.holder.held;
        c.colour = holderColour(pal, t.holder);
        c.faint = !playable(t.site);
        c.foot = t.holder.held ? ck::fmtTime(t.holder.time) + "  " + t.holder.name : t.t.authorTime > 0 ? ck::fmtTime(t.t.authorTime) : std::string();
        v.push_back(c);
    }
    if (g_hitsUid == g_map.uid && !g_map.uid.empty())
        for (const bingo::Hit& h : g_hits)
            if (h.board == g_board.info.id && static_cast<size_t>(h.idx) < v.size()) v[static_cast<size_t>(h.idx)].current = true;
}

void drawConnect(const ck::Palette& pal, const ck::Look& L) {
    const float s = S();
    if (!g_conn.active) {
        ImGui::TextWrapped("Play with others on boards of 100tmx.com.");
        ImGui::Dummy(ImVec2(0, 4.0f * s));
        ImGui::BeginDisabled(inFlight(kDevice));
        if (ck::button(L, "Connect", ImVec2(120.0f * s, 0), true)) connect();
        ImGui::EndDisabled();
        if (!g_onlineErr.empty()) colouredText(pal.warn, g_onlineErr);
        return;
    }
    ImGui::TextWrapped("Enter this code on 100tmx.com/link:");
    ImFont* f = ck::font(L, ck::kFontDisplay);
    const float fs = ImGui::GetFontSize() * 2.6f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 ts = ck::textSize(f, fs, g_conn.d.userCode);
    ck::text(ImGui::GetWindowDrawList(), f, fs, p, ck::u32(pal.text), g_conn.d.userCode);
    ImGui::Dummy(ImVec2(ts.x, ts.y + 6.0f * s));
    if (ck::button(L, "Open", ImVec2(90.0f * s, 0), true)) openLink(g_conn.d.verifyUrl);
    ImGui::SameLine();
    if (ck::button(L, "Copy", ImVec2(90.0f * s, 0))) ImGui::SetClipboardText(g_conn.d.userCode.c_str());
    ImGui::SameLine();
    if (ck::button(L, "Cancel", ImVec2(90.0f * s, 0))) g_conn = Connecting();
    ck::hint(pal, "Waiting for the website...");
}

void formLabel(const ck::Palette& pal, const char* t) {
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, pal.text2);
    ImGui::TextUnformatted(t);
    ImGui::PopStyleColor();
    ImGui::SameLine(110.0f * S());
}

void drawNewBoard(const ck::Palette& pal, const ck::Look& L) {
    const float s = S();
    const float cw = std::min(ImGui::GetContentRegionAvail().x, 520.0f * s) - 110.0f * s;
    bingo::NewBoard& b = g_new.b;
    formLabel(pal, "Name");
    ImGui::SetNextItemWidth(cw);
    ImGui::InputTextWithHint("##title", "Optional", g_new.title, sizeof(g_new.title));
    formLabel(pal, "Maps from");
    static const char* const games[] = {"This game", "All games"};
    g_new.allGames = ck::segmented(L, "##games", games, 2, g_new.allGames ? 1 : 0, ImGui::GetFrameHeight()) == 1;
    formLabel(pal, "Size");
    static const char* const sizes[] = {"3 x 3", "4 x 4", "5 x 5"};
    b.size = 3 + std::min(2, std::max(0, ck::segmented(L, "##bsize", sizes, 3, b.size - 3, ImGui::GetFrameHeight())));
    formLabel(pal, "Takes a tile");
    static const char* const proof[] = {"Finish", "TMX replay"};
    b.gameTimes = ck::segmented(L, "##proof", proof, 2, b.gameTimes ? 0 : 1, ImGui::GetFrameHeight()) == 0;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Finish: the game sends your time.\nTMX replay: you upload it there.");
    if (b.gameTimes) {
        formLabel(pal, "Old replays");
        static const char* const old[] = {"Count", "Do not"};
        b.earlier = ck::segmented(L, "##old", old, 2, b.earlier ? 0 : 1, ImGui::GetFrameHeight()) == 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Your autosaves from before the board take tiles too.");
    }
    formLabel(pal, "Teams");
    static const char* const teams[] = {"None", "2", "3", "4"};
    const int t = ck::segmented(L, "##teams", teams, 4, b.teams < 2 ? 0 : b.teams - 1, ImGui::GetFrameHeight());
    b.teams = t <= 0 ? 0 : t + 1;
    formLabel(pal, "Open for");
    static const char* const spans[] = {"30 min", "1 h", "3 h", "1 day", "1 week"};
    static const int minutes[] = {30, 60, 180, 1440, 10080};
    int span = 0;
    while (span < 4 && minutes[span] < b.minutes) span++;
    span = ck::segmented(L, "##hours", spans, 5, span, ImGui::GetFrameHeight());
    b.minutes = minutes[std::min(4, std::max(0, span))];
    formLabel(pal, "Length");
    const char* lens[8];
    const int nl = std::min(bingo::kBoardLengthCount, 8);
    for (int i = 0; i < nl; i++) lens[i] = bingo::kBoardLengths[i].label;
    b.length = ck::cycler(L, "##blen", lens, nl, b.length, cw);
    formLabel(pal, "Difficulty");
    const char* diffs[5] = {"Any difficulty", tmx::kDifficulties[0], tmx::kDifficulties[1], tmx::kDifficulties[2], tmx::kDifficulties[3]};
    b.difficulty = ck::cycler(L, "##bdiff", diffs, 5, b.difficulty + 1, cw) - 1;
    ImGui::Dummy(ImVec2(0, 6.0f * s));
    const bool busy = inFlight(kCreate);
    ImGui::BeginDisabled(busy);
    if (ck::button(L, busy ? "Making" : "Create", ImVec2(120.0f * s, 0), true)) makeBoard();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ck::button(L, "Back", ImVec2(90.0f * s, 0))) g_form = kFormNone;
    moreRules(pal, L);
}

void drawJoin(const ck::Palette& pal, const ck::Look& L) {
    const float s = S();
    const bool busy = inFlight(kJoin);
    if (!g_sides.empty()) {
        ck::section(pal, "Pick a team");
        for (const bingo::Side& e : g_sides) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float fh = ImGui::GetFrameHeight();
            ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + 4.0f * s, p.y + fh), e.colour >= 0 ? rgb(e.colour, 1.0f) : ck::u32(pal.line));
            ImGui::Dummy(ImVec2(4.0f * s, fh));
            ImGui::SameLine();
            ImGui::PushID(e.team);
            ImGui::BeginDisabled(busy || e.full);
            if (ck::button(L, e.name.c_str(), ImVec2(200.0f * s, 0))) joinBoard(g_joinId, e.team);
            ImGui::EndDisabled();
            ImGui::PopID();
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            colouredText(pal.muted, e.full ? std::string("full") : std::to_string(e.players) + (e.players == 1 ? " player" : " players"));
        }
        ImGui::Dummy(ImVec2(0, 6.0f * s));
    } else {
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, 420.0f * s));
        bool go = ImGui::InputTextWithHint("##join", "Board link", g_joinText, sizeof(g_joinText), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::Dummy(ImVec2(0, 4.0f * s));
        const std::string id = bingo::boardIdFrom(g_joinText);
        ImGui::BeginDisabled(busy || id.empty());
        go = ck::button(L, busy ? "Joining" : "Join", ImVec2(120.0f * s, 0), true) || go;
        ImGui::EndDisabled();
        if (go && !busy && !id.empty()) joinBoard(id, 0);
        ImGui::SameLine();
        if (ck::button(L, "Paste", ImVec2(90.0f * s, 0))) {
            const char* c = ImGui::GetClipboardText();
            snprintf(g_joinText, sizeof(g_joinText), "%s", c ? c : "");
        }
        ImGui::SameLine();
    }
    if (ck::button(L, "Back", ImVec2(90.0f * s, 0))) {
        g_form = kFormNone;
        g_sides.clear();
    }
}

void drawStandings(const ck::Palette& pal, const std::vector<bingo::Standing>& v) {
    const float s = S();
    ImFont* f = ImGui::GetFont();
    const float fs = ImGui::GetFontSize(), w = std::min(ImGui::GetContentRegionAvail().x, 300.0f * s);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (const bingo::Standing& e : v) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const std::string pts = std::to_string(e.points);
        const float pw = ck::textSize(f, fs, pts).x;
        dl->AddRectFilled(ImVec2(p.x, p.y + 2.0f * s), ImVec2(p.x + 4.0f * s, p.y + fs), e.colour >= 0 ? rgb(e.colour, 1.0f) : ck::u32(pal.line));
        ck::text(dl, f, fs, ImVec2(p.x + 12.0f * s, p.y), ck::u32(e.mine ? pal.accent : pal.text), fitText(f, fs, std::to_string(e.place) + "  " + e.name, w - pw - 24.0f * s));
        ck::text(dl, f, fs, ImVec2(p.x + w - pw, p.y), ck::u32(pal.text2), pts);
        ImGui::Dummy(ImVec2(w, fs * 1.25f));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%d tiles, %d lines", e.tiles, e.lines);
    }
}

void drawBoardSide(const ck::Palette& pal, const ck::Look& L) {
    const float s = S();
    if (over(g_board.info)) {
        ck::titleItem(L, bingo::resultLine(g_board).c_str());
        ck::hint(pal, "This board is over.");
        ImGui::Dummy(ImVec2(0, 6.0f * s));
    } else if (g_endAsk) {
        ImGui::TextWrapped("End this board for everybody?");
        ImGui::BeginDisabled(inFlight(kEnd));
        if (ck::button(L, "Yes", ImVec2(80.0f * s, 0), true)) {
            endBoard();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ck::button(L, "No", ImVec2(80.0f * s, 0))) g_endAsk = false;
        ImGui::Dummy(ImVec2(0, 6.0f * s));
    } else if (g_selBoard >= 0 && static_cast<size_t>(g_selBoard) < g_board.tiles.size()) {
        const bingo::Tile& t = g_board.tiles[static_cast<size_t>(g_selBoard)];
        ck::titleItem(L, t.t.name.c_str());
        infoRow(pal, "Exchange", tmx::knownSite(t.site) ? tmx::siteLabel(t.site) : "?");
        if (t.t.authorTime > 0) infoRow(pal, "Author time", ck::fmtTime(t.t.authorTime));
        infoRow(pal, "Held by", t.holder.held ? t.holder.name : std::string("nobody"));
        if (t.holder.held && t.holder.time > 0) infoRow(pal, "Time", ck::fmtTime(t.holder.time));
        ImGui::Dummy(ImVec2(0, 4.0f * s));
        playButton(L, pal, t.site, t.t);
        bool waiting = false;
        for (const Check& c : g_checks) waiting = waiting || (c.board == g_board.info.id && c.idx == t.idx);
        if (g_board.verify != "game") { // that kind takes times from the game only
            ImGui::BeginDisabled(waiting);
            if (ck::button(L, waiting ? "Checking" : "Check", ImVec2(95.0f * s, 0))) queueCheck(g_board.info.id, t.idx, -1, t.t.name, true);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Looks for your replay on TMX.");
            ImGui::SameLine();
            if (ck::button(L, "Upload", ImVec2(85.0f * s, 0))) openLink(t.uploadUrl);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Opens TMX in the browser.");
        }
        playState(pal, t.t);
        ImGui::Dummy(ImVec2(0, 10.0f * s));
    }
    if (!g_board.teams.empty()) {
        ck::section(pal, "Teams");
        drawStandings(pal, g_board.teams);
        ImGui::Dummy(ImVec2(0, 6.0f * s));
    }
    if (!g_board.players.empty()) {
        ck::section(pal, "Players");
        drawStandings(pal, g_board.players);
    }
}

void HORIZON_CALL drawOnlinePage(void*) {
    if (!g_enabled || !g_host) return;
    beginFrame();
    const float s = S();
    const ck::Palette pal = ck::palette(g_host);
    const ck::Look L = ck::look(g_host);
    if (!linked()) {
        drawConnect(pal, L);
        pump();
        return;
    }
    const uint64_t now = tickMs();
    g_drawnOnline = now;
    if (!inFlight(kBoards) && (!g_boardsAt || now - g_boardsAt > (g_boardsKnown ? 120000u : 15000u))) askBoards();

    if (g_form != kFormNone) {
        ck::titleItem(L, g_form == kFormNew ? "New board" : "Join a board");
        ImGui::Dummy(ImVec2(0, 4.0f * s));
        if (!g_onlineErr.empty()) colouredText(pal.warn, g_onlineErr);
        if (g_form == kFormNew) drawNewBoard(pal, L);
        else drawJoin(pal, L);
        pump();
        return;
    }
    if (g_boards.size() > 1) {
        std::vector<std::string> names;
        std::vector<const char*> ptr;
        int cur = 0;
        for (size_t i = 0; i < g_boards.size(); i++) {
            names.push_back(g_boards[i].title);
            if (g_boards[i].id == g_boardId) cur = static_cast<int>(i);
        }
        for (const std::string& n : names) ptr.push_back(n.c_str());
        const int k = ck::cycler(L, "##board", ptr.data(), static_cast<int>(ptr.size()), cur, 260.0f * s);
        if (k != cur && k >= 0) openBoard(g_boards[static_cast<size_t>(k)].id);
        ImGui::SameLine();
    } else if (g_haveBoard) {
        ImGui::AlignTextToFramePadding();
        ck::titleItem(L, g_board.info.title.c_str());
        ImGui::SameLine();
    }
    if (g_haveBoard && g_board.info.endsAt > 0) {
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, pal.muted);
        ImGui::TextUnformatted(bingo::timeLeft(g_board.info.endsAt - unixNow()).c_str());
        ImGui::PopStyleColor();
        sameRow("Invite");
    }
    if (g_haveBoard && !g_board.info.weekly && !over(g_board.info)) {
        if (ck::button(L, "Invite")) {
            ImGui::SetClipboardText(bingo::boardLink(g_board.info.id).c_str());
            ck::toast(g_host, HORIZON_TOAST_OK, "Link copied", "Send it to your friends.");
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copies the board's link.");
        if (g_board.info.owner) {
            sameRow("End");
            if (ck::button(L, "End")) g_endAsk = true;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ends the board and shows the result.");
        }
        sameRow("New board");
    }
    if (ck::button(L, "New board")) g_form = kFormNew;
    sameRow("Join");
    if (ck::button(L, "Join")) {
        g_form = kFormJoin;
        g_sides.clear();
    }
    sameRow("Website");
    if (ck::button(L, "Website")) openLink(std::string(kSite) + "/events/bingo");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("More kinds of boards.");
    sameRow("Reload");
    if (ck::button(L, "Reload")) {
        askBoards();
        if (g_haveBoard) g_boardForce = true;
    }
    sameRow("Disconnect");
    if (ck::button(L, "Disconnect")) {
        unlinkSite("");
        pump();
        return;
    }
    ImGui::Dummy(ImVec2(0, 4.0f * s));
    if (!g_onlineErr.empty()) colouredText(pal.warn, g_onlineErr);
    if (g_haveBoard) {
        g_mode = 1;
        const Layout l = layout();
        std::vector<Cell> cells;
        boardCells(pal, cells);
        const int k = drawCells(pal, cells, g_board.info.size, g_board.lines, l.side, g_selBoard);
        if (k >= 0) {
            g_selBoard = k;
            setMsg("", 0);
        }
        if (l.wide) ImGui::SameLine(0, 16.0f * s);
        else ImGui::Dummy(ImVec2(0, 8.0f * s));
        ImGui::BeginGroup();
        drawBoardSide(pal, L);
        ImGui::EndGroup();
    } else if (g_boardsKnown && g_boards.empty()) {
        ck::hint(pal, "No board yet. Make one, or join a friend's.");
    } else if (g_onlineErr.empty()) {
        ck::hint(pal, "Loading...");
    }
    pumpThumbs();
    pump();
}

// ---- widget: the card in small while driving
// The first letters of a map's name, for a tile without a picture.
std::string initials(const std::string& name) {
    std::string out;
    bool start = true;
    for (char c : name) {
        const bool word = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (word && start && out.size() < 2) out += c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
        start = !word;
    }
    return out;
}
// The widget's grid: map pictures, taken tiles in their colour, the running map in the accent. A click picks a tile.
void drawMini(const ck::Look& L, const ck::Palette& pal, const std::vector<Cell>& cells, int size, const std::vector<bingo::Line>& lines, float side) {
    const float s = S(), gap = std::max(2.0f, std::floor(3.0f * s));
    const float cw = std::floor((side - gap * static_cast<float>(size - 1)) / static_cast<float>(size));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImFont* f = ck::font(L, ck::kFontBody);
    const float fs = std::max(8.0f, ImGui::GetFontSize() * 0.8f), t = std::max(1.0f, std::floor(2.0f * s));
    for (size_t i = 0; i < cells.size(); i++) {
        const Cell& c = cells[i];
        const ImVec2 p(p0.x + static_cast<float>(static_cast<int>(i) % size) * (cw + gap), p0.y + static_cast<float>(static_cast<int>(i) / size) * (cw + gap));
        const ImVec2 q = p + ImVec2(cw, cw);
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::InvisibleButton("mini", ImVec2(cw, cw))) g_pick = g_pick == c.t->id ? 0 : c.t->id;
        const bool hot = ImGui::IsItemHovered();
        if (hot) ImGui::SetTooltip("%s", c.t->name.c_str());
        ImGui::PopID();
        dl->AddRectFilled(p, q, ck::u32(pal.surface3));
        if (!g_thumbs.peek(thumbKey(*c.site, c.t->id))) {
            // no picture (yet): the name in small print, on a tile too small for it the first letters
            const bool roomy = cw >= fs * 4.5f;
            const std::string in = roomy ? c.t->name : initials(c.t->name);
            const float pad = std::floor(4.0f * s), wrap = roomy ? cw - pad * 2.0f : 0.0f;
            const ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, wrap, in.c_str());
            const ImVec4 clip(p.x, p.y, q.x, q.y);
            if (!c.held)
                dl->AddText(f, fs, ImVec2(roomy ? p.x + pad : p.x + (cw - ts.x) * 0.5f, p.y + std::max(pad, (cw - ts.y) * 0.5f)), ck::u32(pal.muted), in.c_str(), nullptr, wrap, &clip);
        }
        drawPicture(dl, c, p, ImVec2(cw, cw));
        if (c.held) {
            dl->AddRectFilled(p, q, ck::u32(c.colour, 0.55f));
            dl->AddRect(p, q, ck::u32(c.colour), 0.0f, 0, t);
        }
        if (c.current) {
            dl->AddRect(p, q, IM_COL32(0, 0, 0, 200), 0.0f, 0, t * 2.0f);
            dl->AddRect(p - ImVec2(1, 1), q + ImVec2(1, 1), ck::u32(pal.accent), 0.0f, 0, t);
        }
        if (hot || g_pick == c.t->id) dl->AddRect(p, q, IM_COL32(255, 255, 255, hot && g_pick != c.t->id ? 150 : 255), 0.0f, 0, t);
    }
    for (const bingo::Line& l : lines) {
        const auto centre = [&](int i) {
            return ImVec2(p0.x + static_cast<float>(i % size) * (cw + gap) + cw * 0.5f, p0.y + static_cast<float>(i / size) * (cw + gap) + cw * 0.5f);
        };
        const ImVec2 a = centre(l.cells.front()), b = centre(l.cells.back());
        dl->AddLine(a, b, IM_COL32(0, 0, 0, 130), 5.0f * s);
        dl->AddLine(a, b, l.colour >= 0 ? rgb(l.colour, 0.95f) : IM_COL32(255, 255, 255, 230), 3.0f * s);
    }
    const float full = cw * static_cast<float>(size) + gap * static_cast<float>(size - 1);
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(full, full));
}

// Who is ahead: colour, name, points. The first five; the player's own line is always one of them.
void drawScores(const ck::Look& L, const ck::Palette& pal, const std::vector<bingo::Standing>& v, float side) {
    if (v.empty()) return;
    const float fs = ImGui::GetFontSize(), small = fs * 0.88f, row = std::floor(fs * 1.35f), bar = std::max(3.0f, std::floor(fs * 0.22f));
    ImFont *body = ck::font(L, ck::kFontBody), *bold = ck::font(L, ck::kFontBold);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const size_t n = std::min<size_t>(v.size(), 5);
    size_t own = 0;
    while (own < v.size() && !v[own].mine) own++;
    ImGui::Dummy(ImVec2(side, 2.0f));
    for (size_t i = 0; i < n; i++) {
        const bingo::Standing& e = v[i + 1 == n && own < v.size() && own >= n ? own : i];
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const std::string pts = std::to_string(e.points);
        const float uw = ck::textSize(body, small, " pts").x, pw = ck::textSize(bold, fs, pts).x;
        dl->AddRectFilled(ImVec2(p.x, p.y + 2.0f), ImVec2(p.x + bar, p.y + row - 3.0f), e.colour >= 0 ? rgb(e.colour, 1.0f) : ck::u32(pal.muted));
        const float x = p.x + bar + fs * 0.45f;
        ImFont* nf = e.mine ? bold : body;
        ck::text(dl, nf, fs, ImVec2(x, p.y), ck::u32(e.mine ? pal.text : pal.text2), fitText(nf, fs, e.name, p.x + side - uw - pw - fs * 0.5f - x));
        ck::text(dl, bold, fs, ImVec2(p.x + side - uw - pw, p.y), ck::u32(pal.text), pts);
        ck::text(dl, body, small, ImVec2(p.x + side - uw, p.y + (fs - small) * 0.8f), ck::u32(pal.muted), " pts");
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy(ImVec2(side, row));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%d tiles, %d lines", e.tiles, e.lines);
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + row));
    }
    ImGui::Dummy(ImVec2(side, 1.0f));
}

void HORIZON_CALL drawWidget(void*) {
    if (!g_enabled || !g_host) return;
    const HorizonImGuiFrame frame(g_host); // draws into a video's frame too
    beginFrame();
    const ck::Palette pal = ck::palette(g_host);
    ck::Look L = ck::look(g_host);
    const widgethead::CalmText calm;
    const float s = S(), fs = ImGui::GetFontSize(), small = fs * 0.88f;
    const bool ended = g_haveBoard && over(g_board.info);
    const bool online = g_haveBoard && ((g_mode == 1 && !ended) || !g_solo.active); // a board that is over: its result, but not over a solo card
    g_widgetAt = tickMs();
    g_widgetShows = online ? (ended ? 3 : 2) : g_solo.active ? 1 : 0;
    std::vector<Cell> cells;
    if (online) {
        if (!ended) g_drawnOnline = tickMs();
        boardCells(pal, cells);
    } else if (g_solo.active) {
        soloCells(pal, cells);
    }
    const int size = online ? g_board.info.size : g_solo.active ? g_solo.size : 5;
    // whole tiles: the title and the lines under the card end where the card ends
    const float gap = std::max(2.0f, std::floor(3.0f * s)), n = static_cast<float>(size);
    const float side = std::floor((210.0f * s - gap * (n - 1.0f)) / n) * n + gap * (n - 1.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = ck::font(L, ck::kFontBody);

    // the head: how long the board is open, alone what is taken
    std::string right;
    if (online && g_board.info.endsAt > 0) {
        right = bingo::timeLeft(g_board.info.endsAt - unixNow());
    } else if (!cells.empty()) {
        int taken = 0;
        for (const Cell& c : cells) taken += c.held ? 1 : 0;
        right = std::to_string(taken) + "/" + std::to_string(cells.size());
    }
    widgethead::draw(L, calm.ratio(), g_icon, "Bingo", side, right, ck::u32(pal.muted), false);
    if (cells.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ck::text(dl, body, small, p, ck::u32(pal.muted), linked() && !g_boardsKnown ? "Loading..." : "No card yet");
        ImGui::Dummy(ImVec2(side, small * 1.3f));
        return;
    }
    drawMini(L, pal, cells, size, online ? g_board.lines : bingo::fullLines(g_solo), side);
    if (online && ended) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ck::text(dl, ck::font(L, ck::kFontBold), fs, ImVec2(p.x, p.y + 2.0f * s), ck::u32(pal.text), fitText(ck::font(L, ck::kFontBold), fs, bingo::resultLine(g_board), side));
        ImGui::Dummy(ImVec2(side, 2.0f * s + fs * 1.3f));
    }
    if (online) drawScores(L, pal, g_board.teams.empty() ? g_board.players : g_board.teams, side);
    L.scale *= calm.ratio(); // the button below, as large as its text

    // the picked tile with Play, else the running map if it is on the card: its name, and what takes the tile
    const Cell *cur = nullptr, *pick = nullptr;
    for (const Cell& c : cells) {
        if (c.current) cur = &c;
        if (g_pick && c.t->id == g_pick) pick = &c;
    }
    if (pick && pick != cur) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ck::text(dl, body, fs, ImVec2(p.x, p.y + 2.0f * s), ck::u32(pal.text), fitText(body, fs, pick->t->name, side));
        ck::text(dl, body, small, ImVec2(p.x, p.y + 2.0f * s + fs * 1.25f), ck::u32(pal.muted), fitText(body, small, pick->foot, side));
        ImGui::Dummy(ImVec2(side, 2.0f * s + fs * 1.25f + small * 1.35f));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + side);
        playButton(L, pal, *pick->site, *pick->t, std::floor((side - ImGui::GetStyle().ItemSpacing.x) * 0.5f));
        playState(pal, *pick->t);
        ImGui::PopTextWrapPos();
    } else if (cur) {
        std::string line;
        ImVec4 tone = pal.muted;
        if (online) {
            line = ended ? "This board is over" : "Free, finish to take it";
            for (const bingo::Hit& h : g_hits) {
                if (ended || g_hitsUid != g_map.uid || h.board != g_board.info.id || !h.holder.held) continue;
                line = h.holder.ours ? std::string("Yours") : "Held by " + h.holder.name;
                if (h.holder.time > 0) line = (h.holder.ours ? "Yours, " : "Beat ") + ck::fmtTime(h.holder.time) + (h.holder.ours ? std::string() : "  " + h.holder.name);
                tone = h.holder.ours ? pal.ok : pal.warn;
            }
        } else {
            const int goal = bingo::goalTime(g_solo.goal, g_map.medals);
            line = cur->held ? std::string("Taken") : bingo::kGoals[g_solo.goal] + (goal > 0 ? "  " + ck::fmtTime(goal) : std::string());
            if (cur->held) tone = pal.ok;
        }
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ck::text(dl, body, fs, ImVec2(p.x, p.y + 2.0f * s), ck::u32(pal.text), fitText(body, fs, cur->t->name, side));
        ck::text(dl, body, small, ImVec2(p.x, p.y + 2.0f * s + fs * 1.25f), ck::u32(tone), fitText(body, small, line, side));
        ImGui::Dummy(ImVec2(side, 2.0f * s + fs * 1.25f + small * 1.25f));
    }
    pumpThumbs(); // its pictures load without the page open
}

// ---------------------------------------------------------------- lifetime
void releaseAllTextures() {
    std::vector<Thumb> all;
    g_thumbs.clear(&all);
    if (g_icon) releaseTex(g_icon);
    g_icon = 0;
    g_iconTried = false;
    for (const Thumb& t : all) releaseTex(t.tex);
    for (uint64_t t : g_deferred) releaseTex(t);
    g_deferred.clear();
    g_thumbInflight.clear();
    g_noThumb.clear();
    g_wanted.clear();
}
void resetState() {
    g_net.cancelAll();
    g_siteNet.cancelAll();
    g_pending.clear();
    g_gen++;
    g_later = Later();
    g_start = Start();
    g_draw = Draw();
    g_conn = Connecting();
    g_mapBusy = false;
    g_msg = Msg();
    g_frame = -1;
    g_thumbPause = 0;
    g_lastTick = 0;
    g_showSetup = false;
    g_selSolo = -1;
    g_widgetAt = g_drawnOnline = 0;
    clearOnline();
    releaseAllTextures();
}
void begin() { // switched on, or the game started
    g_boardId = ck::getString(g_host, "Board", "");
    g_mode = g_host->get_int(g_host->plugin, "Mode", 0) == 1 ? 1 : 0;
    g_token = bingo::loadToken();
    g_keyStored = linked();
    g_keyAt = 0;
    loadSetup();
    loadSolo();
}

int hookOut(char* out, int32_t outSize, const std::string& text, int code) {
    if (out && outSize > 0) {
        const size_t n = std::min(text.size(), static_cast<size_t>(outSize - 1));
        memcpy(out, text.data(), n);
        out[n] = 0;
    }
    return code;
}
std::string stateText() {
    const bingo::SoloScore sc = bingo::score(g_solo);
    char b[1200];
    snprintf(b, sizeof(b),
             "site=%s linked=%d connecting=%d code=\"%s\" boards=%d board=%d tiles=%d hits=%d checks=%d finish=%d solo=%d size=%d goal=%d done=%d lines=%d points=%d "
             "form=%d sides=%d widget=%d boardid=\"%s\" spares=%d drawing=%d driven=%d busy=%d later=%d links=%d thumbs=%d mode=%d map=\"%s\" file=\"%s\" url=\"%s\" msg=\"%s\" err=\"%s\"",
             g_gameSite.c_str(), linked() ? 1 : 0, g_conn.active ? 1 : 0, g_conn.d.userCode.c_str(), static_cast<int>(g_boards.size()), g_haveBoard ? 1 : 0,
             static_cast<int>(g_board.tiles.size()), g_hitsUid == g_map.uid ? static_cast<int>(g_hits.size()) : -1, static_cast<int>(g_checks.size()), g_finish.active ? 1 : 0,
             g_solo.active ? 1 : 0, g_solo.size, g_solo.goal, sc.tiles, sc.lines, sc.points, g_form, static_cast<int>(g_sides.size()), g_widgetShows, g_boardId.c_str(), static_cast<int>(g_solo.spares.size()), g_draw.active ? 1 : 0,
             static_cast<int>(g_solo.drivenMs), g_mapBusy ? 1 : 0, g_later.active ? g_later.t.id : 0, g_links, static_cast<int>(g_thumbs.size()), g_mode, g_map.uid.c_str(),
             g_lastFile.c_str(), g_lastUrl.c_str(), g_msg.text.c_str(), g_onlineErr.c_str());
    return b;
}

} // namespace

// ---------------------------------------------------------------- exports -----------------------
static const HorizonPluginInfo kInfo = {
    HORIZON_ABI,
    "bingo",
    "Bingo",
    kVersion,
    HORIZON_GAME_ALL,
    HORIZON_CAP_GAME_CONTROL | HORIZON_CAP_OVERLAY | HORIZON_CAP_GAME_EVENTS,
    HORIZON_FLAG_ONLINE_OK | HORIZON_FLAG_LIVE_TOGGLE,
    "cheatoskar",
    "A card of TMX maps, alone or against others.",
    HORIZON_ABI_MINOR,
};

extern "C" {

HORIZON_EXPORT const HorizonPluginInfo* HORIZON_CALL HorizonPlugin_Info(void) { return &kInfo; }

HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_Init(const HorizonHostApi* host) {
    if (!host || host->abi != HORIZON_ABI) return 1;
    if (!ck::abiAtLeast(host, 3) || !host->register_panel) {
        if (host->log) host->log(host->plugin, HORIZON_LOG_WARN, "needs a host with ABI 1.3 (panels, toasts)");
        return 1;
    }
    if (!horizon_imgui_attach(host)) {
        host->log(host->plugin, HORIZON_LOG_WARN, "ImGui attach failed, no panels");
        return 1;
    }
    g_gameSite = ck::siteCode(host);
    if (g_gameSite.empty()) return 1;
    g_host = host;
    g_forever = ck::isForever(host);
    g_sites = tmx::sitesFor(g_gameSite);
    const HorizonGameInfo* gi = host->game_info ? host->game_info() : nullptr;
    const std::string ver = gi && gi->host_version && *gi->host_version ? gi->host_version : "0.4.0";
    const std::string ua = "TM-Horizon/" + ver + " (+https://tm-horizon.com)";
    g_net.configure(ua, 1000, 250);
    g_siteNet.configure(ua, 2100, 250);
    g_siteNet.setSite(kSiteHost);
    g_thumbDir = std::string(host->data_folder(host->plugin)) + "thumbs\\";
    tmx::pruneCache(g_thumbDir, kThumbCacheFiles);
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    g_rng.s = static_cast<uint32_t>(qpc.QuadPart ^ (qpc.QuadPart >> 32)) ^ (GetCurrentProcessId() * 2654435761u);
    if (!g_rng.s) g_rng.s = 1;
    resetState();
    g_map = Running();
    g_enabled = true;
    begin();
    host->subscribe(host->plugin, HORIZON_EVENT_BIT(HORIZON_EVENT_MAP_LOADED) | HORIZON_EVENT_BIT(HORIZON_EVENT_GAME_STATE) | HORIZON_EVENT_BIT(HORIZON_EVENT_RACE_START) | HORIZON_EVENT_BIT(HORIZON_EVENT_FINISH) | HORIZON_EVENT_BIT(HORIZON_EVENT_MENU_ENTERED));

    HorizonPanelDef d = {};
    d.size = sizeof(d);
    d.key = "solo";
    d.title = "Solo";
    d.icon = HZ_ICON_LAYOUT_GRID;
    d.flags = HORIZON_PANEL_MENU_PAGE;
    d.draw = &drawSoloPage;
    d.default_x = 0.15f;
    d.default_y = 0.10f;
    d.default_w = 0.60f;
    d.default_h = 0.75f;
    host->register_panel(host->plugin, &d);
    d.key = "online";
    d.title = "Online";
    d.icon = HZ_ICON_TROPHY;
    d.draw = &drawOnlinePage;
    host->register_panel(host->plugin, &d);
    d = HorizonPanelDef();
    d.size = sizeof(d);
    d.key = "card";
    d.title = "Bingo card";
    d.icon = HZ_ICON_LAYOUT_GRID;
    d.flags = HORIZON_PANEL_HUD | HORIZON_PANEL_START_HIDDEN | HORIZON_PANEL_ON_MAP | HORIZON_PANEL_IN_RACE | HORIZON_PANEL_VIDEO | HORIZON_PANEL_CLICKS;
    d.draw = &drawWidget;
    d.default_x = 0.88f;
    d.default_y = 0.30f;
    d.default_bg = 100;
    host->register_panel(host->plugin, &d);
    host->log(host->plugin, HORIZON_LOG_INFO, "---- bingo %s start (%s, solo card: %s, 100tmx.com: %s) ----", kVersion, tmx::siteHost(g_gameSite).c_str(),
              g_solo.active ? "yes" : "no", linked() ? "connected" : "not connected");
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) {
    if (g_host) {
        saveSolo();
        g_host->set_int(g_host->plugin, "Mode", g_mode);
        if (g_host->unregister_panel)
            for (const char* k : {"solo", "online", "card"}) g_host->unregister_panel(g_host->plugin, k);
        g_enabled = false;
        g_otherSerial++; // a late answer does not count
        g_otherBusy = false;
        g_net.stop();
        g_siteNet.stop();
        bingo::stopScan();
        resetState();
    }
    g_token.clear();
    g_host = nullptr;
    g_enabled = false;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled) {
    if (!g_host || (enabled != 0) == g_enabled) return;
    if (enabled) {
        g_enabled = true;
        begin();
    } else {
        saveSolo();
        g_host->set_int(g_host->plugin, "Mode", g_mode);
        g_enabled = false;
        resetState();
    }
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_OnEvent(const HorizonEvent* e) {
    if (!e || !g_host) return;
    switch (e->type) {
    case HORIZON_EVENT_MAP_LOADED:
    case HORIZON_EVENT_GAME_STATE:
    case HORIZON_EVENT_RACE_START: {
        // TMNF/TMUF load the map before there is a race: only the next game state says that it is a solo run
        const bool load = e->type == HORIZON_EVENT_MAP_LOADED;
        const bool solo = e->type == HORIZON_EVENT_GAME_STATE ? e->game_state == HORIZON_STATE_SOLO_RACE : e->play_mode == HORIZON_MODE_SOLO;
        if (load) g_map = Running();
        if (!solo || e->is_online || !e->map) break;
        const std::string uid = e->map->uid ? e->map->uid : "";
        if (!load && (uid.empty() || uid == g_map.uid)) break;
        g_map = Running();
        g_map.uid = uid;
        g_pick = 0;
        g_map.name = e->map->name ? e->map->name : "";
        g_map.medals.author = e->map->author_time;
        g_map.medals.gold = e->map->gold_time;
        g_map.medals.silver = e->map->silver_time;
        g_map.medals.bronze = e->map->bronze_time;
        g_hitsTries = 0; // tickOnline asks which boards have it, so its tile is known by the finish
        g_hitsRetry = 0;
        break;
    }
    case HORIZON_EVENT_FINISH:
        if (!g_enabled || !e->is_local_player || e->is_online || e->play_mode != HORIZON_MODE_SOLO || e->time_ms <= 0 || g_map.uid.empty()) break;
        soloFinish(e->time_ms);
        if (linked() && bingo::uidOk(g_map.uid) && (!g_boardsKnown || !g_boards.empty())) {
            if (g_finish.active && g_finish.uid == g_map.uid) {
                g_finish.time = std::min(g_finish.time, static_cast<int>(e->time_ms)); // still waiting for the site: the better run
            } else {
                g_finish.active = true;
                g_finish.uid = g_map.uid;
                g_finish.name = g_map.name;
                g_finish.time = e->time_ms;
                g_hitsTries = 0;
                g_hitsRetry = 0;
            }
        }
        break;
    case HORIZON_EVENT_MENU_ENTERED:
        g_map = Running();
        if (g_enabled && g_soloDirty) saveSolo();
        break;
    default: break;
    }
}

// Once a frame while on: answers and downloads go on with the menu closed too.
HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawOverlay(void) { pump(); }

// Test seam (fake-host test, previews): a fetcher and a link sender instead of WinHTTP and the game window; requests
// run at once. A request to 100tmx.com reaches the fetcher as "GET <url>\n<headers>\n<body>" (or POST).
typedef void(HORIZON_CALL* TmxPutFn)(void* ctx, const char* type, const char* location, const void* body, int32_t len);
typedef int32_t(HORIZON_CALL* TmxFetchFn)(const char* url, int32_t follow, TmxPutFn put, void* ctx);
typedef int32_t(HORIZON_CALL* TmxLinkFn)(const char* link);
static void HORIZON_CALL testPut(void* ctx, const char* type, const char* location, const void* body, int32_t len) {
    tmx::NetResponse* r = static_cast<tmx::NetResponse*>(ctx);
    r->type = type ? type : "";
    r->location = location ? location : "";
    if (body && len > 0) r->body.assign(static_cast<const char*>(body), static_cast<size_t>(len));
}
HORIZON_EXPORT void HORIZON_CALL HorizonClient_TestNet(TmxFetchFn fetch, TmxLinkFn link) {
    if (!fetch) return;
    for (tmx::Net* n : {&g_net, &g_siteNet}) {
        n->stop();
        n->setSync(true);
        n->setFetcher([fetch](const std::string& url, size_t, bool follow) {
            tmx::NetResponse r;
            r.status = fetch(url.c_str(), follow ? 1 : 0, &testPut, &r);
            return r;
        });
        n->setSiteFetcher([fetch](const tmx::NetJob& j) {
            tmx::NetResponse r;
            r.status = fetch(((j.body.empty() ? "GET " : "POST ") + j.url + "\n" + j.headers + "\n" + j.body).c_str(), 0, &testPut, &r);
            return r;
        });
        if (link) n->setLinkSender([link](const std::string& l) { return link(l.c_str()) != 0; });
    }
    g_openLinks = false;
    if (g_host) { // the preview: after Init
        bingo::setTokenFolder(g_host->data_folder(g_host->plugin));
        g_token = bingo::loadToken();
    }
}
HORIZON_EXPORT void HORIZON_CALL HorizonClient_TestFolder(const char* folder) { bingo::setTokenFolder(folder ? folder : ""); }

// Test hook. solo size=N goal=N | draw | tile N | playsolo N | swap N | connect | token X | boards | board ID | sel N | playboard N |
// check N | newboard TEAMS | join LINK [TEAM] | form N | earlier UID TIME | reload | setup | unlink | finish TIME (the running map) | map UID NAME (loaded) | state
HORIZON_EXPORT int32_t HORIZON_CALL HorizonClient_TestHook(const char* cmd, char* out, int32_t outSize) {
    if (!cmd) return hookOut(out, outSize, "error: no command", -1);
    const std::string line = cmd;
    const size_t sp = line.find(' ');
    const std::string c = line.substr(0, sp), arg = sp == std::string::npos ? std::string() : line.substr(sp + 1);
    if (!g_host) return hookOut(out, outSize, c == "state" ? stateText() : std::string("error: not running"), c == "state" ? 0 : -1);
    pump();
    const int n = atoi(arg.c_str());
    if (c == "solo") {
        int a = 0, b = 0;
        if (sscanf(arg.c_str(), "size=%d goal=%d", &a, &b) == 2 && a >= 3 && a <= 5 && b >= 0 && b < bingo::kGoalCount) {
            g_setup.size = a;
            g_setup.goal = b;
            saveSetup();
        }
    } else if (c == "draw") {
        drawSolo();
    } else if (c == "nosolo") {
        g_solo = bingo::SoloCard();
    } else if (c == "setup") {
        g_showSetup = true;
    } else if (c == "tile") {
        g_selSolo = n;
    } else if (c == "uid") { // the uid of a solo tile
        return hookOut(out, outSize, n >= 0 && static_cast<size_t>(n) < g_solo.tiles.size() ? g_solo.tiles[static_cast<size_t>(n)].t.uid : std::string(), 0);
    } else if (c == "take") { // previews: finished tiles without driving
        for (size_t i = 0, e = 0; i <= arg.size(); i = e + 1) {
            e = std::min(arg.find(',', i), arg.size());
            const size_t k = static_cast<size_t>(atoi(arg.substr(i, e - i).c_str()));
            if (k < g_solo.tiles.size()) bingo::finishSolo(g_solo, g_solo.tiles[k].t.uid, bingo::Medals(), 24000 + static_cast<int>(k) * 1370);
        }
        g_solo.drivenMs = 4353000;
    } else if (c == "playsolo") {
        if (n < 0 || static_cast<size_t>(n) >= g_solo.tiles.size()) return hookOut(out, outSize, "error: no such tile", -1);
        play(g_solo.site, g_solo.tiles[static_cast<size_t>(n)].t);
    } else if (c == "swap") {
        swapTile(n);
    } else if (c == "connect") {
        connect();
    } else if (c == "pollnow") {
        g_conn.nextPoll = 0;
        pump();
    } else if (c == "token") {
        g_token = arg;
    } else if (c == "key") { // look at the key file now
        g_keyAt = 0;
    } else if (c == "boards") {
        askBoards();
    } else if (c == "board") {
        openBoard(arg);
    } else if (c == "earlier") { // UID TIME: as if an old replay had been found
        const size_t q = arg.find(' ');
        bingo::BestTimes t;
        bingo::addTime(t, arg.substr(0, q), q == std::string::npos ? 0 : atoi(arg.substr(q).c_str()));
        bingo::setTimes(t);
    } else if (c == "newboard") { // teams
        g_new.b.teams = n;
        makeBoard();
    } else if (c == "join") { // LINK [TEAM]
        const size_t q = arg.find(' ');
        joinBoard(bingo::boardIdFrom(arg.substr(0, q)), q == std::string::npos ? 0 : atoi(arg.substr(q).c_str()));
    } else if (c == "form") { // 0 none, 1 new board, 2 join
        g_form = n == 1 ? kFormNew : n == 2 ? kFormJoin : kFormNone;
    } else if (c == "sel") {
        g_selBoard = n;
    } else if (c == "reload") {
        g_boardForce = true;
    } else if (c == "end") {
        endBoard();
    } else if (c == "playboard") {
        if (n < 0 || static_cast<size_t>(n) >= g_board.tiles.size()) return hookOut(out, outSize, "error: no such tile", -1);
        play(g_board.tiles[static_cast<size_t>(n)].site, g_board.tiles[static_cast<size_t>(n)].t);
    } else if (c == "check") {
        queueCheck(g_board.info.id, n, -1, "tile", true);
    } else if (c == "retrynow") {
        g_hitsRetry = 0;
        for (Check& k : g_checks) k.at = 0;
        pump();
    } else if (c == "unlink") {
        unlinkSite("");
    } else if (c != "state" && c != "pump") {
        return hookOut(out, outSize, "error: unknown command", -1);
    }
    pump();
    return hookOut(out, outSize, stateText(), 0);
}

} // extern "C"
