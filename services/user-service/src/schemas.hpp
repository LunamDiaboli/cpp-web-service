#pragma once

#include <crow.h>
#include <optional>
#include <string>

struct RegisterDTO {
    std::string username;
    std::string password;
    std::string name;

    static std::optional<RegisterDTO> from_json(const crow::json::rvalue& body, std::string& error) {
        if (!body || body.t() != crow::json::type::Object) {
            error = "Request body must be a JSON object";
            return std::nullopt;
        }
        if (!body.has("username") || body["username"].t() != crow::json::type::String) {
            error = "Field 'username' is required and must be a string";
            return std::nullopt;
        }
        if (!body.has("password") || body["password"].t() != crow::json::type::String) {
            error = "Field 'password' is required and must be a string";
            return std::nullopt;
        }
        std::string username = body["username"].s();
        std::string password = body["password"].s();
        std::string name = username;

        if (body.has("name")) {
            if (body["name"].t() != crow::json::type::String) {
                error = "Field 'name' must be a string";
                return std::nullopt;
            }
            name = body["name"].s();
        }

        if (username.size() < 3 || username.size() > 100) {
            error = "Field 'username' must be between 3 and 100 characters";
            return std::nullopt;
        }
        if (password.size() < 6) {
            error = "Field 'password' must be at least 6 characters";
            return std::nullopt;
        }
        if (name.empty() || name.size() > 255) {
            error = "Field 'name' must be between 1 and 255 characters";
            return std::nullopt;
        }

        return RegisterDTO{ username, password, name };
    }
};

struct LoginDTO {
    std::string username;
    std::string password;

    static std::optional<LoginDTO> from_json(const crow::json::rvalue& body, std::string& error) {
        if (!body || body.t() != crow::json::type::Object) {
            error = "Request body must be a JSON object";
            return std::nullopt;
        }
        if (!body.has("username") || body["username"].t() != crow::json::type::String ||
            !body.has("password") || body["password"].t() != crow::json::type::String) {
            error = "Fields 'username' and 'password' are required strings";
            return std::nullopt;
        }
        std::string username = body["username"].s();
        std::string password = body["password"].s();
        if (username.empty() || password.empty()) {
            error = "Fields 'username' and 'password' cannot be empty";
            return std::nullopt;
        }
        return LoginDTO{ username, password };
    }
};

struct UpdateRoleDTO {
    std::string role;

    static std::optional<UpdateRoleDTO> from_json(const crow::json::rvalue& body, std::string& error) {
        if (!body || body.t() != crow::json::type::Object) {
            error = "Request body must be a JSON object";
            return std::nullopt;
        }
        if (!body.has("role") || body["role"].t() != crow::json::type::String) {
            error = "Field 'role' is required and must be a string";
            return std::nullopt;
        }
        std::string role = body["role"].s();
        if (role != "user" && role != "auditor" && role != "admin") {
            error = "Role must be one of: user, auditor, admin";
            return std::nullopt;
        }
        return UpdateRoleDTO{ role };
    }
};