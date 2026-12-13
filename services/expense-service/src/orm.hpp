#pragma once

#include "models.hpp"

#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <vector>

class ExpenseRepository {
public:
    explicit ExpenseRepository(std::string conn_str) : conn_str_(std::move(conn_str)) {}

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

    // --- Categories ---

    Category create_category(const std::string& name, std::optional<int> user_id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "INSERT INTO categories (name, user_id) VALUES ($1, $2) "
            "RETURNING id, name, user_id;",
            name, user_id);
        txn.commit();
        return map_category(res[0]);
    }

    std::optional<Category> get_category_by_id(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "SELECT id, name, user_id FROM categories WHERE id = $1;", id);
        if (res.empty()) return std::nullopt;
        return map_category(res[0]);
    }

    std::vector<Category> get_all_categories() const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec(
            "SELECT id, name, user_id FROM categories ORDER BY id ASC;");
        std::vector<Category> out;
        out.reserve(res.size());
        for (const auto& row : res) out.push_back(map_category(row));
        return out;
    }

    std::vector<Category> get_categories_for_user(int user_id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "SELECT id, name, user_id FROM categories "
            "WHERE user_id IS NULL OR user_id = $1 ORDER BY id ASC;",
            user_id);
        std::vector<Category> out;
        out.reserve(res.size());
        for (const auto& row : res) out.push_back(map_category(row));
        return out;
    }

    bool delete_category(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "DELETE FROM categories WHERE id = $1 RETURNING id;", id);
        txn.commit();
        return !res.empty();
    }

    // --- Records ---

    Record create_record(int user_id,
        int category_id,
        double amount,
        const std::string& frozen_time = "") const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        pqxx::result res;
        if (!frozen_time.empty()) {
            res = txn.exec_params(
                "INSERT INTO records (user_id, category_id, amount, created_at) "
                "VALUES ($1, $2, $3, $4::timestamptz) "
                "RETURNING id, user_id, category_id, amount, "
                "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at;",
                user_id, category_id, amount, frozen_time);
        }
        else {
            res = txn.exec_params(
                "INSERT INTO records (user_id, category_id, amount) "
                "VALUES ($1, $2, $3) "
                "RETURNING id, user_id, category_id, amount, "
                "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at;",
                user_id, category_id, amount);
        }
        txn.commit();
        return map_record(res[0]);
    }

    std::optional<Record> get_record_by_id(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "SELECT id, user_id, category_id, amount, "
            "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at "
            "FROM records WHERE id = $1;",
            id);
        if (res.empty()) return std::nullopt;
        return map_record(res[0]);
    }

    std::vector<Record> filter_records(std::optional<int> user_id,
        std::optional<int> category_id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        pqxx::result res;
        if (user_id.has_value() && category_id.has_value()) {
            res = txn.exec_params(
                "SELECT id, user_id, category_id, amount, "
                "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at "
                "FROM records WHERE user_id = $1 AND category_id = $2 ORDER BY id ASC;",
                *user_id, *category_id);
        }
        else if (user_id.has_value()) {
            res = txn.exec_params(
                "SELECT id, user_id, category_id, amount, "
                "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at "
                "FROM records WHERE user_id = $1 ORDER BY id ASC;",
                *user_id);
        }
        else if (category_id.has_value()) {
            res = txn.exec_params(
                "SELECT id, user_id, category_id, amount, "
                "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at "
                "FROM records WHERE category_id = $1 ORDER BY id ASC;",
                *category_id);
        }
        else {
            res = txn.exec(
                "SELECT id, user_id, category_id, amount, "
                "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at "
                "FROM records ORDER BY id ASC;");
        }
        std::vector<Record> out;
        out.reserve(res.size());
        for (const auto& row : res) out.push_back(map_record(row));
        return out;
    }

    bool delete_record(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work txn(conn);
        auto res = txn.exec_params(
            "DELETE FROM records WHERE id = $1 RETURNING id;", id);
        txn.commit();
        return !res.empty();
    }

private:
    std::string conn_str_;

    static Category map_category(const pqxx::row& row) {
        Category c;
        c.id = row["id"].as<int>();
        c.name = row["name"].as<std::string>();
        if (!row["user_id"].is_null()) {
            c.user_id = row["user_id"].as<int>();
        }
        return c;
    }

    static Record map_record(const pqxx::row& row) {
        Record r;
        r.id = row["id"].as<int>();
        r.user_id = row["user_id"].as<int>();
        r.category_id = row["category_id"].as<int>();
        r.amount = row["amount"].as<double>();
        r.created_at = row["created_at"].as<std::string>();
        return r;
    }
};