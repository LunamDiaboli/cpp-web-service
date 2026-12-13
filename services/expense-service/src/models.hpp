#pragma once

#include <nlohmann/json.hpp>
#include <optional>
#include <string>

struct Category {
    int id = 0;
    std::string name;
    std::optional<int> user_id;

    nlohmann::json to_json() const {
        nlohmann::json j = {
            { "id", id },
            { "name", name },
            { "user_id", nullptr }
        };
        if (user_id.has_value()) {
            j["user_id"] = *user_id;
        }
        return j;
    }
};

struct Record {
    int id = 0;
    int user_id = 0;
    int category_id = 0;
    std::string created_at;
    double amount = 0.0;

    nlohmann::json to_json() const {
        return {
            { "id", id },
            { "user_id", user_id },
            { "category_id", category_id },
            { "created_at", created_at },
            { "amount", amount }
        };
    }
};