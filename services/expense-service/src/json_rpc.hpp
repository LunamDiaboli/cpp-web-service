#pragma once

#include "grpc_client.hpp"
#include "orm.hpp"
#include "telemetry.hpp"

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

class JsonRpcDispatcher {
public:
    JsonRpcDispatcher(const AuthGrpcClient& auth_client,
        const ExpenseRepository& repo,
        std::string frozen_time)
        : auth_client_(auth_client), repo_(repo), frozen_time_(std::move(frozen_time)) {
    }

    std::optional<nlohmann::json> handle_raw_body(const std::string& raw_body,
        const std::string& bearer_token) const {
        nlohmann::json payload;
        try {
            payload = nlohmann::json::parse(raw_body);
        }
        catch (...) {
            telemetry::Manager::instance().record_jsonrpc_call("parse_error", "error");
            return make_error(nullptr, -32700, "Parse error");
        }

        if (payload.is_array()) {
            if (payload.empty()) {
                telemetry::Manager::instance().record_jsonrpc_call("invalid_request", "error");
                return make_error(nullptr, -32600, "Invalid Request: empty batch");
            }
            nlohmann::json batch_response = nlohmann::json::array();
            for (const auto& item : payload) {
                auto single = handle_single_request(item, bearer_token);
                if (single.has_value()) {
                    batch_response.push_back(*single);
                }
            }
            if (batch_response.empty()) {
                return std::nullopt;
            }
            return batch_response;
        }

        if (payload.is_object()) {
            return handle_single_request(payload, bearer_token);
        }

        telemetry::Manager::instance().record_jsonrpc_call("invalid_request", "error");
        return make_error(nullptr, -32600, "Invalid Request");
    }

private:
    const AuthGrpcClient& auth_client_;
    const ExpenseRepository& repo_;
    std::string frozen_time_;

    static nlohmann::json make_result(const nlohmann::json& id, const nlohmann::json& result) {
        return {
            { "jsonrpc", "2.0" },
            { "result", result },
            { "id", id }
        };
    }

    static nlohmann::json make_error(const nlohmann::json& id,
        int code,
        const std::string& message) {
        return {
            { "jsonrpc", "2.0" },
            { "error",{ { "code", code },{ "message", message } } },
            { "id", id }
        };
    }

    std::optional<nlohmann::json> handle_single_request(const nlohmann::json& req,
        const std::string& bearer_token) const {
        if (!req.is_object()) {
            telemetry::Manager::instance().record_jsonrpc_call("invalid_request", "error");
            return make_error(nullptr, -32600, "Invalid Request");
        }

        bool is_notification = !req.contains("id");
        nlohmann::json id = is_notification ? nlohmann::json(nullptr) : req["id"];
        if (!is_notification && !(id.is_string() || id.is_number_integer() || id.is_null())) {
            telemetry::Manager::instance().record_jsonrpc_call("invalid_request", "error");
            return make_error(nullptr, -32600, "Invalid Request: 'id' must be string, integer, or null");
        }

        if (!req.contains("jsonrpc") || !req["jsonrpc"].is_string() ||
            req["jsonrpc"].get<std::string>() != "2.0" ||
            !req.contains("method") || !req["method"].is_string()) {
            telemetry::Manager::instance().record_jsonrpc_call("invalid_request", "error");
            return is_notification ? std::nullopt
                : std::optional<nlohmann::json>(make_error(id, -32600, "Invalid Request"));
        }

        std::string method = req["method"].get<std::string>();
        nlohmann::json params = req.contains("params") ? req["params"] : nlohmann::json::object();
        if (!params.is_object()) {
            telemetry::Manager::instance().record_jsonrpc_call(method, "error");
            return is_notification ? std::nullopt
                : std::optional<nlohmann::json>(
                    make_error(id, -32602, "Invalid params: 'params' must be an object"));
        }

        telemetry::ScopedSpan rpc_span("JSON-RPC " + method);
        rpc_span->SetAttribute("rpc.system", "jsonrpc");
        rpc_span->SetAttribute("rpc.method", method);

        nlohmann::json resp = dispatch_method(method, params, id, bearer_token);
        bool is_err = resp.contains("error");
        telemetry::Manager::instance().record_jsonrpc_call(method, is_err ? "error" : "ok");
        rpc_span->SetAttribute("jsonrpc.outcome", is_err ? "error" : "ok");
        telemetry::log_json(is_err ? "WARN" : "INFO", "JSON-RPC method executed",
            { { "rpc_method", method },{ "outcome", is_err ? "error" : "ok" } });

        if (is_notification) {
            return std::nullopt;
        }
        return resp;
    }

