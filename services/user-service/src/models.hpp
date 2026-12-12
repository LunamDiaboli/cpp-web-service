#pragma once

#include <crow.h>
#include <string>

struct User {
    int id = 0;
    std::string username;
    std::string name;
    std::string password_hash;
    std::string role = "user";

    crow::json::wvalue to_json() const {
        crow::json::wvalue j;
        j["id"] = id;
        j["username"] = username;
        j["name"] = name;
        j["role"] = role;
        return j;
    }
};