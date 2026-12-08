#pragma once

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <pqxx/pqxx>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

class DatabaseMigrator {
public:
    static void wait_and_migrate(const std::string& conn_str, const std::string& migrations_dir = "migrations") {
        const int max_retries = 15;
        for (int attempt = 1; attempt <= max_retries; ++attempt) {
            try {
                pqxx::connection conn(conn_str);
                if (conn.is_open()) {
                    apply_migrations(conn, migrations_dir);
                    return;
                }
            }
            catch (const std::exception& e) {
                std::cerr << "[DB] Waiting for PostgreSQL (attempt " << attempt << "/" << max_retries
                    << "): " << e.what() << std::endl;
                std::this_thread::sleep_for(std::chrono::seconds(2));
            }
        }
        throw std::runtime_error("Failed to connect to PostgreSQL after maximum retries");
    }

private:
    static void apply_migrations(pqxx::connection& conn, const std::string& migrations_dir) {
        {
            pqxx::work tx(conn);
            tx.exec(
                "CREATE TABLE IF NOT EXISTS schema_migrations ("
                "version VARCHAR(255) PRIMARY KEY, "
                "applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW())"
            );
            tx.commit();
        }

        if (!fs::exists(migrations_dir) || !fs::is_directory(migrations_dir)) {
            std::cerr << "[Migrator] Directory not found: " << migrations_dir << std::endl;
            return;
        }

        std::vector<fs::path> sql_files;
        for (const auto& entry : fs::directory_iterator(migrations_dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".sql") {
                sql_files.push_back(entry.path());
            }
        }
        std::sort(sql_files.begin(), sql_files.end());

        for (const auto& file_path : sql_files) {
            std::string version = file_path.filename().string();

            pqxx::work tx(conn);
            pqxx::result check = tx.exec(
                "SELECT 1 FROM schema_migrations WHERE version = $1",
                pqxx::params{ version }
            );

            if (!check.empty()) {
                tx.commit();
                continue;
            }

            std::ifstream file(file_path);
            std::stringstream buffer;
            buffer << file.rdbuf();
            std::string sql = buffer.str();

            std::cout << "[Migrator] Applying migration: " << version << std::endl;
            tx.exec(sql);
            tx.exec("INSERT INTO schema_migrations (version) VALUES ($1)", pqxx::params{ version });
            tx.commit();
        }
    }
};