    nlohmann::json dispatch_method(const std::string& method,
        const nlohmann::json& params,
        const nlohmann::json& id,
        const std::string& bearer_token) const {
        if (method == "create_record") {
            auto auth = auth_client_.validate_token(bearer_token, { "user", "admin" });
            if (!auth.ok) {
                return make_error(id, -32001, auth.error_message);
            }

            if (!params.contains("category_id") || !params["category_id"].is_number_integer() ||
                !params.contains("amount") || !params["amount"].is_number()) {
                return make_error(id, -32602, "Invalid params: 'category_id' (int) and 'amount' (number) are required");
            }
            int category_id = params["category_id"].get<int>();
            double amount = params["amount"].get<double>();
            if (category_id <= 0 || amount <= 0.0) {
                return make_error(id, -32602, "Invalid params: 'category_id' and 'amount' must be positive");
            }

            int target_user_id = auth.user_id;
            if (params.contains("user_id") && !params["user_id"].is_null()) {
                if (!params["user_id"].is_number_integer() || params["user_id"].get<int>() <= 0) {
                    return make_error(id, -32602, "Invalid params: 'user_id' must be a positive integer");
                }
                int requested_uid = params["user_id"].get<int>();
                if (!auth.has_role("admin") && requested_uid != auth.user_id) {
                    return make_error(id, -32001, "Forbidden: users can only create records for themselves");
                }
                target_user_id = requested_uid;
            }

            auto cat = repo_.get_category_by_id(category_id);
            if (!cat.has_value()) {
                return make_error(id, -32002, "Category not found");
            }
            if (cat->user_id.has_value() && *cat->user_id != target_user_id) {
                return make_error(id, -32002, "Category access denied");
            }

            Record created = [&]() {
                telemetry::ScopedSpan db_span(
                    "DB expense_db.create_record", opentelemetry::trace::SpanKind::kClient);
                db_span->SetAttribute("db.system", "postgresql");
                db_span->SetAttribute("db.name", "expense_db");
                db_span->SetAttribute("db.operation", "INSERT");
                return repo_.create_record(target_user_id, category_id, amount, frozen_time_);
                }();
            telemetry::Manager::instance().record_expense_created(amount);
            telemetry::log_json("INFO", "Expense created via JSON-RPC",
                { { "record_id", created.id },
                 { "user_id", target_user_id },
                 { "amount", amount } });
            return make_result(id, {
                { "record_id", created.id },
                { "status", "created" },
                { "record", created.to_json() }
                });
        }

        if (method == "get_records") {
            auto auth = auth_client_.validate_token(bearer_token, { "user", "auditor", "admin" });
            if (!auth.ok) {
                return make_error(id, -32001, auth.error_message);
            }

            std::optional<int> filter_uid;
            std::optional<int> filter_cid;
            if (params.contains("user_id") && !params["user_id"].is_null()) {
                if (!params["user_id"].is_number_integer()) {
                    return make_error(id, -32602, "Invalid params: 'user_id' must be an integer");
                }
                filter_uid = params["user_id"].get<int>();
            }
            if (params.contains("category_id") && !params["category_id"].is_null()) {
                if (!params["category_id"].is_number_integer()) {
                    return make_error(id, -32602, "Invalid params: 'category_id' must be an integer");
                }
                filter_cid = params["category_id"].get<int>();
            }

            if (!auth.has_any_role({ "auditor", "admin" })) {
                if (filter_uid.has_value() && *filter_uid != auth.user_id) {
                    return make_error(id, -32001, "Forbidden: cannot access another user's records");
                }
                filter_uid = auth.user_id;
            }

            auto records = [&]() {
                telemetry::ScopedSpan db_span(
                    "DB expense_db.filter_records", opentelemetry::trace::SpanKind::kClient);
                db_span->SetAttribute("db.system", "postgresql");
                db_span->SetAttribute("db.name", "expense_db");
                return repo_.filter_records(filter_uid, filter_cid);
                }();
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& r : records) arr.push_back(r.to_json());
            return make_result(id, arr);
        }

