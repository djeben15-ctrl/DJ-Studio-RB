#pragma once
#include <sqlite3.h>
#include <string>
#include <string_view>
#include <cstdint>

namespace rbmixxx
{
inline std::string titleInfo(std::string_view windowTitle)
{
    constexpr std::string_view suffix = " | Mixxx";
    if (windowTitle.size() <= suffix.size() || windowTitle.substr(windowTitle.size()-suffix.size()) != suffix)
        return {};
    return std::string(windowTitle.substr(0, windowTitle.size()-suffix.size()));
}
struct Identity
{
    std::string path, artist, title, year, genre;
    double bpm = 0;
    int key = 0;
    bool ambiguous = false;
};

// Exact reconstruction of Track::getInfo (Mixxx 2.4.2). No fuzzy search,
// and never use a row if the same display text identifies multiple files.
inline Identity findIdentity(const std::string& dbPath, const std::string& info)
{
    Identity result;
    if (dbPath.empty() || info.empty()) return result;
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(dbPath.c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK)
    {
        if (db) sqlite3_close(db);
        return result;
    }
    sqlite3_busy_timeout(db, 100);
    constexpr const char* sql =
        "SELECT t.location, l.artist, l.title, l.year, l.genre, l.bpm, l.key_id "
        "FROM library l JOIN track_locations t ON t.id=l.location "
        "WHERE (CASE WHEN trim(coalesce(l.artist,''))='' THEN "
        "CASE WHEN trim(coalesce(l.title,''))='' THEN coalesce(t.filename,'') ELSE l.title END "
        "ELSE l.artist || ' - ' || coalesce(l.title,'') END) COLLATE BINARY = ?1 "
        "LIMIT 2";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK)
    {
        sqlite3_bind_text(stmt, 1, info.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW)
        {
            const auto get = [stmt](int col) {
                const auto* s = sqlite3_column_text(stmt, col);
                return s ? std::string(reinterpret_cast<const char*>(s)) : std::string{};
            };
            result = {get(0),get(1),get(2),get(3),get(4),sqlite3_column_double(stmt,5),sqlite3_column_int(stmt,6),false};
            const int next = sqlite3_step(stmt);
            if (next != SQLITE_DONE)
            {
                result = {};
                result.ambiguous = next == SQLITE_ROW;
            }
        }
    }
    if (stmt) sqlite3_finalize(stmt);
    sqlite3_close(db);
    return result;
}

// Mixxx's native title is refreshed every two seconds on deck changes.
// Require a quiet interval after MIDI PLAY changes plus two equal readings.
struct TitleGate
{
    std::uint32_t changed = 0;
    int signature = -1;
    std::string previous;
    int consecutive = 0;
    bool update(int next, std::uint32_t now)
    {
        if (next == signature) return false;
        signature = next; changed = now;
        previous.clear(); consecutive = 0;
        return true;
    }
    bool eligible(std::uint32_t now) const { return signature > 0 && now - changed >= 2400; }
    bool sample(const std::string& title, std::uint32_t now)
    {
        if (!eligible(now)) return false;
        if (previous != title) { previous = title; consecutive = 1; }
        else if (consecutive < 2) ++consecutive;
        return consecutive >= 2;
    }
};
}
