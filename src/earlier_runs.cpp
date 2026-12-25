// The player's earlier replays. See earlier_runs.h.
#include "earlier_runs.h"

#include <windows.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include "replayfile.h"

namespace bingo {
namespace {
std::thread g_thread;
std::atomic<bool> g_started{false}, g_done{false}, g_stop{false};
std::atomic<int> g_count{0};
std::mutex g_mutex;
BestTimes g_times;
constexpr int kMaxFiles = 30000;

std::string narrow(const std::wstring& w) {
    std::string o;
    for (wchar_t c : w) o += c < 0x80 ? static_cast<char>(c) : '?'; // only looked at for "TAS"
    return o;
}
bool isReplay(const std::wstring& n) {
    static const wchar_t kEnd[] = L".replay.gbx";
    const size_t l = (sizeof(kEnd) / sizeof(kEnd[0])) - 1;
    return n.size() > l && _wcsicmp(n.c_str() + n.size() - l, kEnd) == 0;
}

void scan(std::wstring folder) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    if (!folder.empty() && folder.back() != L'\\') folder += L'\\';
    std::vector<std::wstring> dirs{folder};
    BestTimes times;
    size_t seen = 0;
    while (seen < dirs.size() && !g_stop && g_count < kMaxFiles) {
        const std::wstring d = dirs[seen++];
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW((d + L"*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring n = fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (n != L"." && n != L".." && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && dirs.size() < 200) dirs.push_back(d + n + L"\\");
                continue;
            }
            if (!isReplay(n) || looksTas(narrow(n))) continue;
            g_count++;
            ck::Replay r;
            std::string err;
            if (ck::readReplayHeader(d + n, r, err) && !looksTas(r.driver)) addTime(times, r.mapUid, r.raceTime);
        } while (!g_stop && g_count < kMaxFiles && FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (g_stop) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_times.swap(times);
    g_done = true;
}
} // namespace

bool looksTas(const std::string& name) {
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    for (size_t i = 0; i + 3 <= name.size(); i++) {
        if ((name[i] | 0x20) != 't' || (name[i + 1] | 0x20) != 'a' || (name[i + 2] | 0x20) != 's') continue;
        const bool upper = name[i] == 'T' && name[i + 1] == 'A' && name[i + 2] == 'S';
        const bool before = i > 0 && letter(name[i - 1]), after = i + 3 < name.size() && letter(name[i + 3]);
        if (!before && (!after || upper)) return true; // "_TAScheatoskar" too, but not "Task" or "Fantastic"
    }
    return false;
}

void addTime(BestTimes& t, const std::string& uid, int ms) {
    if (uid.empty() || ms <= 0) return;
    const auto it = t.find(uid);
    if (it == t.end()) t.emplace(uid, ms);
    else if (ms < it->second) it->second = ms;
}

void startScan(const std::wstring& folder) {
    if (g_started.exchange(true)) return;
    g_thread = std::thread(scan, folder);
}
bool scanDone() { return g_done; }
int scanCount() { return g_count; }
int earlierTime(const std::string& uid) {
    if (!g_done) return -1;
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_times.find(uid);
    return it == g_times.end() ? -1 : it->second;
}
void stopScan() {
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    g_stop = g_started = g_done = false;
    g_count = 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_times.clear();
}
void setTimes(const BestTimes& t) {
    stopScan();
    std::lock_guard<std::mutex> lock(g_mutex);
    g_times = t;
    g_started = g_done = true;
}

} // namespace bingo
