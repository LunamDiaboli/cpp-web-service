#pragma once

#include <algorithm>
#include <chrono>
#include <crow.h>
#include <jwt-cpp/traits/nlohmann-json/traits.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <sodium.h>
#include <stdexcept>
#include <string>
#include <vector>

struct AuthClaims {
    int user_id = 0;
    std::string username;
    std::vector<std::string> roles;

    bool has_role(const std::string& role) const {
        return std::find(roles.begin(), roles.end(), role) != roles.end();
    }

    bool has_any_role(const std::vector<std::string>& allowed) const {
        for (const auto& r : allowed) {
            if (has_role(r)) return true;
        }
        return false;
    }
};

class AuthService {
public:
    explicit AuthService(std::string jwt_secret) : jwt_secret_(std::move(jwt_secret)) {
        if (sodium_init() < 0) {
            throw std::runtime_error("Failed to initialize libsodium");
        }
    }

    std::string hash_password(const std::string& password) const {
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

    bool verify_password(const std::string& password, const std::string& hash) const {
        if (hash.empty()) return false;
        return crypto_pwhash_str_verify(hash.c_str(), password.c_str(), password.size()) == 0;
    }

    std::string generate_token(int user_id, const std::string& username, const std::string& role) const {
        auto now = std::chrono::system_clock::now();
        nlohmann::json roles_json = nlohmann::json::array({ role });

        return jwt::create<jwt::traits::nlohmann_json>()
            .set_type("JWT")
            .set_issuer("expense-tracker")
            .set_subject(std::to_string(user_id))
            .set_issued_at(now)
            .set_expires_at(now + std::chrono::hours{ 24 })
            .set_payload_claim("username", jwt::basic_claim<jwt::traits::nlohmann_json>(username))
            .set_payload_claim("roles", jwt::basic_claim<jwt::traits::nlohmann_json>(roles_json))
            .sign(jwt::algorithm::hs256{ jwt_secret_ });
    }

    std::optional<AuthClaims> verify_token(const std::string& token) const {
        if (token.empty()) return std::nullopt;
        try {
            auto decoded = jwt::decode<jwt::traits::nlohmann_json>(token);
            auto verifier = jwt::verify<jwt::traits::nlohmann_json>()
                .allow_algorithm(jwt::algorithm::hs256{ jwt_secret_ })
                .with_issuer("expense-tracker");
            verifier.verify(decoded);

            AuthClaims claims;
            claims.user_id = std::stoi(decoded.get_subject());
            if (decoded.has_payload_claim("username")) {
                claims.username = decoded.get_payload_claim("username").as_string();
            }
            if (decoded.has_payload_claim("roles")) {
                auto roles_json = decoded.get_payload_claim("roles").to_json();
                if (roles_json.is_array()) {
                    for (const auto& item : roles_json) {
                        if (item.is_string()) {
                            claims.roles.push_back(item.get<std::string>());
                        }
                    }
                }
            }
            return claims;
        }
        catch (...) {
            return std::nullopt;
        }
    }

    static std::string extract_bearer_token(const std::string& header_value) {
        const std::string prefix = "Bearer ";
        if (header_value.size() > prefix.size() &&
            header_value.compare(0, prefix.size(), prefix) == 0) {
            return header_value.substr(prefix.size());
        }
        return "";
    }

    std::optional<AuthClaims> authenticate_request(const crow::request& req) const {
        std::string auth_header = req.get_header_value("Authorization");
        std::string token = extract_bearer_token(auth_header);
        if (token.empty()) return std::nullopt;
        return verify_token(token);
    }

private:
    std::string jwt_secret_;
};