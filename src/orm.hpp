#pragma once

#include "models.hpp"
#include "schemas.hpp"
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <vector>

class OrmRepository {
public:
    explicit OrmRepository(std::string conn_str) : conn_str_(std::move(conn_str)) {}

    bool ping() const {
        try {
            pqxx::connection conn(conn_str_);
            pqxx::work tx(conn);
            tx.exec("SELECT 1");
            tx.commit();
            return true;
        }
        catch (...) {
            return false;
        }
    }

    // User orm
    std::vector<UserModel> get_all_users() const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec("SELECT id, name FROM users ORDER BY id ASC");
        std::vector<UserModel> result;
        for (const auto& row : r) {
            result.push_back(UserModel{ row["id"].as<int>(), row["name"].as<std::string>() });
        }
        tx.commit();
        return result;
    }

    std::optional<UserModel> get_user_by_id(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec("SELECT id, name FROM users WHERE id = $1", pqxx::params{ id });
        tx.commit();
        if (r.empty()) return std::nullopt;
        return UserModel{ r[0]["id"].as<int>(), r[0]["name"].as<std::string>() };
    }

    UserModel create_user(const CreateUserDTO& dto) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "INSERT INTO users (name) VALUES ($1) RETURNING id, name",
            pqxx::params{ dto.name }
        );
        tx.commit();
        return UserModel{ r[0]["id"].as<int>(), r[0]["name"].as<std::string>() };
    }

    bool delete_user(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec("DELETE FROM users WHERE id = $1 RETURNING id", pqxx::params{ id });
        tx.commit();
        return !r.empty();
    }

    // Category orm (Варіант 2: Глобальні + Персональні)
    // Якщо user_id не вказано -> повертає лише глобальні категорії (user_id IS NULL).
    // Якщо user_id вказано -> повертає глобальні + персональні категорії цього користувача.
    std::vector<CategoryModel> get_visible_categories(std::optional<int> viewer_user_id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r;

        if (viewer_user_id.has_value()) {
            r = tx.exec(
                "SELECT id, name, user_id FROM categories "
                "WHERE user_id IS NULL OR user_id = $1 ORDER BY id ASC",
                pqxx::params{ viewer_user_id.value() }
            );
        }
        else {
            r = tx.exec(
                "SELECT id, name, user_id FROM categories "
                "WHERE user_id IS NULL ORDER BY id ASC"
            );
        }

        std::vector<CategoryModel> result;
        for (const auto& row : r) {
            result.push_back(map_category(row));
        }
        tx.commit();
        return result;
    }

    std::optional<CategoryModel> get_category_by_id(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "SELECT id, name, user_id FROM categories WHERE id = $1",
            pqxx::params{ id }
        );
        tx.commit();
        if (r.empty()) return std::nullopt;
        return map_category(r[0]);
    }

    CategoryModel create_category(const CreateCategoryDTO& dto) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "INSERT INTO categories (name, user_id) VALUES ($1, $2) RETURNING id, name, user_id",
            pqxx::params{ dto.name, dto.user_id }
        );
        tx.commit();
        return map_category(r[0]);
    }

    bool delete_category(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec("DELETE FROM categories WHERE id = $1 RETURNING id", pqxx::params{ id });
        tx.commit();
        return !r.empty();
    }

    // Record orm
    RecordModel create_record(const CreateRecordDTO& dto) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "INSERT INTO records (user_id, category_id, created_at, amount) "
            "VALUES ($1, $2, $3::timestamptz, $4) "
            "RETURNING id, user_id, category_id, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at, amount",
            pqxx::params{ dto.user_id, dto.category_id, dto.created_at, dto.amount }
        );
        tx.commit();
        return map_record(r[0]);
    }

    std::optional<RecordModel> get_record_by_id(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "SELECT id, user_id, category_id, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at, amount "
            "FROM records WHERE id = $1",
            pqxx::params{ id }
        );
        tx.commit();
        if (r.empty()) return std::nullopt;
        return map_record(r[0]);
    }

    std::vector<RecordModel> filter_records(std::optional<int> user_id, std::optional<int> category_id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r;

        if (user_id.has_value() && category_id.has_value()) {
            r = tx.exec(
                "SELECT id, user_id, category_id, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at, amount "
                "FROM records WHERE user_id = $1 AND category_id = $2 ORDER BY id ASC",
                pqxx::params{ user_id.value(), category_id.value() }
            );
        }
        else if (user_id.has_value()) {
            r = tx.exec(
                "SELECT id, user_id, category_id, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at, amount "
                "FROM records WHERE user_id = $1 ORDER BY id ASC",
                pqxx::params{ user_id.value() }
            );
        }
        else {
            r = tx.exec(
                "SELECT id, user_id, category_id, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at, amount "
                "FROM records WHERE category_id = $1 ORDER BY id ASC",
                pqxx::params{ category_id.value() }
            );
        }

        std::vector<RecordModel> result;
        for (const auto& row : r) {
            result.push_back(map_record(row));
        }
        tx.commit();
        return result;
    }

    bool delete_record(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec("DELETE FROM records WHERE id = $1 RETURNING id", pqxx::params{ id });
        tx.commit();
        return !r.empty();
    }

private:
    std::string conn_str_;

    static CategoryModel map_category(const pqxx::row& row) {
        std::optional<int> uid = row["user_id"].is_null()
            ? std::nullopt
            : std::optional<int>(row["user_id"].as<int>());
        return CategoryModel{ row["id"].as<int>(), row["name"].as<std::string>(), uid };
    }

    static RecordModel map_record(const pqxx::row& row) {
        return RecordModel{
            row["id"].as<int>(),
            row["user_id"].as<int>(),
            row["category_id"].as<int>(),
            row["created_at"].as<std::string>(),
            row["amount"].as<double>()
        };
    }
};