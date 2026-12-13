#pragma once

#include "models.hpp"
#include <optional>
#include <pqxx/pqxx>
#include <stdexcept>
#include <string>
#include <vector>

class DuplicateUserError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class UserRepository {
public:
    explicit UserRepository(std::string conn_str) : conn_str_(std::move(conn_str)) {}

    bool ping() const {
        try {
            pqxx::connection conn(conn_str_);
            pqxx::nontransaction ntx(conn);
            ntx.exec("SELECT 1;");
            return true;
        }
        catch (...) {
            return false;
        }
    }

    User create_user(const std::string& username,
        const std::string& name,
        const std::string& password_hash,
        const std::string& role = "user") const {
        try {
            pqxx::connection conn(conn_str_);
            pqxx::work txn(conn);
            auto res = txn.exec_params(
                "INSERT INTO users (username, name, password_hash, role) "
                "VALUES ($1, $2, $3, $4) "
                "RETURNING id, username, name, password_hash, role;",
                username, name, password_hash, role);
            txn.commit();
            return map_user(res[0]);
        }
        catch (const pqxx::unique_violation&) {
            throw DuplicateUserError("Username already exists");
        }
    }

    std::vector<User> get_all_users() const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec(
            "SELECT id, username, name, password_hash, role FROM users ORDER BY id ASC;");
        std::vector<User> users;
        users.reserve(res.size());
        for (const auto& row : res) {
            users.push_back(map_user(row));
        }
        return users;
    }

    std::optional<User> get_user_by_id(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "SELECT id, username, name, password_hash, role FROM users WHERE id = $1;", id);
        if (res.empty()) return std::nullopt;
        return map_user(res[0]);
    }

    std::optional<User> get_user_by_username(const std::string& username) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "SELECT id, username, name, password_hash, role FROM users WHERE username = $1;",
            username);
        if (res.empty()) return std::nullopt;
        return map_user(res[0]);
    }

    std::optional<User> update_user_role(int id, const std::string& role) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "UPDATE users SET role = $1 WHERE id = $2 "
            "RETURNING id, username, name, password_hash, role;",
            role, id);
        txn.commit();
        if (res.empty()) return std::nullopt;
        return map_user(res[0]);
    }

    bool delete_user(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params("DELETE FROM users WHERE id = $1 RETURNING id;", id);
        txn.commit();
        return !res.empty();
    }

private:
    std::string conn_str_;

    static User map_user(const pqxx::row& row) {
        User u;
        u.id = row["id"].as<int>();
        u.username = row["username"].as<std::string>();
        u.name = row["name"].as<std::string>();
        u.password_hash = row["password_hash"].as<std::string>();
        u.role = row["role"].as<std::string>();
        return u;
    }
};