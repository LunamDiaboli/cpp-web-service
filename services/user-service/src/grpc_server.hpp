#pragma once

#include "auth.grpc.pb.h"
#include "auth.hpp"
#include "orm.hpp"
#include "telemetry.hpp"

#include <algorithm>
#include <grpcpp/grpcpp.h>
#include <grpcpp/support/server_interceptor.h>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

inline std::vector<std::string> split_roles_csv(const std::string& csv) {
    std::vector<std::string> result;
    std::stringstream ss(csv);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) {
            result.push_back(item);
        }
    }
    return result;
}

inline std::string strip_bearer_or_raw(const std::string& value) {
    const std::string prefix = "Bearer ";
    if (value.size() > prefix.size() && value.compare(0, prefix.size(), prefix) == 0) {
        return value.substr(prefix.size());
    }
    return value;
}

class RBACServerInterceptor final : public grpc::experimental::Interceptor {
public:
    RBACServerInterceptor(
        grpc::experimental::ServerRpcInfo* info,
        const AuthService& auth,
        const std::unordered_map<std::string, std::vector<std::string>>& method_roles_map)
        : info_(info), auth_(auth), method_roles_map_(method_roles_map) {
    }

    void Intercept(grpc::experimental::InterceptorBatchMethods* methods) override {
        if (methods->QueryInterceptionHookPoint(
            grpc::experimental::InterceptionHookPoints::POST_RECV_INITIAL_METADATA)) {
            std::string method = info_->method();
            auto map_it = method_roles_map_.find(method);
            if (map_it != method_roles_map_.end() && !map_it->second.empty()) {
                auto* metadata = methods->GetRecvInitialMetadata();
                std::string auth_value;
                std::string required_roles_header;

                if (metadata != nullptr) {
                    auto auth_it = metadata->find("authorization");
                    if (auth_it != metadata->end()) {
                        auth_value.assign(auth_it->second.data(), auth_it->second.size());
                    }
                    auto roles_it = metadata->find("x-required-roles");
                    if (roles_it != metadata->end()) {
                        required_roles_header.assign(
                            roles_it->second.data(), roles_it->second.size());
                    }
                }

                std::string token = strip_bearer_or_raw(auth_value);
                auto claims = auth_.verify_token(token);
                if (!claims.has_value()) {
                    denied_ = true;
                    denied_status_ = grpc::Status(
                        grpc::StatusCode::UNAUTHENTICATED,
                        "Invalid or missing token in gRPC metadata");
                }
                else {
                    const auto& method_roles = map_it->second;
                    bool allowed = claims->has_any_role(method_roles);
                    if (allowed && !required_roles_header.empty()) {
                        auto explicit_roles = split_roles_csv(required_roles_header);
                        if (!explicit_roles.empty()) {
                            allowed = claims->has_any_role(explicit_roles);
                        }
                    }
                    if (!allowed) {
                        denied_ = true;
                        denied_status_ = grpc::Status(
                            grpc::StatusCode::PERMISSION_DENIED,
                            "Access denied by gRPC RBAC Interceptor");
                    }
                }
            }
        }

        if (methods->QueryInterceptionHookPoint(
            grpc::experimental::InterceptionHookPoints::PRE_SEND_STATUS)) {
            if (denied_) {
                methods->ModifySendStatus(denied_status_);
            }
        }

        methods->Proceed();
    }

private:
    grpc::experimental::ServerRpcInfo* info_;
    const AuthService& auth_;
    const std::unordered_map<std::string, std::vector<std::string>>& method_roles_map_;
    bool denied_ = false;
    grpc::Status denied_status_ = grpc::Status::OK;
};

class RBACInterceptorFactory final
    : public grpc::experimental::ServerInterceptorFactoryInterface {
public:
    RBACInterceptorFactory(
        const AuthService& auth,
        std::unordered_map<std::string, std::vector<std::string>> method_roles_map)
        : auth_(auth), method_roles_map_(std::move(method_roles_map)) {
    }

    grpc::experimental::Interceptor* CreateServerInterceptor(
        grpc::experimental::ServerRpcInfo* info) override {
        return new RBACServerInterceptor(info, auth_, method_roles_map_);
    }

private:
    const AuthService& auth_;
    std::unordered_map<std::string, std::vector<std::string>> method_roles_map_;
};

