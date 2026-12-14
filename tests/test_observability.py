import json
import os
import shutil
import subprocess
import time
import uuid
import pytest
import requests

USER_SERVICE_URL = os.getenv("USER_SERVICE_URL", "http://localhost:8081")
EXPENSE_SERVICE_URL = os.getenv("EXPENSE_SERVICE_URL", "http://localhost:8082")
JAEGER_URL = os.getenv("JAEGER_URL", "http://localhost:16686")
PROMETHEUS_URL = os.getenv("PROMETHEUS_URL", "http://localhost:9090")
GRAFANA_URL = os.getenv("GRAFANA_URL", "http://localhost:3000")
GRAFANA_USER = os.getenv("GRAFANA_USER", "admin")
GRAFANA_PASSWORD = os.getenv("GRAFANA_PASSWORD", "admin")


def _register_and_login(prefix: str = "obs") -> tuple[dict, str]:
    username = f"{prefix}_{uuid.uuid4().hex[:8]}"
    password = "StrongPass123!"
    reg = requests.post(
        f"{USER_SERVICE_URL}/register",
        json={"username": username, "password": password, "name": "Obs User"},
        timeout=5,
    )
    assert reg.status_code == 201, reg.text

    login = requests.post(
        f"{USER_SERVICE_URL}/login",
        json={"username": username, "password": password},
        timeout=5,
    )
    assert login.status_code == 200, login.text
    data = login.json()
    return data["user"], data["access_token"]


def _poll(predicate, timeout: float = 35.0, interval: float = 1.5):
    deadline = time.time() + timeout
    last_value = None
    while time.time() < deadline:
        try:
            last_value = predicate()
            if last_value:
                return last_value
        except requests.RequestException:
            pass
        time.sleep(interval)
    return last_value


def test_observability_stack_health_and_grafana_provisioning():
    # 1. Jaeger UI/API доступний
    jaeger_resp = requests.get(f"{JAEGER_URL}/api/services", timeout=5)
    assert jaeger_resp.status_code == 200, jaeger_resp.text

    # 2. Prometheus готовий і має активний target otel-collector
    prom_ready = requests.get(f"{PROMETHEUS_URL}/-/ready", timeout=5)
    assert prom_ready.status_code == 200, prom_ready.text

    def has_up_target():
        r = requests.get(f"{PROMETHEUS_URL}/api/v1/targets", timeout=5)
        if r.status_code != 200:
            return False
        targets = r.json().get("data", {}).get("activeTargets", [])
        return any(t.get("health") == "up" for t in targets)

    assert _poll(has_up_target, timeout=25.0), "Prometheus has no healthy scrape targets"

    # 3. Grafana здорова, має Prometheus datasource і провіжнений дашборд
    graf_health = requests.get(f"{GRAFANA_URL}/api/health", timeout=5)
    assert graf_health.status_code == 200
    assert graf_health.json().get("database") == "ok"

    auth = (GRAFANA_USER, GRAFANA_PASSWORD)
    ds_resp = requests.get(f"{GRAFANA_URL}/api/datasources", auth=auth, timeout=5)
    assert ds_resp.status_code == 200, ds_resp.text
    assert any(ds.get("type") == "prometheus" for ds in ds_resp.json())

    dash_resp = requests.get(f"{GRAFANA_URL}/api/search", auth=auth, timeout=5)
    assert dash_resp.status_code == 200, dash_resp.text
    assert len(dash_resp.json()) >= 1, "No provisioned dashboards found in Grafana"


def test_w3c_trace_context_propagation_across_grpc_in_jaeger():
    _, token = _register_and_login("trace")

    # Генеруємо власний W3C traceparent
    trace_id = uuid.uuid4().hex
    parent_span_id = uuid.uuid4().hex[:16]
    traceparent = f"00-{trace_id}-{parent_span_id}-01"

    headers = {
        "Authorization": f"Bearer {token}",
        "traceparent": traceparent,
    }

    # Крос-сервісний запит: expense-service -> gRPC ValidateToken -> user-service -> DB
    cat_resp = requests.post(
        f"{EXPENSE_SERVICE_URL}/category",
        headers=headers,
        json={"name": f"Traced Category {uuid.uuid4().hex[:4]}"},
        timeout=5,
    )
    assert cat_resp.status_code == 201, cat_resp.text

    # X-Trace-Id у відповіді має збігатися з нашим W3C trace_id
    resp_trace_id = cat_resp.headers.get("X-Trace-Id", "").lower()
    assert resp_trace_id == trace_id, f"Expected X-Trace-Id={trace_id}, got {resp_trace_id}"

    # Чекаємо, поки OTel Collector експортує спани обох сервісів у Jaeger
    def fetch_cross_service_trace():
        r = requests.get(f"{JAEGER_URL}/api/traces/{trace_id}", timeout=5)
        if r.status_code != 200:
            return None
        traces = r.json().get("data", [])
        if not traces:
            return None
        trace = traces[0]
        services = {p.get("serviceName") for p in trace.get("processes", {}).values()}
        if {"expense-service", "user-service"}.issubset(services):
            return trace
        return None

    trace_data = _poll(fetch_cross_service_trace, timeout=30.0, interval=1.5)
    assert trace_data is not None, (
        f"Trace {trace_id} with both expense-service and user-service was not found in Jaeger"
    )
    assert len(trace_data.get("spans", [])) >= 3