        if (method == "get_record") {
            auto auth = auth_client_.validate_token(bearer_token, { "user", "auditor", "admin" });
            if (!auth.ok) {
                return make_error(id, -32001, auth.error_message);
            }
            if (!params.contains("record_id") || !params["record_id"].is_number_integer()) {
                return make_error(id, -32602, "Invalid params: 'record_id' (int) is required");
            }
            auto rec = repo_.get_record_by_id(params["record_id"].get<int>());
            if (!rec.has_value()) {
                return make_error(id, -32002, "Record not found");
            }
            if (!auth.has_any_role({ "auditor", "admin" }) && rec->user_id != auth.user_id) {
                return make_error(id, -32002, "Record not found");
            }
            return make_result(id, rec->to_json());
        }

        if (method == "delete_record") {
            auto auth = auth_client_.validate_token(bearer_token, { "user", "admin" });
            if (!auth.ok) {
                return make_error(id, -32001, auth.error_message);
            }
            if (!params.contains("record_id") || !params["record_id"].is_number_integer()) {
                return make_error(id, -32602, "Invalid params: 'record_id' (int) is required");
            }
            int rid = params["record_id"].get<int>();
            auto rec = repo_.get_record_by_id(rid);
            if (!rec.has_value()) {
                return make_error(id, -32002, "Record not found");
            }
            if (!auth.has_role("admin") && rec->user_id != auth.user_id) {
                return make_error(id, -32002, "Record not found");
            }
            repo_.delete_record(rid);
            return make_result(id, { { "record_id", rid },{ "status", "deleted" } });
        }

        if (method == "create_category") {
            auto auth = auth_client_.validate_token(bearer_token, { "user", "admin" });
            if (!auth.ok) {
                return make_error(id, -32001, auth.error_message);
            }
            if (!params.contains("name") || !params["name"].is_string() ||
                params["name"].get<std::string>().empty()) {
                return make_error(id, -32602, "Invalid params: non-empty 'name' is required");
            }
            std::optional<int> owner_id = auth.user_id;
            if (params.contains("user_id")) {
                if (params["user_id"].is_null()) {
                    if (!auth.has_role("admin")) {
                        return make_error(id, -32001, "Forbidden: only admin can create global categories");
                    }
                    owner_id = std::nullopt;
                }
                else if (params["user_id"].is_number_integer()) {
                    int requested_uid = params["user_id"].get<int>();
                    if (!auth.has_role("admin") && requested_uid != auth.user_id) {
                        return make_error(id, -32001, "Forbidden: cannot create category for another user");
                    }
                    owner_id = requested_uid;
                }
                else {
                    return make_error(id, -32602, "Invalid params: 'user_id' must be integer or null");
                }
            }
            Category created = repo_.create_category(params["name"].get<std::string>(), owner_id);
            return make_result(id, created.to_json());
        }

        if (method == "create_global_category") {
            auto auth = auth_client_.validate_token(bearer_token, { "admin" });
            if (!auth.ok) {
                return make_error(id, -32001, auth.error_message);
            }
            if (!params.contains("name") || !params["name"].is_string() ||
                params["name"].get<std::string>().empty()) {
                return make_error(id, -32602, "Invalid params: non-empty 'name' is required");
            }
            Category created = repo_.create_category(params["name"].get<std::string>(), std::nullopt);
            return make_result(id, created.to_json());
        }

        if (method == "get_categories") {
            auto auth = auth_client_.validate_token(bearer_token, { "user", "auditor", "admin" });
            if (!auth.ok) {
                return make_error(id, -32001, auth.error_message);
            }
            std::vector<Category> cats;
            if (auth.has_any_role({ "auditor", "admin" })) {
                if (params.contains("user_id") && params["user_id"].is_number_integer()) {
                    cats = repo_.get_categories_for_user(params["user_id"].get<int>());
                }
                else {
                    cats = repo_.get_all_categories();
                }
            }
            else {
                cats = repo_.get_categories_for_user(auth.user_id);
            }
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& c : cats) arr.push_back(c.to_json());
            return make_result(id, arr);
        }

        return make_error(id, -32601, "Method not found");
    }
};