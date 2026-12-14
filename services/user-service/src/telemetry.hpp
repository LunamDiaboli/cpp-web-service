#pragma once

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include <opentelemetry/context/context.h>
#include <opentelemetry/context/propagation/global_propagator.h>
#include <opentelemetry/context/propagation/text_map_propagator.h>
#include <opentelemetry/context/runtime_context.h>
#include <opentelemetry/exporters/otlp/otlp_http_exporter_factory.h>
#include <opentelemetry/exporters/otlp/otlp_http_exporter_options.h>
#include <opentelemetry/exporters/otlp/otlp_http_metric_exporter_factory.h>
#include <opentelemetry/exporters/otlp/otlp_http_metric_exporter_options.h>
#include <opentelemetry/metrics/provider.h>
#include <opentelemetry/sdk/metrics/export/periodic_exporting_metric_reader_factory.h>
#include <opentelemetry/sdk/metrics/export/periodic_exporting_metric_reader_options.h>
#include <opentelemetry/sdk/metrics/meter_context_factory.h>
#include <opentelemetry/sdk/metrics/meter_provider_factory.h>
#include <opentelemetry/sdk/metrics/view/view_registry_factory.h>
#include <opentelemetry/sdk/resource/resource.h>
#include <opentelemetry/sdk/trace/batch_span_processor_factory.h>
#include <opentelemetry/sdk/trace/batch_span_processor_options.h>
#include <opentelemetry/sdk/trace/tracer_provider_factory.h>
#include <opentelemetry/trace/context.h>
#include <opentelemetry/trace/propagation/http_trace_context.h>
#include <opentelemetry/trace/provider.h>
#include <opentelemetry/trace/scope.h>

namespace telemetry {

