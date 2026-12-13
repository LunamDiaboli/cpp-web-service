import datetime
import os
import uuid
import jwt
import pytest
import requests

USER_SERVICE_URL = os.getenv("USER_SERVICE_URL", "http://localhost:8081")
EXPENSE_SERVICE_URL = os.getenv("EXPENSE_SERVICE_URL", "http://localhost:8082")
JWT_SECRET = os.getenv("JWT_SECRET_KEY", "dev_jwt_secret_key_change_in_prod")
ADMIN_USERNAME = os.getenv("ADMIN_USERNAME", "admin")
ADMIN_PASSWORD = os.getenv("ADMIN_PASSWORD", "admin123")


def unique_username(prefix: str) -> str:
    return f"{prefix}_{uuid.uuid4().hex[:8]}"


def auth_headers(token: str) -> dict:
    return {"Authorization": f"Bearer {token}"}


def register_and_login(prefix: str, password: str = "StrongPass123!") -> tuple[dict, str]:
    username = unique_username(prefix)
    reg = requests.post(
        f"{USER_SERVICE_URL}/register",
        json={"username": username, "password": password, "name": f"{prefix.title()} User"},
        timeout=5,
    )
    assert reg.status_code == 201, reg.text
    user_data = reg.json()
    assert "password_hash" not in user_data

    login = requests.post(
        f"{USER_SERVICE_URL}/login",
        json={"username": username, "password": password},
        timeout=5,
    )
    assert login.status_code == 200, login.text
    payload = login.json()
    return payload["user"], payload["access_token"]


def login_admin() -> str:
    resp = requests.post(
        f"{USER_SERVICE_URL}/login",
        json={"username": ADMIN_USERNAME, "password": ADMIN_PASSWORD},
        timeout=5,
    )
    assert resp.status_code == 200, resp.text
    return resp.json()["access_token"]


def test_healthchecks_both_microservices():
    for base_url, expected_service in [
        (USER_SERVICE_URL, "user-service"),
        (EXPENSE_SERVICE_URL, "expense-service"),
    ]:
        live = requests.get(f"{base_url}/healthz/live", timeout=5)
        assert live.status_code == 200
        assert live.json()["status"] == "alive"
        assert live.json()["service"] == expected_service

        ready = requests.get(f"{base_url}/healthz/ready", timeout=5)
        assert ready.status_code == 200
        body = ready.json()
        assert body["status"] == "ready"
        assert body["database"] == "connected"
        assert body["service"] == expected_service


def test_user_service_register_login_and_jwt_claims():
    user, token = register_and_login("alice")

    # Повторна реєстрація з тим самим username -> 409 Conflict
    dup = requests.post(
        f"{USER_SERVICE_URL}/register",
        json={"username": user["username"], "password": "AnotherPassword1", "name": "Dup"},
        timeout=5,
    )
    assert dup.status_code == 409

    # Невірний пароль -> 401
    bad_login = requests.post(
        f"{USER_SERVICE_URL}/login",
        json={"username": user["username"], "password": "wrong_password"},
        timeout=5,
    )
    assert bad_login.status_code == 401

    # Перевірка claims у JWT
    claims = jwt.decode(token, JWT_SECRET, algorithms=["HS256"], issuer="expense-tracker")
    assert claims["sub"] == str(user["id"])
    assert claims["username"] == user["username"]
    assert claims["roles"] == ["user"]


def test_grpc_auth_unauthorized_and_deleted_user():
    # 1. Без токена -> 401 через gRPC RBAC Interceptor
    r_no_token = requests.get(f"{EXPENSE_SERVICE_URL}/category", timeout=5)
    assert r_no_token.status_code == 401

    # 2. Токен із невалідним підписом -> 401
    fake_token = jwt.encode(
        {
            "iss": "expense-tracker",
            "sub": "1",
            "username": "hacker",
            "roles": ["admin"],
            "exp": datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(hours=1),
        },
        "wrong_secret_key",
        algorithm="HS256",
    )
    r_fake = requests.get(
        f"{EXPENSE_SERVICE_URL}/category", headers=auth_headers(fake_token), timeout=5
    )
    assert r_fake.status_code == 401

    # 3. Прострочений токен -> 401
    expired_token = jwt.encode(
        {
            "iss": "expense-tracker",
            "sub": "1",
            "username": "expired",
            "roles": ["user"],
            "exp": datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(minutes=5),
        },
        JWT_SECRET,
        algorithm="HS256",
    )
    r_exp = requests.get(
        f"{EXPENSE_SERVICE_URL}/category", headers=auth_headers(expired_token), timeout=5
    )
    assert r_exp.status_code == 401

    # 4. Видалений у user-service користувач більше не проходить gRPC ValidateToken
    admin_token = login_admin()
    temp_user, temp_token = register_and_login("temp")
    ok_before = requests.get(
        f"{EXPENSE_SERVICE_URL}/category", headers=auth_headers(temp_token), timeout=5
    )
    assert ok_before.status_code == 200

    del_resp = requests.delete(
        f"{USER_SERVICE_URL}/user/{temp_user['id']}",
        headers=auth_headers(admin_token),
        timeout=5,
    )
    assert del_resp.status_code == 204

    denied_after = requests.get(
        f"{EXPENSE_SERVICE_URL}/category", headers=auth_headers(temp_token), timeout=5
    )
    assert denied_after.status_code == 401


