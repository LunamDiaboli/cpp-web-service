#pragma once

#include "crow.h"
#include <chrono>
#include <cstdlib>
#include <jwt-cpp/traits/nlohmann-json/defaults.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <sodium.h>
#include <stdexcept>
#include <string>
#include <vector>

struct AuthContext {
    int user_id = 0;
    std::string username;
    std::vector<std::string> roles;

    bool has_role(const std::string& role) const {
        for (const auto& r : roles) {
            if (r == role) return true;
        }
        return false;
    }
};

class AuthService {
public:
    static void init() {
        if (sodium_init() < 0) {
            throw std::runtime_error("Failed to initialize libsodium");
        }
    }

    static std::string get_jwt_secret() {
        const char* secret = std::getenv("JWT_SECRET_KEY");
        if (secret != nullptr && std::string(secret).size() > 0) {
            return std::string(secret);
        }
        return "dev_jwt_secret_key_change_in_prod";
    }

    // Генерує Argon2id хеш пароля
    static std::string hash_password(const std::string& password) {
        char hashed[crypto_pwhash_STRBYTES];
        if (crypto_pwhash_str(
            hashed,
            password.c_str(),
            password.size(),
            crypto_pwhash_OPSLIMIT_INTERACTIVE,
            crypto_pwhash_MEMLIMIT_INTERACTIVE) != 0) {
            throw std::runtime_error("Out of memory while hashing password");
        }
        return std::string(hashed);
    }

    // Перевіряє пароль проти Argon2id хешу
    static bool verify_password(const std::string& password, const std::string& hashed) {
        if (hashed.empty()) return false;
        return crypto_pwhash_str_verify(
            hashed.c_str(),
            password.c_str(),
            password.size()) == 0;
    }

    // Генерує Access JWT із user_id та масивом roles у claims
    static std::string create_access_token(int user_id, const std::string& username, const std::string& role) {
        auto now = std::chrono::system_clock::now();
        nlohmann::json roles_arr = nlohmann::json::array();
        roles_arr.push_back(role);

        return jwt::create()
            .set_issuer("expense-tracker")
            .set_type("JWT")
            .set_subject(std::to_string(user_id))
            .set_payload_claim("username", jwt::claim(username))
            .set_payload_claim("roles", jwt::claim(roles_arr))
            .set_issued_at(now)
            .set_expires_at(now + std::chrono::hours(24))
            .sign(jwt::algorithm::hs256{ get_jwt_secret() });
    }

    // Перевірка заголовка Authorization: Bearer <token>
    static std::optional<crow::response> authenticate(const crow::request& req, AuthContext& out_ctx) {
        std::string auth_header = req.get_header_value("Authorization");
        const std::string prefix = "Bearer ";

        if (auth_header.size() <= prefix.size() || auth_header.compare(0, prefix.size(), prefix) != 0) {
            return make_auth_error(401, "unauthorized", "Missing or invalid Authorization header");
        }

        std::string token = auth_header.substr(prefix.size());
        try {
            auto decoded = jwt::decode(token);
            auto verifier = jwt::verify()
                .allow_algorithm(jwt::algorithm::hs256{ get_jwt_secret() })
                .with_issuer("expense-tracker");
            verifier.verify(decoded);

            out_ctx.user_id = std::stoi(decoded.get_subject());
            if (decoded.has_payload_claim("username")) {
                out_ctx.username = decoded.get_payload_claim("username").as_string();
            }

            out_ctx.roles.clear();
            if (decoded.has_payload_claim("roles")) {
                auto arr = decoded.get_payload_claim("roles").as_array();
                for (const auto& item : arr) {
                    if (item.is_string()) {
                        out_ctx.roles.push_back(item.get<std::string>());
                    }
                }
            }
            return std::nullopt;
        }
        catch (...) {
            return make_auth_error(401, "unauthorized", "Invalid or expired access token");
        }
    }

    // Перевірка JWT + наявності хоча б однієї з дозволених ролей (RBAC)
    static std::optional<crow::response> require_roles(
        const crow::request& req,
        const std::vector<std::string>& allowed_roles,
        AuthContext& out_ctx) {
        if (auto auth_err = authenticate(req, out_ctx); auth_err.has_value()) {
            return auth_err;
        }

        for (const auto& allowed : allowed_roles) {
            if (out_ctx.has_role(allowed)) {
                return std::nullopt;
            }
        }

        return make_auth_error(403, "forbidden", "Access denied: insufficient privileges");
    }

private:
    static crow::response make_auth_error(int status_code, const std::string& error_code, const std::string& message) {
        crow::json::wvalue err;
        err["error"] = error_code;
        err["message"] = message;
        return crow::response(status_code, err);
    }
};