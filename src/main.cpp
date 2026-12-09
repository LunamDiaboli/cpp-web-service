#include "crow.h"
#include "migrator.hpp"
#include "models.hpp"
#include "orm.hpp"
#include "schemas.hpp"
#include <cstdlib>
#include <iostream>
#include <optional>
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

std::string get_database_url() {
    const char* env_url = std::getenv("DATABASE_URL");
    if (env_url != nullptr && std::string(env_url).size() > 0) {
        return std::string(env_url);
    }
    return "postgresql://postgres:postgres_password@localhost:5432/expense_tracker";
}

int main() {
    std::string db_url = get_database_url();
    
    try {
        DatabaseMigrator::wait_and_migrate(db_url, "migrations");
    }
    catch (const std::exception& e) {
        std::cerr << "Fatal migration error: " << e.what() << std::endl;
        return 1;
    }

    OrmRepository repo(db_url);
    crow::SimpleApp app;

    // Healthcheck Endpoints
    CROW_ROUTE(app, "/healthz/live").methods(crow::HTTPMethod::Get)([]() {
        crow::json::wvalue res;
        res["status"] = "alive";
        res["timestamp"] = get_current_utc_iso8601();
        return crow::response(200, res);
        });

    CROW_ROUTE(app, "/healthz/ready").methods(crow::HTTPMethod::Get)([&repo]() {
        bool db_ok = repo.ping();
        crow::json::wvalue res;
        res["status"] = db_ok ? "ready" : "degraded";
        res["database"] = db_ok ? "connected" : "disconnected";
        res["timestamp"] = get_current_utc_iso8601();
        return crow::response(db_ok ? 200 : 503, res);
        });

    // User Endpoints: GET /users, GET /user/<id>, POST /user, DELETE /user/<id>
    CROW_ROUTE(app, "/users").methods(crow::HTTPMethod::Get)([&repo]() {
        auto users = repo.get_all_users();
        std::vector<crow::json::wvalue> list;
        for (const auto& u : users) list.push_back(user_to_json(u));
        crow::json::wvalue res = std::move(list);
        return crow::response(200, res);
        });

    CROW_ROUTE(app, "/user/<int>").methods(crow::HTTPMethod::Get)([&repo](int user_id) {
        auto user = repo.get_user_by_id(user_id);
        if (!user.has_value()) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " not found");
        }
        return crow::response(200, user_to_json(user.value()));
        });

    CROW_ROUTE(app, "/user").methods(crow::HTTPMethod::Post)([&repo](const crow::request& req) {
        auto body = crow::json::load(req.body);
        CreateUserDTO dto;
        ValidationResult val = UserSchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        UserModel created = repo.create_user(dto);
        return crow::response(201, user_to_json(created));
        });

    CROW_ROUTE(app, "/user/<int>").methods(crow::HTTPMethod::Delete)([&repo](int user_id) {
        if (!repo.delete_user(user_id)) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " not found");
        }
        return crow::response(204);
        });

    // Category Endpoints:
    // GET /category, POST /category, DELETE /category/<id>
    CROW_ROUTE(app, "/category").methods(crow::HTTPMethod::Get)([&repo](const crow::request& req) {
        const char* user_id_raw = req.url_params.get("user_id");
        std::optional<int> viewer_id = std::nullopt;

        if (user_id_raw != nullptr && std::string(user_id_raw).size() > 0) {
            int parsed = 0;
            if (!try_parse_int(user_id_raw, parsed) || parsed <= 0) {
                return make_error_response(400, "invalid_request", "Query parameter 'user_id' must be a positive integer");
            }
            if (!repo.get_user_by_id(parsed).has_value()) {
                return make_error_response(404, "not_found", "User with id " + std::to_string(parsed) + " not found");
            }
            viewer_id = parsed;
        }

        auto categories = repo.get_visible_categories(viewer_id);
        std::vector<crow::json::wvalue> list;
        for (const auto& c : categories) list.push_back(category_to_json(c));
        crow::json::wvalue res = std::move(list);
        return crow::response(200, res);
        });

    CROW_ROUTE(app, "/category").methods(crow::HTTPMethod::Post)([&repo](const crow::request& req) {
        auto body = crow::json::load(req.body);
        CreateCategoryDTO dto;
        ValidationResult val = CategorySchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        if (dto.user_id.has_value() && !repo.get_user_by_id(dto.user_id.value()).has_value()) {
            return make_error_response(404, "not_found", "Owner user_id " + std::to_string(dto.user_id.value()) + " not found");
        }

        CategoryModel created = repo.create_category(dto);
        return crow::response(201, category_to_json(created));
        });

    CROW_ROUTE(app, "/category/<int>").methods(crow::HTTPMethod::Delete)([&repo](const crow::request& req, int category_id) {
        auto cat = repo.get_category_by_id(category_id);
        if (!cat.has_value()) {
            return make_error_response(404, "not_found", "Category with id " + std::to_string(category_id) + " not found");
        }

        // Якщо категорія персональна і передано ?user_id=X — перевіряємо власника
        const char* user_id_raw = req.url_params.get("user_id");
        if (cat->user_id.has_value() && user_id_raw != nullptr && std::string(user_id_raw).size() > 0) {
            int requester_id = 0;
            if (!try_parse_int(user_id_raw, requester_id)) {
                return make_error_response(400, "invalid_request", "Query parameter 'user_id' must be an integer");
            }
            if (cat->user_id.value() != requester_id) {
                return make_error_response(400, "category_access_denied", "Personal category can only be deleted by its owner");
            }
        }

        repo.delete_category(category_id);
        return crow::response(204);
        });

    // Record endpoints:
    // POST /record, GET /record/<id>, DELETE  /record/<id>, GET /record?user_id=&category_id=
    CROW_ROUTE(app, "/record").methods(crow::HTTPMethod::Post)([&repo](const crow::request& req) {
        auto body = crow::json::load(req.body);
        CreateRecordDTO dto;
        ValidationResult val = RecordSchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        if (!repo.get_user_by_id(dto.user_id).has_value()) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(dto.user_id) + " does not exist");
        }

        auto category = repo.get_category_by_id(dto.category_id);
        if (!category.has_value()) {
            return make_error_response(404, "not_found", "Category with id " + std::to_string(dto.category_id) + " does not exist");
        }

        // Бізнес-логіка Варіанта №2: персональна категорія доступна для вибору лише її власникові
        if (category->user_id.has_value() && category->user_id.value() != dto.user_id) {
            return make_error_response(
                400,
                "category_access_denied",
                "Personal category belongs to another user and cannot be selected"
            );
        }

        RecordModel created = repo.create_record(dto);
        return crow::response(201, record_to_json(created));
        });

    CROW_ROUTE(app, "/record/<int>").methods(crow::HTTPMethod::Get)([&repo](int record_id) {
        auto rec = repo.get_record_by_id(record_id);
        if (!rec.has_value()) {
            return make_error_response(404, "not_found", "Record with id " + std::to_string(record_id) + " not found");
        }
        return crow::response(200, record_to_json(rec.value()));
        });

    CROW_ROUTE(app, "/record/<int>").methods(crow::HTTPMethod::Delete)([&repo](int record_id) {
        if (!repo.delete_record(record_id)) {
            return make_error_response(404, "not_found", "Record with id " + std::to_string(record_id) + " not found");
        }
        return crow::response(204);
        });

    CROW_ROUTE(app, "/record").methods(crow::HTTPMethod::Get)([&repo](const crow::request& req) {
        const char* user_id_raw = req.url_params.get("user_id");
        const char* category_id_raw = req.url_params.get("category_id");

        bool has_user = (user_id_raw != nullptr && std::string(user_id_raw).size() > 0);
        bool has_cat = (category_id_raw != nullptr && std::string(category_id_raw).size() > 0);

        if (!has_user && !has_cat) {
            return make_error_response(
                400,
                "invalid_request",
                "At least one query parameter ('user_id' or 'category_id') is required for filtration"
            );
        }

        std::optional<int> filter_uid = std::nullopt;
        std::optional<int> filter_cid = std::nullopt;

        if (has_user) {
            int val = 0;
            if (!try_parse_int(user_id_raw, val) || val <= 0) {
                return make_error_response(400, "invalid_request", "Query parameter 'user_id' must be a positive integer");
            }
            filter_uid = val;
        }
        if (has_cat) {
            int val = 0;
            if (!try_parse_int(category_id_raw, val) || val <= 0) {
                return make_error_response(400, "invalid_request", "Query parameter 'category_id' must be a positive integer");
            }
            filter_cid = val;
        }

        auto records = repo.filter_records(filter_uid, filter_cid);
        std::vector<crow::json::wvalue> list;
        for (const auto& r : records) list.push_back(record_to_json(r));
        crow::json::wvalue res = std::move(list);
        return crow::response(200, res);
        });

    try {
        app.port(8080).multithreaded().run();
    }
    catch (const std::exception& e) {
        std::cerr << "Server startup error: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}