def test_cross_service_rest_rbac_and_isolation():
    admin_token = login_admin()
    alice, alice_token = register_and_login("alice")
    bob, bob_token = register_and_login("bob")
    auditor_user, _ = register_and_login("auditor")

    # Адмін призначає роль auditor
    patch_role = requests.patch(
        f"{USER_SERVICE_URL}/user/{auditor_user['id']}/role",
        headers=auth_headers(admin_token),
        json={"role": "auditor"},
        timeout=5,
    )
    assert patch_role.status_code == 200
    assert patch_role.json()["role"] == "auditor"

    auditor_login = requests.post(
        f"{USER_SERVICE_URL}/login",
        json={"username": auditor_user["username"], "password": "StrongPass123!"},
        timeout=5,
    )
    assert auditor_login.status_code == 200
    auditor_token = auditor_login.json()["access_token"]

    # Звичайний user не може створити глобальну категорію -> 403 від gRPC RBAC Interceptor
    r_global_forbidden = requests.post(
        f"{EXPENSE_SERVICE_URL}/category/global",
        headers=auth_headers(alice_token),
        json={"name": "Forbidden Global"},
        timeout=5,
    )
    assert r_global_forbidden.status_code == 403

    # Admin створює глобальну категорію
    r_global = requests.post(
        f"{EXPENSE_SERVICE_URL}/category/global",
        headers=auth_headers(admin_token),
        json={"name": f"Global Food {uuid.uuid4().hex[:4]}"},
        timeout=5,
    )
    assert r_global.status_code == 201
    global_cat = r_global.json()
    assert global_cat["user_id"] is None

    # Alice створює персональну категорію та витрату через REST (перевірка через gRPC)
    r_cat = requests.post(
        f"{EXPENSE_SERVICE_URL}/category",
        headers=auth_headers(alice_token),
        json={"name": "Alice Personal"},
        timeout=5,
    )
    assert r_cat.status_code == 201
    alice_cat = r_cat.json()
    assert alice_cat["user_id"] == alice["id"]

    r_rec = requests.post(
        f"{EXPENSE_SERVICE_URL}/record",
        headers=auth_headers(alice_token),
        json={"category_id": alice_cat["id"], "amount": 125.5},
        timeout=5,
    )
    assert r_rec.status_code == 201
    alice_rec = r_rec.json()
    assert alice_rec["user_id"] == alice["id"]

    # Bob не бачить запис Alice (404) і не може використати персональну категорію Alice (400)
    assert (
        requests.get(
            f"{EXPENSE_SERVICE_URL}/record/{alice_rec['id']}",
            headers=auth_headers(bob_token),
            timeout=5,
        ).status_code
        == 404
    )
    assert (
        requests.post(
            f"{EXPENSE_SERVICE_URL}/record",
            headers=auth_headers(bob_token),
            json={"category_id": alice_cat["id"], "amount": 50.0},
            timeout=5,
        ).status_code
        == 400
    )

    # Auditor бачить користувачів і витрати Alice, але не може створювати чи видаляти (403 через gRPC Interceptor)
    assert (
        requests.get(f"{USER_SERVICE_URL}/users", headers=auth_headers(auditor_token), timeout=5).status_code
        == 200
    )
    auditor_read = requests.get(
        f"{EXPENSE_SERVICE_URL}/record/{alice_rec['id']}",
        headers=auth_headers(auditor_token),
        timeout=5,
    )
    assert auditor_read.status_code == 200
    assert auditor_read.json()["id"] == alice_rec["id"]

    auditor_create = requests.post(
        f"{EXPENSE_SERVICE_URL}/record",
        headers=auth_headers(auditor_token),
        json={"category_id": global_cat["id"], "amount": 10.0},
        timeout=5,
    )
    assert auditor_create.status_code == 403

    auditor_delete = requests.delete(
        f"{EXPENSE_SERVICE_URL}/record/{alice_rec['id']}",
        headers=auth_headers(auditor_token),
        timeout=5,
    )
    assert auditor_delete.status_code == 403


