#include "auth.hpp"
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

void seed_initial_admin(const OrmRepository& repo) {
    const char* admin_user = std::getenv("ADMIN_USERNAME");
    const char* admin_pass = std::getenv("ADMIN_PASSWORD");
    if (admin_user != nullptr && admin_pass != nullptr &&
        std::string(admin_user).size() > 0 && std::string(admin_pass).size() > 0) {
        std::string hash = AuthService::hash_password(admin_pass);
        repo.ensure_admin_exists(admin_user, hash);
    }
}

int main() {
    try {
        AuthService::init();
    }
    catch (const std::exception& e) {
        std::cerr << "Fatal crypto init error: " << e.what() << std::endl;
        return 1;
    }

    std::string db_url = get_database_url();

    try {
        DatabaseMigrator::wait_and_migrate(db_url, "migrations");
    }
    catch (const std::exception& e) {
        std::cerr << "Fatal migration error: " << e.what() << std::endl;
        return 1;
    }

    OrmRepository repo(db_url);
    try {
        seed_initial_admin(repo);
    }
    catch (const std::exception& e) {
        std::cerr << "Warning: failed to seed admin user: " << e.what() << std::endl;
    }

    crow::SimpleApp app;

    // Публічні маршрути: Healthcheck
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

    // Публічні маршрути: реєстрація та логін
    CROW_ROUTE(app, "/register").methods(crow::HTTPMethod::Post)([&repo](const crow::request& req) {
        auto body = crow::json::load(req.body);
        RegisterDTO dto;
        ValidationResult val = RegisterSchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        if (repo.get_user_by_username(dto.username).has_value()) {
            return make_error_response(409, "conflict", "Username already exists");
        }

        std::string hashed = AuthService::hash_password(dto.password);
        UserModel created = repo.create_user_with_auth(dto.name, dto.username, hashed, "user");
        return crow::response(201, user_to_json(created));
        });

    CROW_ROUTE(app, "/login").methods(crow::HTTPMethod::Post)([&repo](const crow::request& req) {
        auto body = crow::json::load(req.body);
        LoginDTO dto;
        ValidationResult val = LoginSchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        auto user = repo.get_user_by_username(dto.username);
        if (!user.has_value() || !AuthService::verify_password(dto.password, user->password_hash)) {
            return make_error_response(401, "invalid_credentials", "Invalid username or password");
        }

        std::string token = AuthService::create_access_token(user->id, user->username, user->role);
        crow::json::wvalue res;
        res["access_token"] = token;
        res["token_type"] = "Bearer";
        res["user"] = user_to_json(user.value());
        return crow::response(200, res);
        });

    // User Endpoints (RBAC)
    // GET /users — лише auditor та admin (user -> 403)
    CROW_ROUTE(app, "/users").methods(crow::HTTPMethod::Get)([&repo](const crow::request& req) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "auditor", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        auto users = repo.get_all_users();
        std::vector<crow::json::wvalue> list;
        for (const auto& u : users) list.push_back(user_to_json(u));
        crow::json::wvalue res = std::move(list);
        return crow::response(200, res);
        });

    // GET /user/<id> — user бачить тільки свій (чужий -> 404), auditor/admin бачать будь-який
    CROW_ROUTE(app, "/user/<int>").methods(crow::HTTPMethod::Get)([&repo](const crow::request& req, int user_id) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "user", "auditor", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        if (ctx.has_role("user") && !ctx.has_role("admin") && !ctx.has_role("auditor") && ctx.user_id != user_id) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " not found");
        }

        auto user = repo.get_user_by_id(user_id);
        if (!user.has_value()) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " not found");
        }
        return crow::response(200, user_to_json(user.value()));
        });

    // DELETE /user/<id> — лише admin
    CROW_ROUTE(app, "/user/<int>").methods(crow::HTTPMethod::Delete)([&repo](const crow::request& req, int user_id) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        if (!repo.delete_user(user_id)) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " not found");
        }
        return crow::response(204);
        });

    // PATCH /user/<id>/role — зміна ролі користувача (лише admin)
    CROW_ROUTE(app, "/user/<int>/role").methods(crow::HTTPMethod::Patch)([&repo](const crow::request& req, int user_id) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        auto body = crow::json::load(req.body);
        UpdateRoleDTO dto;
        ValidationResult val = UpdateRoleSchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        auto updated = repo.update_user_role(user_id, dto.role);
        if (!updated.has_value()) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(user_id) + " not found");
        }
        return crow::response(200, user_to_json(updated.value()));
        });

    // Category Endpoints (RBAC + Варіант №2)
    // GET /category — user бачить глобальні + свої; auditor/admin бачать усі (або за ?user_id=X)
    CROW_ROUTE(app, "/category").methods(crow::HTTPMethod::Get)([&repo](const crow::request& req) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "user", "auditor", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        const char* user_id_raw = req.url_params.get("user_id");
        bool is_privileged = ctx.has_role("admin") || ctx.has_role("auditor");

        std::vector<CategoryModel> categories;
        if (!is_privileged) {
            if (user_id_raw != nullptr && std::string(user_id_raw).size() > 0) {
                int parsed = 0;
                if (!try_parse_int(user_id_raw, parsed) || parsed <= 0) {
                    return make_error_response(400, "invalid_request", "Query parameter 'user_id' must be a positive integer");
                }
                if (parsed != ctx.user_id) {
                    return make_error_response(404, "not_found", "User with id " + std::to_string(parsed) + " not found");
                }
            }
            categories = repo.get_visible_categories(ctx.user_id);
        }
        else {
            if (user_id_raw != nullptr && std::string(user_id_raw).size() > 0) {
                int parsed = 0;
                if (!try_parse_int(user_id_raw, parsed) || parsed <= 0) {
                    return make_error_response(400, "invalid_request", "Query parameter 'user_id' must be a positive integer");
                }
                if (!repo.get_user_by_id(parsed).has_value()) {
                    return make_error_response(404, "not_found", "User with id " + std::to_string(parsed) + " not found");
                }
                categories = repo.get_visible_categories(parsed);
            }
            else {
                categories = repo.get_all_categories();
            }
        }

        std::vector<crow::json::wvalue> list;
        for (const auto& c : categories) list.push_back(category_to_json(c));
        crow::json::wvalue res = std::move(list);
        return crow::response(200, res);
        });

    // POST /category/global — створення глобальної категорії (лише admin)
    CROW_ROUTE(app, "/category/global").methods(crow::HTTPMethod::Post)([&repo](const crow::request& req) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        auto body = crow::json::load(req.body);
        CreateCategoryDTO dto;
        ValidationResult val = CategorySchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        dto.user_id = std::nullopt; // Глобальна категорія
        CategoryModel created = repo.create_category(dto);
        return crow::response(201, category_to_json(created));
        });

    // POST /category — створення персональної категорії (user для себе, admin для будь-кого; auditor -> 403)
    CROW_ROUTE(app, "/category").methods(crow::HTTPMethod::Post)([&repo](const crow::request& req) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "user", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        auto body = crow::json::load(req.body);
        CreateCategoryDTO dto;
        ValidationResult val = CategorySchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        if (!ctx.has_role("admin")) {
            if (dto.user_id.has_value() && dto.user_id.value() != ctx.user_id) {
                return make_error_response(404, "not_found", "User with id " + std::to_string(dto.user_id.value()) + " not found");
            }
            dto.user_id = ctx.user_id;
        }
        else if (dto.user_id.has_value() && !repo.get_user_by_id(dto.user_id.value()).has_value()) {
            return make_error_response(404, "not_found", "Owner user_id " + std::to_string(dto.user_id.value()) + " not found");
        }

        CategoryModel created = repo.create_category(dto);
        return crow::response(201, category_to_json(created));
        });

    // DELETE /category/<id> — admin видаляє будь-яку; user лише свою персональну; auditor -> 403
    CROW_ROUTE(app, "/category/<int>").methods(crow::HTTPMethod::Delete)([&repo](const crow::request& req, int category_id) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "user", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        auto cat = repo.get_category_by_id(category_id);
        if (!cat.has_value()) {
            return make_error_response(404, "not_found", "Category with id " + std::to_string(category_id) + " not found");
        }

        if (!ctx.has_role("admin")) {
            if (!cat->user_id.has_value()) {
                return make_error_response(403, "forbidden", "Only administrators can delete global categories");
            }
            if (cat->user_id.value() != ctx.user_id) {
                return make_error_response(404, "not_found", "Category with id " + std::to_string(category_id) + " not found");
            }
        }

        repo.delete_category(category_id);
        return crow::response(204);
        });

    // Record Endpoints (RBAC)
    // POST /record — user створює лише свої витрати; admin для будь-кого; auditor -> 403
    CROW_ROUTE(app, "/record").methods(crow::HTTPMethod::Post)([&repo](const crow::request& req) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "user", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        auto body = crow::json::load(req.body);
        CreateRecordDTO dto;
        ValidationResult val = RecordSchema::validate(body, dto);
        if (!val.is_valid) return val.to_response();

        int target_user_id = dto.user_id.value_or(ctx.user_id);
        if (!ctx.has_role("admin") && target_user_id != ctx.user_id) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(target_user_id) + " not found");
        }

        if (!repo.get_user_by_id(target_user_id).has_value()) {
            return make_error_response(404, "not_found", "User with id " + std::to_string(target_user_id) + " does not exist");
        }

        auto category = repo.get_category_by_id(dto.category_id);
        if (!category.has_value()) {
            return make_error_response(404, "not_found", "Category with id " + std::to_string(dto.category_id) + " does not exist");
        }

        if (category->user_id.has_value() && category->user_id.value() != target_user_id) {
            return make_error_response(
                400,
                "category_access_denied",
                "Personal category belongs to another user and cannot be selected"
            );
        }

        try {
            RecordModel created = repo.create_record(target_user_id, dto);
            return crow::response(201, record_to_json(created));
        }
        catch (const pqxx::data_exception&) {
            return make_error_response(400, "validation_error", "Field 'created_at' must be a valid ISO-8601 timestamp");
        }
        catch (const std::exception& e) {
            return make_error_response(500, "internal_error", e.what());
        }
        });

    // GET /record/<id> — user бачить тільки свій (чужий -> 404); auditor/admin бачать будь-який
    CROW_ROUTE(app, "/record/<int>").methods(crow::HTTPMethod::Get)([&repo](const crow::request& req, int record_id) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "user", "auditor", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        auto rec = repo.get_record_by_id(record_id);
        if (!rec.has_value()) {
            return make_error_response(404, "not_found", "Record with id " + std::to_string(record_id) + " not found");
        }

        bool is_privileged = ctx.has_role("admin") || ctx.has_role("auditor");
        if (!is_privileged && rec->user_id != ctx.user_id) {
            return make_error_response(404, "not_found", "Record with id " + std::to_string(record_id) + " not found");
        }

        return crow::response(200, record_to_json(rec.value()));
        });

    // DELETE /record/<id> — user видаляє лише свій (чужий -> 404); admin будь-який; auditor -> 403
    CROW_ROUTE(app, "/record/<int>").methods(crow::HTTPMethod::Delete)([&repo](const crow::request& req, int record_id) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "user", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

        auto rec = repo.get_record_by_id(record_id);
        if (!rec.has_value()) {
            return make_error_response(404, "not_found", "Record with id " + std::to_string(record_id) + " not found");
        }

        if (!ctx.has_role("admin") && rec->user_id != ctx.user_id) {
            return make_error_response(404, "not_found", "Record with id " + std::to_string(record_id) + " not found");
        }

        repo.delete_record(record_id);
        return crow::response(204);
        });

    // GET /record?user_id=X&category_id=Y — user лише за своїм user_id; auditor/admin за всіма
    CROW_ROUTE(app, "/record").methods(crow::HTTPMethod::Get)([&repo](const crow::request& req) {
        AuthContext ctx;
        if (auto err = AuthService::require_roles(req, { "user", "auditor", "admin" }, ctx); err.has_value()) {
            return std::move(err.value());
        }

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

        bool is_privileged = ctx.has_role("admin") || ctx.has_role("auditor");
        if (!is_privileged) {
            if (filter_uid.has_value() && filter_uid.value() != ctx.user_id) {
                return make_error_response(404, "not_found", "User with id " + std::to_string(filter_uid.value()) + " not found");
            }
            filter_uid = ctx.user_id;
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