class AuthGrpcServiceImpl final : public auth::AuthService::Service {
public:
    AuthGrpcServiceImpl(const AuthService& auth, const UserRepository& repo)
        : auth_(auth), repo_(repo) {
    }

    grpc::Status ValidateToken(grpc::ServerContext* context,
        const auth::ValidateTokenRequest* request,
        auth::ValidateTokenResponse* response) override {
        // Витягуємо W3C Trace Context (traceparent/tracestate) із gRPC Metadata
        std::map<std::string, std::string> md_headers;
        for (const auto& kv : context->client_metadata()) {
            md_headers[telemetry::to_lower_copy(std::string(kv.first.data(), kv.first.size()))] =
                std::string(kv.second.data(), kv.second.size());
        }

        telemetry::ScopedSpan rpc_span("gRPC auth.AuthService/ValidateToken", md_headers);
        rpc_span->SetAttribute("rpc.system", "grpc");
        rpc_span->SetAttribute("rpc.service", "auth.AuthService");
        rpc_span->SetAttribute("rpc.method", "ValidateToken");

        std::string token = request->token();
        if (token.empty()) {
            auto it = md_headers.find("authorization");
            if (it != md_headers.end()) {
                token = strip_bearer_or_raw(it->second);
            }
        }

        auto claims = auth_.verify_token(token);
        if (!claims.has_value()) {
            response->set_is_valid(false);
            rpc_span->SetAttribute("auth.valid", false);
            telemetry::Manager::instance().record_grpc_auth("UNAUTHENTICATED");
            telemetry::log_json("WARN", "gRPC ValidateToken rejected: invalid token");
            return grpc::Status(grpc::StatusCode::UNAUTHENTICATED, "Invalid or expired token");
        }

        std::optional<User> user;
        {
            telemetry::ScopedSpan db_span(
                "DB user_db.get_user_by_id", opentelemetry::trace::SpanKind::kClient);
            db_span->SetAttribute("db.system", "postgresql");
            db_span->SetAttribute("db.name", "user_db");
            db_span->SetAttribute("db.operation", "SELECT");
            user = repo_.get_user_by_id(claims->user_id);
        }

        if (!user.has_value()) {
            response->set_is_valid(false);
            rpc_span->SetAttribute("auth.valid", false);
            telemetry::Manager::instance().record_grpc_auth("UNAUTHENTICATED");
            telemetry::log_json("WARN", "gRPC ValidateToken rejected: user not found",
                { { "user_id", claims->user_id } });
            return grpc::Status(grpc::StatusCode::UNAUTHENTICATED, "User not found");
        }

        auto roles_it = md_headers.find("x-required-roles");
        if (roles_it != md_headers.end()) {
            auto required = split_roles_csv(roles_it->second);
            if (!required.empty() &&
                std::find(required.begin(), required.end(), user->role) == required.end()) {
                response->set_is_valid(false);
                rpc_span->SetAttribute("auth.valid", false);
                rpc_span->SetAttribute("auth.role", user->role);
                telemetry::Manager::instance().record_grpc_auth("PERMISSION_DENIED");
                telemetry::log_json("WARN", "gRPC ValidateToken denied by RBAC",
                    { { "user_id", user->id },{ "role", user->role } });
                return grpc::Status(
                    grpc::StatusCode::PERMISSION_DENIED,
                    "Access denied by gRPC RBAC Interceptor");
            }
        }

        response->set_is_valid(true);
        response->set_user_id(std::to_string(user->id));
        response->add_roles(user->role);

        rpc_span->SetAttribute("auth.valid", true);
        rpc_span->SetAttribute("auth.user_id", user->id);
        rpc_span->SetAttribute("auth.role", user->role);
        telemetry::Manager::instance().record_grpc_auth("OK");
        telemetry::log_json("INFO", "gRPC ValidateToken succeeded",
            { { "user_id", user->id },{ "role", user->role } });
        return grpc::Status::OK;
    }

private:
    const AuthService& auth_;
    const UserRepository& repo_;
};