def test_json_rpc_single_and_batch_requests():
    alice, alice_token = register_and_login("rpc_alice")
    admin_token = login_admin()
    auditor_user, _ = register_and_login("rpc_auditor")
    requests.patch(
        f"{USER_SERVICE_URL}/user/{auditor_user['id']}/role",
        headers=auth_headers(admin_token),
        json={"role": "auditor"},
        timeout=5,
    )
    auditor_token = requests.post(
        f"{USER_SERVICE_URL}/login",
        json={"username": auditor_user["username"], "password": "StrongPass123!"},
        timeout=5,
    ).json()["access_token"]

    # 1. Single JSON-RPC 2.0 запит: створення двох категорій
    c1_resp = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers=auth_headers(alice_token),
        json={
            "jsonrpc": "2.0",
            "method": "create_category",
            "params": {"name": "RPC Coffee"},
            "id": "cat-1",
        },
        timeout=5,
    )
    assert c1_resp.status_code == 200
    c1_data = c1_resp.json()
    assert c1_data["jsonrpc"] == "2.0"
    assert c1_data["id"] == "cat-1"
    cat1_id = c1_data["result"]["id"]

    c2_resp = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers=auth_headers(alice_token),
        json={
            "jsonrpc": "2.0",
            "method": "create_category",
            "params": {"name": "RPC Transport"},
            "id": "cat-2",
        },
        timeout=5,
    )
    assert c2_resp.status_code == 200
    cat2_id = c2_resp.json()["result"]["id"]

    # 2. Batch JSON-RPC 2.0 запит: створення кількох витрат в одному HTTP-запиті
    batch_payload = [
        {
            "jsonrpc": "2.0",
            "method": "create_record",
            "params": {"user_id": alice["id"], "category_id": cat1_id, "amount": 100.0},
            "id": 1,
        },
        {
            "jsonrpc": "2.0",
            "method": "create_record",
            "params": {"user_id": alice["id"], "category_id": cat2_id, "amount": 45.5},
            "id": 2,
        },
    ]
    batch_resp = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers=auth_headers(alice_token),
        json=batch_payload,
        timeout=5,
    )
    assert batch_resp.status_code == 200
    results = batch_resp.json()
    assert isinstance(results, list) and len(results) == 2

    by_id = {item["id"]: item for item in results}
    assert by_id[1]["jsonrpc"] == "2.0"
    assert by_id[1]["result"]["status"] == "created"
    assert isinstance(by_id[1]["result"]["record_id"], int)
    assert by_id[2]["result"]["status"] == "created"
    assert isinstance(by_id[2]["result"]["record_id"], int)

    # 3. Перевірка створених записів через get_records (JSON-RPC)
    list_resp = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers=auth_headers(alice_token),
        json={"jsonrpc": "2.0", "method": "get_records", "params": {}, "id": 3},
        timeout=5,
    )
    assert list_resp.status_code == 200
    rec_ids = {r["id"] for r in list_resp.json()["result"]}
    assert by_id[1]["result"]["record_id"] in rec_ids
    assert by_id[2]["result"]["record_id"] in rec_ids

    # 4. Auditor отримує -32001 на create_record через JSON-RPC (відмова від gRPC RBAC Interceptor)
    auditor_rpc = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers=auth_headers(auditor_token),
        json={
            "jsonrpc": "2.0",
            "method": "create_record",
            "params": {"category_id": cat1_id, "amount": 10.0},
            "id": 4,
        },
        timeout=5,
    )
    assert auditor_rpc.status_code == 200
    assert auditor_rpc.json()["error"]["code"] == -32001

    # 5. Стандартні помилки JSON-RPC 2.0 (-32700, -32600, -32601, -32602, -32001 без токена)
    parse_err = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers={**auth_headers(alice_token), "Content-Type": "application/json"},
        data="{invalid json",
        timeout=5,
    )
    assert parse_err.status_code == 200
    assert parse_err.json()["error"]["code"] == -32700

    empty_batch = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers=auth_headers(alice_token),
        json=[],
        timeout=5,
    )
    assert empty_batch.status_code == 200
    assert empty_batch.json()["error"]["code"] == -32600

    mixed_errors = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        headers=auth_headers(alice_token),
        json=[
            {"jsonrpc": "2.0", "method": "non_existent_method", "id": 10},
            {"jsonrpc": "2.0", "method": "create_record", "params": {"amount": -5}, "id": 11},
            {"jsonrpc": "1.0", "method": "get_records", "id": 12},
        ],
        timeout=5,
    )
    assert mixed_errors.status_code == 200
    err_by_id = {item["id"]: item["error"]["code"] for item in mixed_errors.json()}
    assert err_by_id[10] == -32601
    assert err_by_id[11] == -32602
    assert err_by_id[12] == -32600

    no_auth_rpc = requests.post(
        f"{EXPENSE_SERVICE_URL}/rpc",
        json={"jsonrpc": "2.0", "method": "get_records", "id": 13},
        timeout=5,
    )
    assert no_auth_rpc.status_code == 200
    assert no_auth_rpc.json()["error"]["code"] == -32001