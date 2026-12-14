#pragma once

#include "auth.grpc.pb.h"
#include "telemetry.hpp"

#include <algorithm>
#include <chrono>
#include <grpcpp/grpcpp.h>
#include <memory>
#include <string>
#include <vector>

struct GrpcAuthResult {
    bool ok = false;
    int http_status = 401;
    std::string error_code = "unauthorized";
    std::string error_message;
    int user_id = 0;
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

class AuthGrpcClient {
public:
    explicit AuthGrpcClient(const std::string& target_address) {
        auto channel = grpc::CreateChannel(target_address, grpc::InsecureChannelCredentials());
        stub_ = auth::AuthService::NewStub(channel);
    }

    static std::string extract_bearer_token(const std::string& auth_header) {
        const std::string prefix = "Bearer ";
        if (auth_header.size() > prefix.size() &&
            auth_header.compare(0, prefix.size(), prefix) == 0) {
            return auth_header.substr(prefix.size());
        }
        return "";
    }

    GrpcAuthResult validate_token(const std::string& token,
        const std::vector<std::string>& required_roles = {}) const {
        telemetry::ScopedSpan grpc_span(
            "gRPC auth.AuthService/ValidateToken",
            opentelemetry::trace::SpanKind::kClient);
        grpc_span->SetAttribute("rpc.system", "grpc");
        grpc_span->SetAttribute("rpc.service", "auth.AuthService");
        grpc_span->SetAttribute("rpc.method", "ValidateToken");

        GrpcAuthResult result;

        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(5));

        auto trace_headers = telemetry::inject_current_context();
        for (const auto& kv : trace_headers) {
            context.AddMetadata(kv.first, kv.second);
        }

        if (!token.empty()) {
            context.AddMetadata("authorization", "Bearer " + token);
        }
        if (!required_roles.empty()) {
            std::string roles_csv;
            for (size_t i = 0; i < required_roles.size(); ++i) {
                if (i > 0) roles_csv += ",";
                roles_csv += required_roles[i];
            }
            context.AddMetadata("x-required-roles", roles_csv);
        }

        auth::ValidateTokenRequest request;
        request.set_token(token);
        auth::ValidateTokenResponse response;

        grpc::Status status = stub_->ValidateToken(&context, request, &response);
        grpc_span->SetAttribute("rpc.grpc.status_code", static_cast<int>(status.error_code()));

        if (status.ok() && response.is_valid()) {
            result.ok = true;
            result.http_status = 200;
            try {
                result.user_id = std::stoi(response.user_id());
            }
            catch (...) {
                result.ok = false;
                result.http_status = 500;
                result.error_code = "internal_error";
                result.error_message = "Invalid user_id returned by AuthService";
                grpc_span->SetAttribute("auth.ok", false);
                return result;
            }
            for (const auto& r : response.roles()) {
                result.roles.push_back(r);
            }
            grpc_span->SetAttribute("auth.ok", true);
            grpc_span->SetAttribute("auth.user_id", result.user_id);
            return result;
        }

        grpc_span->SetAttribute("auth.ok", false);
        if (status.error_code() == grpc::StatusCode::PERMISSION_DENIED) {
            result.http_status = 403;
            result.error_code = "forbidden";
            result.error_message = status.error_message().empty()
                ? "Access denied by gRPC RBAC Interceptor"
                : status.error_message();
        }
        else if (status.error_code() == grpc::StatusCode::UNAUTHENTICATED) {
            result.http_status = 401;
            result.error_code = "unauthorized";
            result.error_message = status.error_message().empty()
                ? "Invalid or missing token"
                : status.error_message();
        }
        else if (!status.ok()) {
            result.http_status = 503;
            result.error_code = "service_unavailable";
            result.error_message = "AuthService gRPC error: " + status.error_message();
        }
        else {
            result.http_status = 401;
            result.error_code = "unauthorized";
            result.error_message = "Token validation failed";
        }
        telemetry::log_json("WARN", "gRPC ValidateToken failed",
            { { "http_status", result.http_status },
             { "error_code", result.error_code },
             { "message", result.error_message } });
        return result;
    }

private:
    std::unique_ptr<auth::AuthService::Stub> stub_;
};