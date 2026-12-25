// The player's best times out of the replays the game (or an autosave plugin) wrote, for boards where earlier runs count.
// Files only, on its own thread; nothing is sent from here.
#pragma once
#include <string>
#include <unordered_map>

namespace bingo {

using BestTimes = std::unordered_map<std::string, int>; // map uid -> ms

// Tool-assisted runs never count: a file or driver name with "TAS" as a word of its own ("[TAS]name", "map_TAS name").
bool looksTas(const std::string& name);
// A new time for a map: kept if it is the best.
void addTime(BestTimes& t, const std::string& uid, int ms);

void startScan(const std::wstring& folder); // with its subfolders; once, a second call does nothing
bool scanDone();
int scanCount();                            // replays read so far
// The best time on a map, -1 none (or the scan is not done).
int earlierTime(const std::string& uid);
void stopScan();                            // waits for the thread, forgets everything
void setTimes(const BestTimes& t);          // tests: as if scanned

} // namespace bingo
