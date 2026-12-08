#pragma once

#include "crow.h"
#include "models.hpp"
#include <map>
#include <optional>
#include <string>
#include <vector>

struct ValidationResult {
    bool is_valid = true;
    std::map<std::string, std::string> errors;

    void add_error(const std::string& field, const std::string& msg) {
        is_valid = false;
        errors[field] = msg;
    }

    crow::response to_response() const {
        crow::json::wvalue res;
        res["error"] = "validation_error";
        for (const auto& [field, msg] : errors) {
            res["errors"][field] = msg;
        }
        return crow::response(400, res);
    }
};

// DTO для створення користувача
struct CreateUserDTO {
    std::string name;
};

class UserSchema {
public:
    static ValidationResult validate(const crow::json::rvalue& body, CreateUserDTO& out) {
        ValidationResult res;
        if (!body) {
            res.add_error("body", "Invalid JSON payload");
            return res;
        }
        if (!body.has("name") || body["name"].t() != crow::json::type::String) {
            res.add_error("name", "Field 'name' is required and must be a string");
            return res;
        }
        std::string name = body["name"].s();
        if (name.empty() || name.size() > 100) {
            res.add_error("name", "Field 'name' length must be between 1 and 100 characters");
            return res;
        }
        out.name = name;
        return res;
    }
};

// DTO для створення глобальної або персональної категорії
struct CreateCategoryDTO {
    std::string name;
    std::optional<int> user_id;
};

class CategorySchema {
public:
    static ValidationResult validate(const crow::json::rvalue& body, CreateCategoryDTO& out) {
        ValidationResult res;
        if (!body) {
            res.add_error("body", "Invalid JSON payload");
            return res;
        }
        if (!body.has("name") || body["name"].t() != crow::json::type::String) {
            res.add_error("name", "Field 'name' is required and must be a string");
        }
        else {
            std::string name = body["name"].s();
            if (name.empty() || name.size() > 100) {
                res.add_error("name", "Field 'name' length must be between 1 and 100 characters");
            }
            else {
                out.name = name;
            }
        }

        if (body.has("user_id") && body["user_id"].t() != crow::json::type::Null) {
            if (body["user_id"].t() != crow::json::type::Number ||
                body["user_id"].nt() == crow::json::num_type::Floating_point) {
                res.add_error("user_id", "Field 'user_id' must be an integer or null");
            }
            else {
                int uid = static_cast<int>(body["user_id"].i());
                if (uid <= 0) {
                    res.add_error("user_id", "Field 'user_id' must be a positive integer");
                }
                else {
                    out.user_id = uid;
                }
            }
        }
        else {
            out.user_id = std::nullopt;
        }
        return res;
    }
};

// DTO для створення запису витрати
struct CreateRecordDTO {
    int user_id = 0;
    int category_id = 0;
    double amount = 0.0;
    std::string created_at;
};

class RecordSchema {
public:
    static ValidationResult validate(const crow::json::rvalue& body, CreateRecordDTO& out) {
        ValidationResult res;
        if (!body) {
            res.add_error("body", "Invalid JSON payload");
            return res;
        }

        if (!body.has("user_id") || body["user_id"].t() != crow::json::type::Number ||
            body["user_id"].nt() == crow::json::num_type::Floating_point) {
            res.add_error("user_id", "Field 'user_id' is required and must be an integer");
        }
        else {
            out.user_id = static_cast<int>(body["user_id"].i());
            if (out.user_id <= 0) res.add_error("user_id", "Field 'user_id' must be positive");
        }

        if (!body.has("category_id") || body["category_id"].t() != crow::json::type::Number ||
            body["category_id"].nt() == crow::json::num_type::Floating_point) {
            res.add_error("category_id", "Field 'category_id' is required and must be an integer");
        }
        else {
            out.category_id = static_cast<int>(body["category_id"].i());
            if (out.category_id <= 0) res.add_error("category_id", "Field 'category_id' must be positive");
        }

        if (!body.has("amount") || body["amount"].t() != crow::json::type::Number) {
            res.add_error("amount", "Field 'amount' is required and must be a number");
        }
        else {
            out.amount = body["amount"].d();
            if (out.amount < 0.01) res.add_error("amount", "Field 'amount' must be at least 0.01");
        }

        out.created_at = get_current_utc_iso8601();
        if (body.has("created_at") && body["created_at"].t() != crow::json::type::Null) {
            if (body["created_at"].t() != crow::json::type::String) {
                res.add_error("created_at", "Field 'created_at' must be an ISO-8601 string");
            }
            else {
                std::string ts = body["created_at"].s();
                if (!ts.empty()) out.created_at = ts;
            }
        }
        return res;
    }
};