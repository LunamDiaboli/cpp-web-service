#pragma once

#include "models.hpp"
#include <mutex>
#include <unordered_map>

class InMemoryStorage {
public:
    std::mutex mtx;

    std::unordered_map<int, User> users;
    int next_user_id = 1;

    std::unordered_map<int, Category> categories;
    int next_category_id = 1;

    std::unordered_map<int, Record> records;
    int next_record_id = 1;
};