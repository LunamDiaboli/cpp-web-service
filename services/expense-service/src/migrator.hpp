#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <pqxx/pqxx>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class Migrator {
public:
    static void apply_migrations(const std::string& conn_str, const std::string& migrations_dir) {
        pqxx::connection conn(conn_str);

        {
            pqxx::work txn(conn);
            txn.exec(
                "CREATE TABLE IF NOT EXISTS schema_migrations ("
                "  version VARCHAR(255) PRIMARY KEY,"
                "  applied_at TIMESTAMP WITH TIME ZONE NOT NULL DEFAULT NOW()"
                ");"
            );
            txn.commit();
        }

        if (!fs::exists(migrations_dir) || !fs::is_directory(migrations_dir)) {
            throw std::runtime_error("Migrations directory not found: " + migrations_dir);
        }

        std::vector<fs::path> files;
        for (const auto& entry : fs::directory_iterator(migrations_dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".sql") {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());

        for (const auto& file : files) {
            std::string version = file.filename().string();
            pqxx::work txn(conn);
            auto res = txn.exec_params(
                "SELECT 1 FROM schema_migrations WHERE version = $1;", version);
            if (!res.empty()) {
                continue;
            }

            std::ifstream in(file);
            if (!in.is_open()) {
                throw std::runtime_error("Cannot open migration file: " + file.string());
            }
            std::stringstream buffer;
            buffer << in.rdbuf();

            std::cout << "[expense-service] Applying migration: " << version << std::endl;
            txn.exec(buffer.str());
            txn.exec_params("INSERT INTO schema_migrations (version) VALUES ($1);", version);
            txn.commit();
        }
    }
};