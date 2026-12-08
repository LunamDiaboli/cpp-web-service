#include "crow.h"
#include "models.hpp"
#include "storage.hpp"
#include <mutex>
#include <string>
#include <vector>

// Формування стандартної JSON-відповіді з помилкою
crow::response make_error_response(int status_code, const std::string& error_code, const std::string& message) {
    crow::json::wvalue err;
    err["error"] = error_code;
    err["message"] = message;
    return crow::response(status_code, err);
}

// Безпечний парсинг цілого числа з query-параметра
bool try_parse_int(const std::string& str, int& out_value) {
    if (str.empty()) return false;
    try {
        size_t pos = 0;
        int val = std::stoi(str, &pos);
        if (pos != str.size()) return false;
        out_value = val;
        return true;
    }
    catch (...) {
        return false;
    }
}

int main() {
    crow::SimpleApp app;
    InMemoryStorage db;

    // Healthcheck Endpoints
    CROW_ROUTE(app, "/healthz/live").methods(crow::HTTPMethod::Get)([]() {
        crow::json::wvalue res;
        res["status"] = "alive";
        res["timestamp"] = get_current_utc_iso8601();
        return crow::response(200, res);
        });

    CROW_ROUTE(app, "/healthz/ready").methods(crow::HTTPMethod::Get)([]() {
        crow::json::wvalue res;
        res["status"] = "ready";
        res["database"] = "in_memory";
        res["timestamp"] = get_current_utc_iso8601();
        return crow::response(200, res);
        });

    // User Endpoints: GET /users, GET /user/<id>, POST /user, DELETE /user/<id>
    CROW_ROUTE(app, "/users").methods(crow::HTTPMethod::Get)([&db]() {
        std::lock_guard<std::mutex> lock(db.mtx);
        std::vector<crow::json::wvalue> list;
        list.reserve(db.users.size());
        for (const auto& [id, user] : db.users) {
            list.push_back(user_to_json(user));
        }
        crow::json::wvalue res = std::move(list);
        return crow::response(200, res);
        });

    CROW_ROUTE(app, "/user/<int>").methods(crow::HTTPMethod::Get)([&db](int user_id) {
        std::lock_guard<std::mutex> lock(db.mtx);
        auto it = db.users.find(user_id);
        if (it == db.users.end()) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " not found");
        }
        return crow::response(200, user_to_json(it->second));
        });

    CROW_ROUTE(app, "/user").methods(crow::HTTPMethod::Post)([&db](const crow::request& req) {
        auto body = crow::json::load(req.body);
        if (!body || !body.has("name") || body["name"].t() != crow::json::type::String) {
            return make_error_response(400, "invalid_request", "Field 'name' (string) is required");
        }

        std::string name = body["name"].s();
        if (name.empty()) {
            return make_error_response(400, "invalid_request", "Field 'name' cannot be empty");
        }

        std::lock_guard<std::mutex> lock(db.mtx);
        User new_user{ db.next_user_id++, name };
        db.users[new_user.id] = new_user;

        return crow::response(201, user_to_json(new_user));
        });

    CROW_ROUTE(app, "/user/<int>").methods(crow::HTTPMethod::Delete)([&db](int user_id) {
        std::lock_guard<std::mutex> lock(db.mtx);
        auto it = db.users.find(user_id);
        if (it == db.users.end()) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " not found");
        }
        db.users.erase(it);
        return crow::response(204);
        });

    // Category Endpoints:
    // GET /category, POST /category, DELETE /category/<id>
    CROW_ROUTE(app, "/category").methods(crow::HTTPMethod::Get)([&db]() {
        std::lock_guard<std::mutex> lock(db.mtx);
        std::vector<crow::json::wvalue> list;
        list.reserve(db.categories.size());
        for (const auto& [id, category] : db.categories) {
            list.push_back(category_to_json(category));
        }
        crow::json::wvalue res = std::move(list);
        return crow::response(200, res);
        });

    CROW_ROUTE(app, "/category").methods(crow::HTTPMethod::Post)([&db](const crow::request& req) {
        auto body = crow::json::load(req.body);
        if (!body || !body.has("name") || body["name"].t() != crow::json::type::String) {
            return make_error_response(400, "invalid_request", "Field 'name' (string) is required");
        }

        std::string name = body["name"].s();
        if (name.empty()) {
            return make_error_response(400, "invalid_request", "Field 'name' cannot be empty");
        }

        std::lock_guard<std::mutex> lock(db.mtx);
        Category new_cat{ db.next_category_id++, name };
        db.categories[new_cat.id] = new_cat;

        return crow::response(201, category_to_json(new_cat));
        });

    CROW_ROUTE(app, "/category/<int>").methods(crow::HTTPMethod::Delete)([&db](int category_id) {
        std::lock_guard<std::mutex> lock(db.mtx);
        auto it = db.categories.find(category_id);
        if (it == db.categories.end()) {
            return make_error_response(404, "not_found", "Category with id " + std::to_string(category_id) + " not found");
        }
        db.categories.erase(it);
        return crow::response(204);
        });

    // Record endpoints:
    // POST /record, GET /record/<id>, DELETE  /record/<id>, GET /record?user_id=&category_id=
    CROW_ROUTE(app, "/record").methods(crow::HTTPMethod::Post)([&db](const crow::request& req) {
        auto body = crow::json::load(req.body);
        if (!body) {
            return make_error_response(400, "invalid_request", "Invalid JSON payload");
        }

        if (!body.has("user_id") || body["user_id"].t() != crow::json::type::Number ||
            !body.has("category_id") || body["category_id"].t() != crow::json::type::Number ||
            !body.has("amount") || body["amount"].t() != crow::json::type::Number) {
            return make_error_response(
                400,
                "invalid_request",
                "Fields 'user_id' (int), 'category_id' (int), and 'amount' (decimal) are required"
            );
        }

        int user_id = static_cast<int>(body["user_id"].i());
        int category_id = static_cast<int>(body["category_id"].i());
        double amount = body["amount"].d();

        if (amount < 0) {
            return make_error_response(400, "invalid_request", "Field 'amount' must be non-negative");
        }

        std::string created_at = get_current_utc_iso8601();
        if (body.has("created_at") && body["created_at"].t() == crow::json::type::String) {
            std::string custom_ts = body["created_at"].s();
            if (!custom_ts.empty()) {
                created_at = custom_ts;
            }
        }

        std::lock_guard<std::mutex> lock(db.mtx);

        if (db.users.find(user_id) == db.users.end()) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " does not exist");
        }
        if (db.categories.find(category_id) == db.categories.end()) {
            return make_error_response(404, "not_found", "Category with id " + std::to_string(category_id) + " does not exist");
        }

        Record new_rec{ db.next_record_id++, user_id, category_id, created_at, amount };
        db.records[new_rec.id] = new_rec;

        return crow::response(201, record_to_json(new_rec));
        });

    CROW_ROUTE(app, "/record/<int>").methods(crow::HTTPMethod::Get)([&db](int record_id) {
        std::lock_guard<std::mutex> lock(db.mtx);
        auto it = db.records.find(record_id);
        if (it == db.records.end()) {
            return make_error_response(404, "not_found", "Record with id " + std::to_string(record_id) + " not found");
        }
        return crow::response(200, record_to_json(it->second));
        });

    CROW_ROUTE(app, "/record/<int>").methods(crow::HTTPMethod::Delete)([&db](int record_id) {
        std::lock_guard<std::mutex> lock(db.mtx);
        auto it = db.records.find(record_id);
        if (it == db.records.end()) {
            return make_error_response(404, "not_found", "Record with id " + std::to_string(record_id) + " not found");
        }
        db.records.erase(it);
        return crow::response(204);
        });

    CROW_ROUTE(app, "/record").methods(crow::HTTPMethod::Get)([&db](const crow::request& req) {
        const char* user_id_raw = req.url_params.get("user_id");
        const char* category_id_raw = req.url_params.get("category_id");

        bool has_user_param = (user_id_raw != nullptr && std::string(user_id_raw).size() > 0);
        bool has_category_param = (category_id_raw != nullptr && std::string(category_id_raw).size() > 0);

        if (!has_user_param && !has_category_param) {
            return make_error_response(
                400,
                "invalid_request",
                "At least one query parameter ('user_id' or 'category_id') is required for filtration"
            );
        }

        int filter_user_id = 0;
        int filter_category_id = 0;

        if (has_user_param && !try_parse_int(user_id_raw, filter_user_id)) {
            return make_error_response(400, "invalid_request", "Query parameter 'user_id' must be a valid integer");
        }
        if (has_category_param && !try_parse_int(category_id_raw, filter_category_id)) {
            return make_error_response(400, "invalid_request", "Query parameter 'category_id' must be a valid integer");
        }

        std::lock_guard<std::mutex> lock(db.mtx);
        std::vector<crow::json::wvalue> filtered;

        for (const auto& [id, rec] : db.records) {
            bool match_user = (!has_user_param || rec.user_id == filter_user_id);
            bool match_cat = (!has_category_param || rec.category_id == filter_category_id);

            if (match_user && match_cat) {
                filtered.push_back(record_to_json(rec));
            }
        }

        crow::json::wvalue res = std::move(filtered);
        return crow::response(200, res);
        });
    app.port(8080).multithreaded().run();
    return 0;
}