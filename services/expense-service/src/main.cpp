#include "grpc_client.hpp"
#include "json_rpc.hpp"
#include "migrator.hpp"
#include "models.hpp"
#include "orm.hpp"
#include "telemetry.hpp"

#include <chrono>
#include <crow.h>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <thread>

static std::string get_env_or(const char* name, const std::string& fallback) {
    const char* val = std::getenv(name);
    return (val && *val) ? std::string(val) : fallback;
}

static std::string current_utc_iso8601() {
    std::string frozen = get_env_or("TEST_FROZEN_TIME", "");
    if (!frozen.empty()) return frozen;

    std::time_t now = std::time(nullptr);
    std::tm utc_tm{};
    gmtime_r(&now, &utc_tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc_tm);
    return std::string(buf);
}

static crow::response json_res(int code, const nlohmann::json& j) {
    crow::response res(code, j.dump());
    res.set_header("Content-Type", "application/json");
    return res;
}

static crow::response json_error(int code, const std::string& err, const std::string& msg) {
    return json_res(code, { { "error", err },{ "message", msg } });
}

static std::optional<int> parse_query_int(const crow::request& req, const char* key, bool& invalid) {
    invalid = false;
    const char* val = req.url_params.get(key);
    if (!val) return std::nullopt;
    try {
        size_t pos = 0;
        std::string s(val);
        int parsed = std::stoi(s, &pos);
        if (pos != s.size() || parsed <= 0) {
            invalid = true;
            return std::nullopt;
        }
        return parsed;
    }
    catch (...) {
        invalid = true;
        return std::nullopt;
    }
}

static std::map<std::string, std::string> extract_crow_headers(const crow::request& req) {
    std::map<std::string, std::string> headers;
    for (const auto& kv : req.headers) {
        headers[telemetry::to_lower_copy(kv.first)] = kv.second;
    }
    return headers;
}

template <typename Handler>
static crow::response observe_http(const std::string& method,
    const std::string& route,
    const crow::request& req,
    Handler&& handler) {
    auto start = std::chrono::steady_clock::now();
    auto headers = extract_crow_headers(req);
    telemetry::ScopedSpan span("HTTP " + method + " " + route, headers);
    span->SetAttribute("http.method", method);
    span->SetAttribute("http.route", route);

    crow::response res = handler();

    auto end = std::chrono::steady_clock::now();
    double duration_ms =
        std::chrono::duration<double, std::milli>(end - start).count();

    span->SetAttribute("http.status_code", res.code);
    auto [trace_id, _] = telemetry::current_trace_and_span_id();
    res.add_header("X-Trace-Id", trace_id);

    telemetry::Manager::instance().record_http_request(method, route, res.code, duration_ms);
    telemetry::log_json("INFO", "HTTP request completed",
        { { "method", method },
         { "route", route },
         { "status", res.code },
         { "duration_ms", duration_ms } });
    return res;
}