    inline std::string to_lower_copy(const std::string& input) {
        std::string out = input;
        std::transform(out.begin(), out.end(), out.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    }

    class MapTextMapCarrier : public opentelemetry::context::propagation::TextMapCarrier {
    public:
        explicit MapTextMapCarrier(std::map<std::string, std::string>& headers)
            : headers_(headers) {
        }

        opentelemetry::nostd::string_view Get(
            opentelemetry::nostd::string_view key) const noexcept override {
            std::string lower = to_lower_copy(std::string(key.data(), key.size()));
            auto it = headers_.find(lower);
            if (it != headers_.end()) {
                return it->second;
            }
            return "";
        }

        void Set(opentelemetry::nostd::string_view key,
            opentelemetry::nostd::string_view value) noexcept override {
            std::string lower = to_lower_copy(std::string(key.data(), key.size()));
            headers_[lower] = std::string(value.data(), value.size());
        }

    private:
        std::map<std::string, std::string>& headers_;
    };

    class Manager {
    public:
        static Manager& instance() {
            static Manager inst;
            return inst;
        }

        void init(const std::string& default_service_name) {
            const char* env_svc = std::getenv("OTEL_SERVICE_NAME");
            service_name_ = (env_svc && *env_svc) ? std::string(env_svc) : default_service_name;

            const char* env_ep = std::getenv("OTEL_EXPORTER_OTLP_ENDPOINT");
            std::string endpoint = (env_ep && *env_ep) ? std::string(env_ep) : "http://otel-collector:4318";
            if (!endpoint.empty() && endpoint.back() == '/') {
                endpoint.pop_back();
            }

            auto resource = opentelemetry::sdk::resource::Resource::Create(
                opentelemetry::sdk::resource::ResourceAttributes{
                    { "service.name", service_name_ }
                });

            // Tracing (OTLP HTTP -> OTel Collector -> Jaeger)
            opentelemetry::exporter::otlp::OtlpHttpExporterOptions trace_opts;
            trace_opts.url = endpoint + "/v1/traces";
            auto trace_exporter =
                opentelemetry::exporter::otlp::OtlpHttpExporterFactory::Create(trace_opts);

            opentelemetry::sdk::trace::BatchSpanProcessorOptions bsp_opts;
            bsp_opts.schedule_delay_millis = std::chrono::milliseconds(1000);
            auto span_processor =
                opentelemetry::sdk::trace::BatchSpanProcessorFactory::Create(
                    std::move(trace_exporter), bsp_opts);

            std_tracer_provider_ =
                opentelemetry::sdk::trace::TracerProviderFactory::Create(
                    std::move(span_processor), resource);
            opentelemetry::trace::Provider::SetTracerProvider(
                opentelemetry::nostd::shared_ptr<opentelemetry::trace::TracerProvider>(
                    std_tracer_provider_));

            opentelemetry::context::propagation::GlobalTextMapPropagator::SetGlobalPropagator(
                opentelemetry::nostd::shared_ptr<
                opentelemetry::context::propagation::TextMapPropagator>(
                    new opentelemetry::trace::propagation::HttpTraceContext()));

            // Metrics (OTLP HTTP -> OTel Collector -> Prometheus)
            opentelemetry::exporter::otlp::OtlpHttpMetricExporterOptions metric_opts;
            metric_opts.url = endpoint + "/v1/metrics";
            auto metric_exporter =
                opentelemetry::exporter::otlp::OtlpHttpMetricExporterFactory::Create(metric_opts);

            opentelemetry::sdk::metrics::PeriodicExportingMetricReaderOptions reader_opts;
            reader_opts.export_interval_millis = std::chrono::milliseconds(3000);
            reader_opts.export_timeout_millis = std::chrono::milliseconds(1500);
            auto reader =
                opentelemetry::sdk::metrics::PeriodicExportingMetricReaderFactory::Create(
                    std::move(metric_exporter), reader_opts);

            auto views = opentelemetry::sdk::metrics::ViewRegistryFactory::Create();
            auto meter_context =
                opentelemetry::sdk::metrics::MeterContextFactory::Create(std::move(views), resource);
            meter_context->AddMetricReader(
                std::shared_ptr<opentelemetry::sdk::metrics::MetricReader>(std::move(reader)));

            std_meter_provider_ =
                opentelemetry::sdk::metrics::MeterProviderFactory::Create(std::move(meter_context));
            opentelemetry::metrics::Provider::SetMeterProvider(
                opentelemetry::nostd::shared_ptr<opentelemetry::metrics::MeterProvider>(
                    std_meter_provider_));

            auto meter = opentelemetry::metrics::Provider::GetMeterProvider()->GetMeter(
                service_name_, "1.0.0");

            http_requests_counter_ = meter->CreateUInt64Counter(
                "http_requests", "Total HTTP requests processed");
            http_duration_histogram_ = meter->CreateDoubleHistogram(
                "http_request_duration_ms", "HTTP request latency in milliseconds", "ms");
            grpc_auth_counter_ = meter->CreateUInt64Counter(
                "grpc_auth_validations", "Total gRPC ValidateToken calls");
            users_registered_counter_ = meter->CreateUInt64Counter(
                "users_registered", "Total users registered");
            expenses_created_counter_ = meter->CreateUInt64Counter(
                "expenses_created", "Total expense records created");
            expenses_amount_counter_ = meter->CreateDoubleCounter(
                "expenses_amount_sum", "Total monetary sum of created expenses");
            jsonrpc_calls_counter_ = meter->CreateUInt64Counter(
                "jsonrpc_calls", "Total JSON-RPC 2.0 method calls");

            initialized_ = true;
        }

        opentelemetry::nostd::shared_ptr<opentelemetry::trace::Tracer> tracer() const {
            return opentelemetry::trace::Provider::GetTracerProvider()->GetTracer(
                service_name_, "1.0.0");
        }

        const std::string& service_name() const { return service_name_; }

        void record_http_request(const std::string& method,
            const std::string& route,
            int status,
            double duration_ms) {
            if (!initialized_) return;
            std::map<std::string, std::string> labels{
                { "method", method },
                { "route", route },
                { "status", std::to_string(status) }
            };
            http_requests_counter_->Add(1, labels);
            http_duration_histogram_->Record(
                duration_ms, labels, opentelemetry::context::RuntimeContext::GetCurrent());
        }

        void record_grpc_auth(const std::string& grpc_status) {
            if (!initialized_) return;
            std::map<std::string, std::string> labels{ { "grpc_status", grpc_status } };
            grpc_auth_counter_->Add(1, labels);
        }

        void record_user_registered() {
            if (!initialized_) return;
            std::map<std::string, std::string> labels{ { "service", service_name_ } };
            users_registered_counter_->Add(1, labels);
        }

        void record_expense_created(double amount) {
            if (!initialized_) return;
            std::map<std::string, std::string> labels{ { "service", service_name_ } };
            expenses_created_counter_->Add(1, labels);
            if (amount > 0.0) {
                expenses_amount_counter_->Add(amount, labels);
            }
        }

        void record_jsonrpc_call(const std::string& rpc_method, const std::string& outcome) {
            if (!initialized_) return;
            std::map<std::string, std::string> labels{
                { "rpc_method", rpc_method },
                { "outcome", outcome }
            };
            jsonrpc_calls_counter_->Add(1, labels);
        }

    private:
        Manager() = default;

        bool initialized_ = false;
        std::string service_name_ = "cpp-service";

        std::shared_ptr<opentelemetry::trace::TracerProvider> std_tracer_provider_;
        std::shared_ptr<opentelemetry::metrics::MeterProvider> std_meter_provider_;

        opentelemetry::nostd::unique_ptr<opentelemetry::metrics::Counter<uint64_t>>
            http_requests_counter_;
        opentelemetry::nostd::unique_ptr<opentelemetry::metrics::Histogram<double>>
            http_duration_histogram_;
        opentelemetry::nostd::unique_ptr<opentelemetry::metrics::Counter<uint64_t>>
            grpc_auth_counter_;
        opentelemetry::nostd::unique_ptr<opentelemetry::metrics::Counter<uint64_t>>
            users_registered_counter_;
        opentelemetry::nostd::unique_ptr<opentelemetry::metrics::Counter<uint64_t>>
            expenses_created_counter_;
        opentelemetry::nostd::unique_ptr<opentelemetry::metrics::Counter<double>>
            expenses_amount_counter_;
        opentelemetry::nostd::unique_ptr<opentelemetry::metrics::Counter<uint64_t>>
            jsonrpc_calls_counter_;
    };

    inline opentelemetry::nostd::shared_ptr<opentelemetry::trace::Span> start_server_span(
        const std::string& span_name,
        std::map<std::string, std::string>& incoming_headers) {
        MapTextMapCarrier carrier(incoming_headers);
        auto propagator =
            opentelemetry::context::propagation::GlobalTextMapPropagator::GetGlobalPropagator();
        opentelemetry::context::Context base_ctx;
        auto extracted_ctx = propagator->Extract(carrier, base_ctx);

        opentelemetry::trace::StartSpanOptions opts;
        opts.kind = opentelemetry::trace::SpanKind::kServer;
        opts.parent = opentelemetry::trace::GetSpan(extracted_ctx)->GetContext();
        return Manager::instance().tracer()->StartSpan(span_name, opts);
    }

    inline opentelemetry::nostd::shared_ptr<opentelemetry::trace::Span> start_child_span(
        const std::string& span_name,
        opentelemetry::trace::SpanKind kind = opentelemetry::trace::SpanKind::kInternal) {
        opentelemetry::trace::StartSpanOptions opts;
        opts.kind = kind;
        return Manager::instance().tracer()->StartSpan(span_name, opts);
    }

    class ScopedSpan {
    public:
        ScopedSpan(const std::string& name,
            std::map<std::string, std::string>& incoming_headers)
            : span_(start_server_span(name, incoming_headers)),
            scope_(span_) {
        }

        explicit ScopedSpan(
            const std::string& name,
            opentelemetry::trace::SpanKind kind = opentelemetry::trace::SpanKind::kInternal)
            : span_(start_child_span(name, kind)),
            scope_(span_) {
        }

        ~ScopedSpan() {
            if (span_) {
                span_->End();
            }
        }

        ScopedSpan(const ScopedSpan&) = delete;
        ScopedSpan& operator=(const ScopedSpan&) = delete;

        opentelemetry::trace::Span* operator->() { return span_.get(); }

    private:
        opentelemetry::nostd::shared_ptr<opentelemetry::trace::Span> span_;
        opentelemetry::trace::Scope scope_;
    };

    inline std::map<std::string, std::string> inject_current_context() {
        std::map<std::string, std::string> outgoing;
        MapTextMapCarrier carrier(outgoing);
        auto propagator =
            opentelemetry::context::propagation::GlobalTextMapPropagator::GetGlobalPropagator();
        propagator->Inject(carrier, opentelemetry::context::RuntimeContext::GetCurrent());
        return outgoing;
    }

    inline std::pair<std::string, std::string> current_trace_and_span_id() {
        auto span = opentelemetry::trace::GetSpan(
            opentelemetry::context::RuntimeContext::GetCurrent());
        auto ctx = span->GetContext();
        if (ctx.IsValid()) {
            char trace_buf[32];
            char span_buf[16];
            ctx.trace_id().ToLowerBase16(opentelemetry::nostd::span<char, 32>(trace_buf));
            ctx.span_id().ToLowerBase16(opentelemetry::nostd::span<char, 16>(span_buf));
            return { std::string(trace_buf, 32), std::string(span_buf, 16) };
        }
        return { "00000000000000000000000000000000", "0000000000000000" };
    }

    inline std::string current_iso_timestamp() {
        auto now = std::chrono::system_clock::now();
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm utc_tm{};
        gmtime_r(&tt, &utc_tm);
        std::ostringstream oss;
        oss << std::put_time(&utc_tm, "%Y-%m-%dT%H:%M:%SZ");
        return oss.str();
    }

    inline void log_json(const std::string& level,
        const std::string& message,
        const nlohmann::json& fields = nlohmann::json::object()) {
        static std::mutex log_mtx;
        auto [trace_id, span_id] = current_trace_and_span_id();
        nlohmann::json entry = {
            { "timestamp", current_iso_timestamp() },
            { "level", level },
            { "service", Manager::instance().service_name() },
            { "trace_id", trace_id },
            { "span_id", span_id },
            { "message", message }
        };
        if (fields.is_object() && !fields.empty()) {
            entry["fields"] = fields;
        }
        std::lock_guard<std::mutex> lock(log_mtx);
        std::cout << entry.dump() << std::endl;
    }

}  // namespace telemetry