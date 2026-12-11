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

    // User ORM
    std::vector<UserModel> get_all_users() const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "SELECT id, name, COALESCE(username, '') AS username, password_hash, role "
            "FROM users ORDER BY id ASC"
        );
        std::vector<UserModel> result;
        for (auto row : r) {
            result.push_back(map_user(row));
        }
        tx.commit();
        return result;
    }

    std::optional<UserModel> get_user_by_id(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "SELECT id, name, COALESCE(username, '') AS username, password_hash, role "
            "FROM users WHERE id = $1",
            pqxx::params{ id }
        );
        tx.commit();
        if (r.empty()) return std::nullopt;
        return map_user(r[0]);
    }

    std::optional<UserModel> get_user_by_username(const std::string& username) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "SELECT id, name, COALESCE(username, '') AS username, password_hash, role "
            "FROM users WHERE username = $1",
            pqxx::params{ username }
        );
        tx.commit();
        if (r.empty()) return std::nullopt;
        return map_user(r[0]);
    }

    UserModel create_user_with_auth(
        const std::string& name,
        const std::string& username,
        const std::string& password_hash,
        const std::string& role = "user") const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "INSERT INTO users (name, username, password_hash, role) "
            "VALUES ($1, $2, $3, $4) "
            "RETURNING id, name, COALESCE(username, '') AS username, password_hash, role",
            pqxx::params{ name, username, password_hash, role }
        );
        tx.commit();
        return map_user(r[0]);
    }

    std::optional<UserModel> update_user_role(int id, const std::string& role) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "UPDATE users SET role = $1 WHERE id = $2 "
            "RETURNING id, name, COALESCE(username, '') AS username, password_hash, role",
            pqxx::params{ role, id }
        );
        tx.commit();
        if (r.empty()) return std::nullopt;
        return map_user(r[0]);
    }

    void ensure_admin_exists(const std::string& username, const std::string& password_hash) const {
        if (get_user_by_username(username).has_value()) return;
        create_user_with_auth("Administrator", username, password_hash, "admin");
    }

    bool delete_user(int id) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec("DELETE FROM users WHERE id = $1 RETURNING id", pqxx::params{ id });
        tx.commit();
        return !r.empty();
    }

    // Category ORM (Варіант 2: Глобальні + Персональні)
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
        for (auto row : r) {
            result.push_back(map_category(row));
        }
        tx.commit();
        return result;
    }

    std::vector<CategoryModel> get_all_categories() const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec("SELECT id, name, user_id FROM categories ORDER BY id ASC");
        std::vector<CategoryModel> result;
        for (auto row : r) {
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

    // Record ORM
    RecordModel create_record(int user_id, const CreateRecordDTO& dto) const {
        pqxx::connection conn(conn_str_);
        pqxx::work tx(conn);
        pqxx::result r = tx.exec(
            "INSERT INTO records (user_id, category_id, created_at, amount) "
            "VALUES ($1, $2, $3::timestamptz, $4) "
            "RETURNING id, user_id, category_id, to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at, amount",
            pqxx::params{ user_id, dto.category_id, dto.created_at, dto.amount }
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
        for (auto row : r) {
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

    static UserModel map_user(pqxx::row_ref row) {
        return UserModel{
            row["id"].as<int>(),
            row["name"].as<std::string>(),
            row["username"].as<std::string>(),
            row["password_hash"].as<std::string>(),
            row["role"].as<std::string>()
        };
    }

    static CategoryModel map_category(pqxx::row_ref row) {
        std::optional<int> uid = row["user_id"].is_null()
            ? std::nullopt
            : std::optional<int>(row["user_id"].as<int>());
        return CategoryModel{ row["id"].as<int>(), row["name"].as<std::string>(), uid };
    }

    static RecordModel map_record(pqxx::row_ref row) {
        return RecordModel{
            row["id"].as<int>(),
            row["user_id"].as<int>(),
            row["category_id"].as<int>(),
            row["created_at"].as<std::string>(),
            row["amount"].as<double>()
        };
    }
};