int main() {
    telemetry::Manager::instance().init("expense-service");
    telemetry::log_json("INFO", "Starting expense-service with OpenTelemetry");

    const std::string db_url = get_env_or(
        "DATABASE_URL", "postgresql://postgres:postgres_password@expense_db:5432/expense_db");
    const int http_port = std::stoi(get_env_or("HTTP_PORT", "8082"));
    const std::string user_grpc_addr = get_env_or("USER_SERVICE_GRPC_ADDR", "user_service:50051");
    const std::string frozen_time = get_env_or("TEST_FROZEN_TIME", "");

    bool migrated = false;
    for (int attempt = 1; attempt <= 15; ++attempt) {
        try {
            Migrator::apply_migrations(db_url, "./migrations");
            migrated = true;
            break;
        }
        catch (const std::exception& e) {
            telemetry::log_json("WARN", "Migration attempt failed",
                { { "attempt", attempt },{ "error", e.what() } });
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
    if (!migrated) {
        telemetry::log_json("ERROR", "Fatal: could not connect to expense_db");
        return 1;
    }

    ExpenseRepository repo(db_url);
    AuthGrpcClient auth_client(user_grpc_addr);
    JsonRpcDispatcher rpc_dispatcher(auth_client, repo, frozen_time);

    crow::SimpleApp app;
    app.loglevel(crow::LogLevel::Warning);

    // --- Healthchecks ---
    CROW_ROUTE(app, "/healthz/live").methods(crow::HTTPMethod::Get)([](const crow::request& req) {
        return observe_http("GET", "/healthz/live", req, []() {
            return json_res(200, {
                { "status", "alive" },
                { "service", "expense-service" },
                { "timestamp", current_utc_iso8601() }
                });
            });
        });

    CROW_ROUTE(app, "/healthz/ready").methods(crow::HTTPMethod::Get)(
        [&repo](const crow::request& req) {
            return observe_http("GET", "/healthz/ready", req, [&repo]() {
                bool ok = repo.ping();
                return json_res(ok ? 200 : 503, {
                    { "status", ok ? "ready" : "not_ready" },
                    { "service", "expense-service" },
                    { "database", ok ? "connected" : "disconnected" },
                    { "timestamp", current_utc_iso8601() }
                    });
                });
        });

    // --- JSON-RPC 2.0 ---
    CROW_ROUTE(app, "/rpc").methods(crow::HTTPMethod::Post)(
        [&rpc_dispatcher](const crow::request& req) {
            return observe_http("POST", "/rpc", req, [&rpc_dispatcher, &req]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto result = rpc_dispatcher.handle_raw_body(req.body, token);
                if (!result.has_value()) {
                    return crow::response(204);
                }
                return json_res(200, *result);
                });
        });

    // --- Categories REST API ---
    CROW_ROUTE(app, "/category").methods(crow::HTTPMethod::Get)(
        [&auth_client, &repo](const crow::request& req) {
            return observe_http("GET", "/category", req, [&auth_client, &repo, &req]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto auth = auth_client.validate_token(token, { "user", "auditor", "admin" });
                if (!auth.ok) {
                    return json_error(auth.http_status, auth.error_code, auth.error_message);
                }

                bool invalid_uid = false;
                auto query_uid = parse_query_int(req, "user_id", invalid_uid);
                if (invalid_uid) {
                    return json_error(400, "invalid_request", "Query parameter 'user_id' must be a positive integer");
                }

                if (!auth.has_any_role({ "auditor", "admin" }) &&
                    query_uid.has_value() && *query_uid != auth.user_id) {
                    return json_error(404, "not_found", "Categories not found");
                }

                std::vector<Category> cats;
                {
                    telemetry::ScopedSpan db_span(
                        "DB expense_db.get_categories", opentelemetry::trace::SpanKind::kClient);
                    db_span->SetAttribute("db.system", "postgresql");
                    db_span->SetAttribute("db.name", "expense_db");
                    if (auth.has_any_role({ "auditor", "admin" })) {
                        cats = query_uid.has_value()
                            ? repo.get_categories_for_user(*query_uid)
                            : repo.get_all_categories();
                    }
                    else {
                        cats = repo.get_categories_for_user(auth.user_id);
                    }
                }

                nlohmann::json arr = nlohmann::json::array();
                for (const auto& c : cats) arr.push_back(c.to_json());
                return json_res(200, arr);
                });
        });

    CROW_ROUTE(app, "/category").methods(crow::HTTPMethod::Post)(
        [&auth_client, &repo](const crow::request& req) {
            return observe_http("POST", "/category", req, [&auth_client, &repo, &req]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto auth = auth_client.validate_token(token, { "user", "admin" });
                if (!auth.ok) {
                    return json_error(auth.http_status, auth.error_code, auth.error_message);
                }

                nlohmann::json body;
                try {
                    body = nlohmann::json::parse(req.body);
                }
                catch (...) {
                    return json_error(400, "validation_error", "Invalid JSON body");
                }
                if (!body.is_object() || !body.contains("name") || !body["name"].is_string() ||
                    body["name"].get<std::string>().empty()) {
                    return json_error(400, "validation_error", "Field 'name' is required and must be a non-empty string");
                }

                std::optional<int> owner_id = auth.user_id;
                if (body.contains("user_id")) {
                    if (body["user_id"].is_null()) {
                        if (!auth.has_role("admin")) {
                            return json_error(403, "forbidden", "Only admin can create global categories");
                        }
                        owner_id = std::nullopt;
                    }
                    else if (body["user_id"].is_number_integer() && body["user_id"].get<int>() > 0) {
                        int requested_uid = body["user_id"].get<int>();
                        if (!auth.has_role("admin") && requested_uid != auth.user_id) {
                            return json_error(403, "forbidden", "Cannot create category for another user");
                        }
                        owner_id = requested_uid;
                    }
                    else {
                        return json_error(400, "validation_error", "Field 'user_id' must be a positive integer or null");
                    }
                }

                Category created = [&]() {
                    telemetry::ScopedSpan db_span(
                        "DB expense_db.create_category", opentelemetry::trace::SpanKind::kClient);
                    db_span->SetAttribute("db.system", "postgresql");
                    db_span->SetAttribute("db.name", "expense_db");
                    return repo.create_category(body["name"].get<std::string>(), owner_id);
                    }();
                return json_res(201, created.to_json());
                });
        });

    CROW_ROUTE(app, "/category/global").methods(crow::HTTPMethod::Post)(
        [&auth_client, &repo](const crow::request& req) {
            return observe_http("POST", "/category/global", req, [&auth_client, &repo, &req]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto auth = auth_client.validate_token(token, { "admin" });
                if (!auth.ok) {
                    return json_error(auth.http_status, auth.error_code, auth.error_message);
                }

                nlohmann::json body;
                try {
                    body = nlohmann::json::parse(req.body);
                }
                catch (...) {
                    return json_error(400, "validation_error", "Invalid JSON body");
                }
                if (!body.is_object() || !body.contains("name") || !body["name"].is_string() ||
                    body["name"].get<std::string>().empty()) {
                    return json_error(400, "validation_error", "Field 'name' is required and must be a non-empty string");
                }

                Category created = [&]() {
                    telemetry::ScopedSpan db_span(
                        "DB expense_db.create_global_category", opentelemetry::trace::SpanKind::kClient);
                    db_span->SetAttribute("db.system", "postgresql");
                    db_span->SetAttribute("db.name", "expense_db");
                    return repo.create_category(body["name"].get<std::string>(), std::nullopt);
                    }();
                return json_res(201, created.to_json());
                });
        });

    CROW_ROUTE(app, "/category/<int>").methods(crow::HTTPMethod::Delete)(
        [&auth_client, &repo](const crow::request& req, int category_id) {
            return observe_http("DELETE", "/category/{id}", req, [&auth_client, &repo, &req, category_id]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto auth = auth_client.validate_token(token, { "user", "admin" });
                if (!auth.ok) {
                    return json_error(auth.http_status, auth.error_code, auth.error_message);
                }

                auto cat = repo.get_category_by_id(category_id);
                if (!cat.has_value()) {
                    return json_error(404, "not_found", "Category not found");
                }
                if (!auth.has_role("admin")) {
                    if (!cat->user_id.has_value()) {
                        return json_error(403, "forbidden", "Users cannot delete global categories");
                    }
                    if (*cat->user_id != auth.user_id) {
                        return json_error(404, "not_found", "Category not found");
                    }
                }

                repo.delete_category(category_id);
                return crow::response(204);
                });
        });

    // --- Records REST API ---
    CROW_ROUTE(app, "/record").methods(crow::HTTPMethod::Post)(
        [&auth_client, &repo, &frozen_time](const crow::request& req) {
            return observe_http("POST", "/record", req, [&auth_client, &repo, &frozen_time, &req]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto auth = auth_client.validate_token(token, { "user", "admin" });
                if (!auth.ok) {
                    return json_error(auth.http_status, auth.error_code, auth.error_message);
                }

                nlohmann::json body;
                try {
                    body = nlohmann::json::parse(req.body);
                }
                catch (...) {
                    return json_error(400, "validation_error", "Invalid JSON body");
                }
                if (!body.is_object() ||
                    !body.contains("category_id") || !body["category_id"].is_number_integer() ||
                    !body.contains("amount") || !body["amount"].is_number()) {
                    return json_error(400, "validation_error", "Fields 'category_id' (int) and 'amount' (number) are required");
                }

                int category_id = body["category_id"].get<int>();
                double amount = body["amount"].get<double>();
                if (category_id <= 0 || amount <= 0.0) {
                    return json_error(400, "validation_error", "Fields 'category_id' and 'amount' must be positive");
                }

                int target_user_id = auth.user_id;
                if (body.contains("user_id") && !body["user_id"].is_null()) {
                    if (!body["user_id"].is_number_integer() || body["user_id"].get<int>() <= 0) {
                        return json_error(400, "validation_error", "Field 'user_id' must be a positive integer");
                    }
                    int requested_uid = body["user_id"].get<int>();
                    if (!auth.has_role("admin") && requested_uid != auth.user_id) {
                        return json_error(403, "forbidden", "Users can only create records for themselves");
                    }
                    target_user_id = requested_uid;
                }

                auto cat = repo.get_category_by_id(category_id);
                if (!cat.has_value()) {
                    return json_error(404, "not_found", "Category not found");
                }
                if (cat->user_id.has_value() && *cat->user_id != target_user_id) {
                    return json_error(400, "category_access_denied", "Category belongs to another user");
                }

                Record created = [&]() {
                    telemetry::ScopedSpan db_span(
                        "DB expense_db.create_record", opentelemetry::trace::SpanKind::kClient);
                    db_span->SetAttribute("db.system", "postgresql");
                    db_span->SetAttribute("db.name", "expense_db");
                    db_span->SetAttribute("db.operation", "INSERT");
                    return repo.create_record(target_user_id, category_id, amount, frozen_time);
                    }();
                telemetry::Manager::instance().record_expense_created(amount);
                telemetry::log_json("INFO", "Expense record created",
                    { { "record_id", created.id },
                     { "user_id", target_user_id },
                     { "amount", amount } });
                return json_res(201, created.to_json());
                });
        });

    CROW_ROUTE(app, "/record/<int>").methods(crow::HTTPMethod::Get)(
        [&auth_client, &repo](const crow::request& req, int record_id) {
            return observe_http("GET", "/record/{id}", req, [&auth_client, &repo, &req, record_id]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto auth = auth_client.validate_token(token, { "user", "auditor", "admin" });
                if (!auth.ok) {
                    return json_error(auth.http_status, auth.error_code, auth.error_message);
                }

                auto rec = repo.get_record_by_id(record_id);
                if (!rec.has_value()) {
                    return json_error(404, "not_found", "Record not found");
                }
                if (!auth.has_any_role({ "auditor", "admin" }) && rec->user_id != auth.user_id) {
                    return json_error(404, "not_found", "Record not found");
                }
                return json_res(200, rec->to_json());
                });
        });

    CROW_ROUTE(app, "/record").methods(crow::HTTPMethod::Get)(
        [&auth_client, &repo](const crow::request& req) {
            return observe_http("GET", "/record", req, [&auth_client, &repo, &req]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto auth = auth_client.validate_token(token, { "user", "auditor", "admin" });
                if (!auth.ok) {
                    return json_error(auth.http_status, auth.error_code, auth.error_message);
                }

                bool bad_uid = false;
                bool bad_cid = false;
                auto filter_uid = parse_query_int(req, "user_id", bad_uid);
                auto filter_cid = parse_query_int(req, "category_id", bad_cid);
                if (bad_uid || bad_cid) {
                    return json_error(400, "invalid_request", "Query parameters must be positive integers");
                }

                if (auth.has_any_role({ "auditor", "admin" })) {
                    if (!filter_uid.has_value() && !filter_cid.has_value()) {
                        return json_error(
                            400,
                            "invalid_request",
                            "At least one query parameter ('user_id' or 'category_id') is required for filtration");
                    }
                }
                else {
                    if (filter_uid.has_value() && *filter_uid != auth.user_id) {
                        return json_error(404, "not_found", "Records not found");
                    }
                    filter_uid = auth.user_id;
                }

                auto records = [&]() {
                    telemetry::ScopedSpan db_span(
                        "DB expense_db.filter_records", opentelemetry::trace::SpanKind::kClient);
                    db_span->SetAttribute("db.system", "postgresql");
                    db_span->SetAttribute("db.name", "expense_db");
                    return repo.filter_records(filter_uid, filter_cid);
                    }();
                nlohmann::json arr = nlohmann::json::array();
                for (const auto& r : records) arr.push_back(r.to_json());
                return json_res(200, arr);
                });
        });

    CROW_ROUTE(app, "/record/<int>").methods(crow::HTTPMethod::Delete)(
        [&auth_client, &repo](const crow::request& req, int record_id) {
            return observe_http("DELETE", "/record/{id}", req, [&auth_client, &repo, &req, record_id]() {
                std::string token = AuthGrpcClient::extract_bearer_token(
                    req.get_header_value("Authorization"));
                auto auth = auth_client.validate_token(token, { "user", "admin" });
                if (!auth.ok) {
                    return json_error(auth.http_status, auth.error_code, auth.error_message);
                }

                auto rec = repo.get_record_by_id(record_id);
                if (!rec.has_value()) {
                    return json_error(404, "not_found", "Record not found");
                }
                if (!auth.has_role("admin") && rec->user_id != auth.user_id) {
                    return json_error(404, "not_found", "Record not found");
                }

                repo.delete_record(record_id);
                return crow::response(204);
                });
        });

    telemetry::log_json("INFO", "Expense HTTP server starting",
        { { "http_port", http_port },{ "user_service_grpc", user_grpc_addr } });
    app.port(http_port).multithreaded().run();
    return 0;
}