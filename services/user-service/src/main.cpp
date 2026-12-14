#include "auth.hpp"
#include "grpc_server.hpp"
#include "migrator.hpp"
#include "models.hpp"
#include "orm.hpp"
#include "schemas.hpp"
#include "telemetry.hpp"

#include <chrono>
#include <crow.h>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <map>
#include <memory>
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

static crow::response json_error(int code, const std::string& err, const std::string& msg) {
    crow::json::wvalue body;
    body["error"] = err;
    body["message"] = msg;
    return crow::response(code, body);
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
    telemetry::Manager::instance().init("user-service");
    telemetry::log_json("INFO", "Starting user-service with OpenTelemetry");

    const std::string db_url = get_env_or(
        "DATABASE_URL", "postgresql://postgres:postgres_password@user_db:5432/user_db");
    const std::string jwt_secret = get_env_or(
        "JWT_SECRET_KEY", "dev_jwt_secret_key_change_in_prod");
    const std::string admin_username = get_env_or("ADMIN_USERNAME", "admin");
    const std::string admin_password = get_env_or("ADMIN_PASSWORD", "admin123");
    const int http_port = std::stoi(get_env_or("HTTP_PORT", "8081"));
    const std::string grpc_port = get_env_or("GRPC_PORT", "50051");

    // 1. Застосування міграцій із повторними спробами очікування БД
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
        telemetry::log_json("ERROR", "Fatal: could not connect to user_db");
        return 1;
    }

    AuthService auth(jwt_secret);
    UserRepository repo(db_url);

    // 2. Ініціалізація початкового адміністратора
    if (!repo.get_user_by_username(admin_username).has_value()) {
        std::string hash = auth.hash_password(admin_password);
        repo.create_user(admin_username, "Administrator", hash, "admin");
        telemetry::log_json("INFO", "Seeded initial admin user",
            { { "username", admin_username } });
    }

    // 3. Запуск gRPC-сервера в окремому потоці з RBACServerInterceptor
    AuthGrpcServiceImpl grpc_service(auth, repo);
    std::unordered_map<std::string, std::vector<std::string>> method_roles_map = {
        { "/auth.AuthService/ValidateToken",{ "user", "auditor", "admin" } }
    };

    grpc::ServerBuilder builder;
    std::string grpc_address = "0.0.0.0:" + grpc_port;
    builder.AddListeningPort(grpc_address, grpc::InsecureServerCredentials());
    builder.RegisterService(&grpc_service);

    std::vector<std::unique_ptr<grpc::experimental::ServerInterceptorFactoryInterface>> interceptors;
    interceptors.push_back(std::make_unique<RBACInterceptorFactory>(auth, method_roles_map));
    builder.experimental().SetInterceptorCreators(std::move(interceptors));

    std::unique_ptr<grpc::Server> grpc_server(builder.BuildAndStart());
    if (!grpc_server) {
        telemetry::log_json("ERROR", "Fatal: failed to start gRPC server",
            { { "address", grpc_address } });
        return 1;
    }
    telemetry::log_json("INFO", "gRPC server listening", { { "address", grpc_address } });

    std::thread grpc_thread([&grpc_server]() {
        grpc_server->Wait();
        });

    // 4. HTTP REST API (Crow)
    crow::SimpleApp app;
    app.loglevel(crow::LogLevel::Warning);

    CROW_ROUTE(app, "/healthz/live").methods(crow::HTTPMethod::Get)([](const crow::request& req) {
        return observe_http("GET", "/healthz/live", req, []() {
            crow::json::wvalue res;
            res["status"] = "alive";
            res["service"] = "user-service";
            res["timestamp"] = current_utc_iso8601();
            return crow::response(200, res);
            });
        });

    CROW_ROUTE(app, "/healthz/ready").methods(crow::HTTPMethod::Get)(
        [&repo](const crow::request& req) {
            return observe_http("GET", "/healthz/ready", req, [&repo]() {
                bool ok = repo.ping();
                crow::json::wvalue res;
                res["status"] = ok ? "ready" : "not_ready";
                res["service"] = "user-service";
                res["database"] = ok ? "connected" : "disconnected";
                res["timestamp"] = current_utc_iso8601();
                return crow::response(ok ? 200 : 503, res);
                });
        });

    CROW_ROUTE(app, "/register").methods(crow::HTTPMethod::Post)(
        [&auth, &repo](const crow::request& req) {
            return observe_http("POST", "/register", req, [&auth, &repo, &req]() {
                auto body = crow::json::load(req.body);
                std::string err;
                auto dto = RegisterDTO::from_json(body, err);
                if (!dto.has_value()) {
                    return json_error(400, "validation_error", err);
                }
                try {
                    std::string hash = auth.hash_password(dto->password);
                    User created;
                    {
                        telemetry::ScopedSpan db_span(
                            "DB user_db.create_user", opentelemetry::trace::SpanKind::kClient);
                        db_span->SetAttribute("db.system", "postgresql");
                        db_span->SetAttribute("db.name", "user_db");
                        created = repo.create_user(dto->username, dto->name, hash, "user");
                    }
                    telemetry::Manager::instance().record_user_registered();
                    telemetry::log_json("INFO", "User registered",
                        { { "user_id", created.id },{ "username", created.username } });
                    return crow::response(201, created.to_json());
                }
                catch (const DuplicateUserError& e) {
                    return json_error(409, "conflict", e.what());
                }
                catch (const std::exception& e) {
                    return json_error(500, "internal_error", e.what());
                }
                });
        });

    CROW_ROUTE(app, "/login").methods(crow::HTTPMethod::Post)(
        [&auth, &repo](const crow::request& req) {
            return observe_http("POST", "/login", req, [&auth, &repo, &req]() {
                auto body = crow::json::load(req.body);
                std::string err;
                auto dto = LoginDTO::from_json(body, err);
                if (!dto.has_value()) {
                    return json_error(400, "validation_error", err);
                }
                std::optional<User> user;
                {
                    telemetry::ScopedSpan db_span(
                        "DB user_db.get_user_by_username", opentelemetry::trace::SpanKind::kClient);
                    db_span->SetAttribute("db.system", "postgresql");
                    db_span->SetAttribute("db.name", "user_db");
                    user = repo.get_user_by_username(dto->username);
                }
                if (!user.has_value() || !auth.verify_password(dto->password, user->password_hash)) {
                    telemetry::log_json("WARN", "Login failed", { { "username", dto->username } });
                    return json_error(401, "unauthorized", "Invalid username or password");
                }
                std::string token = auth.generate_token(user->id, user->username, user->role);
                telemetry::log_json("INFO", "Login succeeded",
                    { { "user_id", user->id },{ "username", user->username } });
                crow::json::wvalue res;
                res["access_token"] = token;
                res["token_type"] = "Bearer";
                res["user"] = user->to_json();
                return crow::response(200, res);
                });
        });

    CROW_ROUTE(app, "/users").methods(crow::HTTPMethod::Get)(
        [&auth, &repo](const crow::request& req) {
            return observe_http("GET", "/users", req, [&auth, &repo, &req]() {
                auto claims = auth.authenticate_request(req);
                if (!claims.has_value()) {
                    return json_error(401, "unauthorized", "Valid Bearer token required");
                }
                if (!claims->has_any_role({ "auditor", "admin" })) {
                    return json_error(403, "forbidden", "Insufficient permissions");
                }
                auto users = repo.get_all_users();
                crow::json::wvalue arr = crow::json::wvalue::list();
                for (size_t i = 0; i < users.size(); ++i) {
                    arr[i] = users[i].to_json();
                }
                return crow::response(200, arr);
                });
        });

    CROW_ROUTE(app, "/user/<int>").methods(crow::HTTPMethod::Get)(
        [&auth, &repo](const crow::request& req, int user_id) {
            return observe_http("GET", "/user/{id}", req, [&auth, &repo, &req, user_id]() {
                auto claims = auth.authenticate_request(req);
                if (!claims.has_value()) {
                    return json_error(401, "unauthorized", "Valid Bearer token required");
                }
                if (!claims->has_any_role({ "auditor", "admin" }) && claims->user_id != user_id) {
                    return json_error(404, "not_found", "User not found");
                }
                auto user = repo.get_user_by_id(user_id);
                if (!user.has_value()) {
                    return json_error(404, "not_found", "User not found");
                }
                return crow::response(200, user->to_json());
                });
        });

    CROW_ROUTE(app, "/user/<int>/role").methods(crow::HTTPMethod::Patch)(
        [&auth, &repo](const crow::request& req, int user_id) {
            return observe_http("PATCH", "/user/{id}/role", req, [&auth, &repo, &req, user_id]() {
                auto claims = auth.authenticate_request(req);
                if (!claims.has_value()) {
                    return json_error(401, "unauthorized", "Valid Bearer token required");
                }
                if (!claims->has_role("admin")) {
                    return json_error(403, "forbidden", "Admin role required");
                }
                auto body = crow::json::load(req.body);
                std::string err;
                auto dto = UpdateRoleDTO::from_json(body, err);
                if (!dto.has_value()) {
                    return json_error(400, "validation_error", err);
                }
                auto updated = repo.update_user_role(user_id, dto->role);
                if (!updated.has_value()) {
                    return json_error(404, "not_found", "User not found");
                }
                telemetry::log_json("INFO", "User role updated",
                    { { "user_id", user_id },{ "role", dto->role } });
                return crow::response(200, updated->to_json());
                });
        });

    CROW_ROUTE(app, "/user/<int>").methods(crow::HTTPMethod::Delete)(
        [&auth, &repo](const crow::request& req, int user_id) {
            return observe_http("DELETE", "/user/{id}", req, [&auth, &repo, &req, user_id]() {
                auto claims = auth.authenticate_request(req);
                if (!claims.has_value()) {
                    return json_error(401, "unauthorized", "Valid Bearer token required");
                }
                if (!claims->has_role("admin")) {
                    return json_error(403, "forbidden", "Admin role required");
                }
                if (!repo.delete_user(user_id)) {
                    return json_error(404, "not_found", "User not found");
                }
                telemetry::log_json("INFO", "User deleted", { { "user_id", user_id } });
                return crow::response(204);
                });
        });

    app.port(http_port).multithreaded().run();

    grpc_server->Shutdown();
    grpc_thread.join();
    return 0;
}