#pragma once

#include "crow.h"
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>

struct UserModel {
    int id = 0;
    std::string name;
    std::string username;
    std::string password_hash;
    std::string role = "user";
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

// Генерація поточного часу у форматі ISO-8601 UTC (з підтримкою TEST_FROZEN_TIME для тестів)
inline std::string get_current_utc_iso8601() {
    const char* frozen = std::getenv("TEST_FROZEN_TIME");
    if (frozen != nullptr && std::string(frozen).size() > 0) {
        return std::string(frozen);
    }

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
    j["username"] = u.username;
    j["role"] = u.role;
    return j;
}

inline crow::json::wvalue category_to_json(const CategoryModel& c) {
    crow::json::wvalue j;
    j["id"] = c.id;
    j["name"] = c.name;
    if (c.user_id.has_value()) {
        j["user_id"] = c.user_id.value();
    }
    else {
        j["user_id"] = nullptr;
    }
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