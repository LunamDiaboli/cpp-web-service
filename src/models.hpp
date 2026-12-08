#pragma once

#include "crow.h"
#include <chrono>
#include <ctime>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>

struct UserModel {
    int id = 0;
    std::string name;
};

struct CategoryModel {
    int id = 0;
    std::string name;
    std::optional<int> user_id; // NULL = глобальна категорія, значення = персональна
};

struct RecordModel {
    int id = 0;
    int user_id = 0;
    int category_id = 0;
    std::string created_at;
    double amount = 0.0;
};

// Генерація поточного часу у форматі ISO-8601 UTC
inline std::string get_current_utc_iso8601() {
    auto now = std::chrono::system_clock::now();
    std::time_t now_c = std::chrono::system_clock::to_time_t(now);
    std::tm utc_tm{};

#ifdef _WIN32
    gmtime_s(&utc_tm, &now_c);
#else
    gmtime_r(&now_c, &utc_tm);
#endif

    std::ostringstream oss;
    oss << std::put_time(&utc_tm, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

inline crow::json::wvalue user_to_json(const UserModel& u) {
    crow::json::wvalue j;
    j["id"] = u.id;
    j["name"] = u.name;
    return j;
}

inline crow::json::wvalue category_to_json(const CategoryModel& c) {
    crow::json::wvalue j;
    j["id"] = c.id;
    j["name"] = c.name;
    return j;
}

inline crow::json::wvalue record_to_json(const RecordModel& r) {
    crow::json::wvalue j;
    j["id"] = r.id;
    j["user_id"] = r.user_id;
    j["category_id"] = r.category_id;
    j["created_at"] = r.created_at;
    j["amount"] = r.amount;
    return j;
}