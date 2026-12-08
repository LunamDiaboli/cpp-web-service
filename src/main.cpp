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

    // Category Endpoints: GET /category, POST /category, DELETE /category/<id>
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

    app.port(8080).multithreaded().run();
    return 0;
}