def test_prometheus_collects_http_and_business_metrics():
    user, token = _register_and_login("metrics")
    auth_h = {"Authorization": f"Bearer {token}"}

    # Створюємо категорію та витрату (через REST і JSON-RPC), щоб зафіксувати бізнес-метрики
    cat = requests.post(
        f"{EXPENSE_SERVICE_URL}/category",
        headers=auth_h,
        json={"name": "Metrics Coffee"},
        timeout=5,
    )
    assert cat.status_code == 201, cat.text
    cat_id = cat.json()["id"]

    rec = requests.post(
        f"{EXPENSE_SERVICE_URL}/record",
        headers=auth_h,
        json={"category_id": cat_id, "amount": 77.5},
        timeout=5,
    )
    assert rec.status_code == 201, rec.text

    rpc = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers=auth_h,
        json={
            "jsonrpc": "2.0",
            "method": "create_record",
            "params": {"user_id": user["id"], "category_id": cat_id, "amount": 22.5},
            "id": "obs-rpc-1",
        },
        timeout=5,
    )
    assert rpc.status_code == 200, rpc.text
    assert "result" in rpc.json()

    def check_metrics_present():
        names_resp = requests.get(f"{PROMETHEUS_URL}/api/v1/label/__name__/values", timeout=5)
        if names_resp.status_code != 200:
            return None
        names = names_resp.json().get("data", [])
        http_metrics = [n for n in names if "http_request" in n]
        expense_metrics = [n for n in names if "expense" in n]
        jsonrpc_metrics = [n for n in names if "jsonrpc" in n]
        if http_metrics and expense_metrics and jsonrpc_metrics:
            return {
                "http": http_metrics,
                "expense": expense_metrics,
                "jsonrpc": jsonrpc_metrics,
            }
        return None

    found = _poll(check_metrics_present, timeout=40.0, interval=2.0)
    assert found is not None, "Expected HTTP, expense, and jsonrpc metrics not found in Prometheus"

    # Перевіряємо, що за метрикою HTTP-запитів є непусті часові ряди
    sample_metric = found["http"][0]
    q_resp = requests.get(
        f"{PROMETHEUS_URL}/api/v1/query",
        params={"query": sample_metric},
        timeout=5,
    )
    assert q_resp.status_code == 200
    assert len(q_resp.json().get("data", {}).get("result", [])) >= 1


def test_structured_json_logs_contain_trace_correlation():
    if shutil.which("docker") is None:
        pytest.skip("docker CLI is not available in this environment")

    trace_id = uuid.uuid4().hex
    parent_span_id = uuid.uuid4().hex[:16]
    resp = requests.get(
        f"{USER_SERVICE_URL}/healthz/ready",
        headers={"traceparent": f"00-{trace_id}-{parent_span_id}-01"},
        timeout=5,
    )
    assert resp.status_code == 200
    assert resp.headers.get("X-Trace-Id", "").lower() == trace_id

    proc = subprocess.run(
        ["docker", "compose", "logs", "--no-color", "--tail=80", "user_service"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=15,
    )
    assert proc.returncode == 0, proc.stderr

    matched_entry = None
    for raw_line in proc.stdout.splitlines():
        line = raw_line.strip()
        if "|" in line and not line.startswith("{"):
            line = line.split("|", 1)[1].strip()
        if not line.startswith("{"):
            continue
        try:
            obj = json.loads(line)
        except json.JSONDecodeError:
            continue
        if obj.get("trace_id", "").lower() == trace_id:
            matched_entry = obj
            break

    assert matched_entry is not None, f"No JSON log entry found with trace_id={trace_id}"
    assert matched_entry.get("service") == "user-service"
    assert matched_entry.get("level") == "INFO"
    assert len(matched_entry.get("span_id", "")) == 16
    assert matched_entry["span_id"] != "0000000000000000"