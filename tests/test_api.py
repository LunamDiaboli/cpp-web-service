import datetime
import os
import uuid
import jwt
import pytest
import requests

BASE_URL = os.getenv("API_BASE_URL", "http://localhost:8080")
JWT_SECRET = os.getenv("JWT_SECRET_KEY", "dev_jwt_secret_key_change_in_prod")
ADMIN_USERNAME = os.getenv("ADMIN_USERNAME", "admin")
ADMIN_PASSWORD = os.getenv("ADMIN_PASSWORD", "admin123")


def unique(prefix: str) -> str:
    return f"{prefix}_{uuid.uuid4().hex[:8]}"


def auth_headers(token: str) -> dict:
    return {"Authorization": f"Bearer {token}"}


def register_and_login(username: str, password: str = "secret123", name: str | None = None):
    payload = {"username": username, "password": password}
    if name:
        payload["name"] = name
    r_reg = requests.post(f"{BASE_URL}/register", json=payload, timeout=5)
    assert r_reg.status_code == 201, r_reg.text

    r_login = requests.post(
        f"{BASE_URL}/login",
        json={"username": username, "password": password},
        timeout=5,
    )
    assert r_login.status_code == 200, r_login.text
    data = r_login.json()
    return data["user"], data["access_token"]


@pytest.fixture(scope="module")
def admin_session():
    r = requests.post(
        f"{BASE_URL}/login",
        json={"username": ADMIN_USERNAME, "password": ADMIN_PASSWORD},
        timeout=5,
    )
    assert r.status_code == 200, f"Admin login failed: {r.text}"
    data = r.json()
    assert data["user"]["role"] == "admin"
    return data["user"], data["access_token"]


# 1. Публічні маршрути (Healthcheck)
def test_healthchecks_are_public():
    live = requests.get(f"{BASE_URL}/healthz/live", timeout=5)
    assert live.status_code == 200
    assert live.json()["status"] == "alive"

    ready = requests.get(f"{BASE_URL}/healthz/ready", timeout=5)
    assert ready.status_code == 200
    assert ready.json()["status"] == "ready"
    assert ready.json()["database"] == "connected"

# 2. Реєстрація, Логін та структура JWT
def test_register_login_and_jwt_claims():
    uname = unique("alice")
    reg = requests.post(
        f"{BASE_URL}/register",
        json={"username": uname, "password": "strongpassword", "name": "Alice"},
        timeout=5,
    )
    assert reg.status_code == 201
    user_data = reg.json()
    assert user_data["username"] == uname
    assert user_data["name"] == "Alice"
    assert user_data["role"] == "user"
    assert "password_hash" not in user_data
    assert "password" not in user_data

    # Повторна реєстрація з тим самим username -> 409 Conflict
    dup = requests.post(
        f"{BASE_URL}/register",
        json={"username": uname, "password": "strongpassword"},
        timeout=5,
    )
    assert dup.status_code == 409

    # Невалідний пароль (< 6 символів) -> 400
    bad_reg = requests.post(
        f"{BASE_URL}/register",
        json={"username": unique("short"), "password": "123"},
        timeout=5,
    )
    assert bad_reg.status_code == 400

    # Неправильний пароль -> 401
    bad_login = requests.post(
        f"{BASE_URL}/login",
        json={"username": uname, "password": "wrongpassword"},
        timeout=5,
    )
    assert bad_login.status_code == 401

    # Успішний вхід + перевірка JWT claims
    login = requests.post(
        f"{BASE_URL}/login",
        json={"username": uname, "password": "strongpassword"},
        timeout=5,
    )
    assert login.status_code == 200
    body = login.json()
    assert body["token_type"] == "Bearer"
    decoded = jwt.decode(body["access_token"], JWT_SECRET, algorithms=["HS256"])
    assert decoded["sub"] == str(user_data["id"])
    assert decoded["username"] == uname
    assert decoded["roles"] == ["user"]
    assert decoded["iss"] == "expense-tracker"

# 3. Захист JWT: 401 без токена, з підробленим або простроченим токеном
def test_unauthorized_and_invalid_tokens():
    # Без заголовка Authorization
    assert requests.get(f"{BASE_URL}/users", timeout=5).status_code == 401
    assert requests.get(f"{BASE_URL}/category", timeout=5).status_code == 401
    assert requests.post(f"{BASE_URL}/record", json={}, timeout=5).status_code == 401

    # Підроблений підпис (інший секрет)
    forged = jwt.encode(
        {
            "iss": "expense-tracker",
            "sub": "1",
            "roles": ["admin"],
            "exp": datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(hours=1),
        },
        "wrong_secret_key",
        algorithm="HS256",
    )
    assert requests.get(f"{BASE_URL}/users", headers=auth_headers(forged), timeout=5).status_code == 401

    # Прострочений токен
    expired = jwt.encode(
        {
            "iss": "expense-tracker",
            "sub": "1",
            "roles": ["admin"],
            "exp": datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(minutes=5),
        },
        JWT_SECRET,
        algorithm="HS256",
    )
    assert requests.get(f"{BASE_URL}/users", headers=auth_headers(expired), timeout=5).status_code == 401

# 4. RBAC: роль user (ізоляція даних, 403 на адмін-маршрути, 404 на чужі дані)
def test_rbac_user_isolation_and_restrictions(admin_session):
    _, admin_token = admin_session

    user1, token1 = register_and_login(unique("u1"))
    user2, token2 = register_and_login(unique("u2"))

    # Адміністратор створює глобальну категорію
    g_cat_resp = requests.post(
        f"{BASE_URL}/category/global",
        json={"name": unique("GlobalFood")},
        headers=auth_headers(admin_token),
        timeout=5,
    )
    assert g_cat_resp.status_code == 201
    global_cat = g_cat_resp.json()
    assert global_cat["user_id"] is None

    # user не має доступу до адмін-маршрутів (403)
    assert requests.get(f"{BASE_URL}/users", headers=auth_headers(token1), timeout=5).status_code == 403
    assert requests.post(
        f"{BASE_URL}/category/global",
        json={"name": "HackGlobal"},
        headers=auth_headers(token1),
        timeout=5,
    ).status_code == 403
    assert requests.patch(
        f"{BASE_URL}/user/{user2['id']}/role",
        json={"role": "admin"},
        headers=auth_headers(token1),
        timeout=5,
    ).status_code == 403
    assert requests.delete(
        f"{BASE_URL}/user/{user2['id']}",
        headers=auth_headers(token1),
        timeout=5,
    ).status_code == 403

    # user бачить свій профіль (200), але чужий повертає 404
    assert requests.get(f"{BASE_URL}/user/{user1['id']}", headers=auth_headers(token1), timeout=5).status_code == 200
    assert requests.get(f"{BASE_URL}/user/{user2['id']}", headers=auth_headers(token1), timeout=5).status_code == 404

    # user1 створює персональну категорію
    p_cat_resp = requests.post(
        f"{BASE_URL}/category",
        json={"name": unique("U1Personal")},
        headers=auth_headers(token1),
        timeout=5,
    )
    assert p_cat_resp.status_code == 201
    p_cat1 = p_cat_resp.json()
    assert p_cat1["user_id"] == user1["id"]

    # user1 не може створити категорію для user2 (404)
    assert requests.post(
        f"{BASE_URL}/category",
        json={"name": "Injected", "user_id": user2["id"]},
        headers=auth_headers(token1),
        timeout=5,
    ).status_code == 404

    # user2 не бачить персональну категорію user1, але бачить глобальну
    cats_u2 = requests.get(f"{BASE_URL}/category", headers=auth_headers(token2), timeout=5).json()
    cat_ids_u2 = {c["id"] for c in cats_u2}
    assert global_cat["id"] in cat_ids_u2
    assert p_cat1["id"] not in cat_ids_u2

    # user1 не може видалити глобальну категорію (403)
    assert requests.delete(
        f"{BASE_URL}/category/{global_cat['id']}",
        headers=auth_headers(token1),
        timeout=5,
    ).status_code == 403

    # user2 не може видалити персональну категорію user1 (404)
    assert requests.delete(
        f"{BASE_URL}/category/{p_cat1['id']}",
        headers=auth_headers(token2),
        timeout=5,
    ).status_code == 404

    # user1 створює запис витрати у своїй персональній категорії
    rec_resp = requests.post(
        f"{BASE_URL}/record",
        json={"category_id": p_cat1["id"], "amount": 125.50},
        headers=auth_headers(token1),
        timeout=5,
    )
    assert rec_resp.status_code == 201
    rec1 = rec_resp.json()
    assert rec1["user_id"] == user1["id"]

    # user2 не може використати чужу персональну категорію (400)
    assert requests.post(
        f"{BASE_URL}/record",
        json={"category_id": p_cat1["id"], "amount": 50.0},
        headers=auth_headers(token2),
        timeout=5,
    ).status_code == 400

    # user2 не може прочитати або видалити чужий запис (404)
    assert requests.get(f"{BASE_URL}/record/{rec1['id']}", headers=auth_headers(token2), timeout=5).status_code == 404
    assert requests.delete(f"{BASE_URL}/record/{rec1['id']}", headers=auth_headers(token2), timeout=5).status_code == 404
    assert requests.get(
        f"{BASE_URL}/record",
        params={"user_id": user1["id"]},
        headers=auth_headers(token2),
        timeout=5,
    ).status_code == 404

    # user1 видаляє власний запис і власну категорію
    assert requests.delete(f"{BASE_URL}/record/{rec1['id']}", headers=auth_headers(token1), timeout=5).status_code == 204
    assert requests.delete(f"{BASE_URL}/category/{p_cat1['id']}", headers=auth_headers(token1), timeout=5).status_code == 204

# 5. RBAC: ролі auditor (read-only скрізь) та admin (повний контроль)
def test_rbac_auditor_and_admin_flows(admin_session):
    _, admin_token = admin_session

    # Створюємо звичайного користувача та підвищуємо його до auditor
    auditor_uname = unique("auditor")
    auditor_user, _ = register_and_login(auditor_uname, "auditpass")

    promote = requests.patch(
        f"{BASE_URL}/user/{auditor_user['id']}/role",
        json={"role": "auditor"},
        headers=auth_headers(admin_token),
        timeout=5,
    )
    assert promote.status_code == 200
    assert promote.json()["role"] == "auditor"

    # Отримуємо новий JWT із роллю auditor
    auditor_login = requests.post(
        f"{BASE_URL}/login",
        json={"username": auditor_uname, "password": "auditpass"},
        timeout=5,
    )
    assert auditor_login.status_code == 200
    auditor_token = auditor_login.json()["access_token"]

    # Створюємо ще одного користувача, категорію та запис для перевірки читання аудитором
    target_user, target_token = register_and_login(unique("target"))
    cat = requests.post(
        f"{BASE_URL}/category",
        json={"name": unique("TargetCat")},
        headers=auth_headers(target_token),
        timeout=5,
    ).json()
    rec = requests.post(
        f"{BASE_URL}/record",
        json={"category_id": cat["id"], "amount": 99.99},
        headers=auth_headers(target_token),
        timeout=5,
    ).json()

    # auditor може читати дані всіх користувачів (200)
    assert requests.get(f"{BASE_URL}/users", headers=auth_headers(auditor_token), timeout=5).status_code == 200
    assert requests.get(f"{BASE_URL}/user/{target_user['id']}", headers=auth_headers(auditor_token), timeout=5).status_code == 200
    assert requests.get(f"{BASE_URL}/category", headers=auth_headers(auditor_token), timeout=5).status_code == 200
    assert requests.get(f"{BASE_URL}/record/{rec['id']}", headers=auth_headers(auditor_token), timeout=5).status_code == 200
    filtered = requests.get(
        f"{BASE_URL}/record",
        params={"user_id": target_user["id"]},
        headers=auth_headers(auditor_token),
        timeout=5,
    )
    assert filtered.status_code == 200
    assert any(r["id"] == rec["id"] for r in filtered.json())

    # auditor отримує 403 на будь-які мутації
    assert requests.post(
        f"{BASE_URL}/category",
        json={"name": "AuditCat"},
        headers=auth_headers(auditor_token),
        timeout=5,
    ).status_code == 403
    assert requests.post(
        f"{BASE_URL}/category/global",
        json={"name": "AuditGlobal"},
        headers=auth_headers(auditor_token),
        timeout=5,
    ).status_code == 403
    assert requests.delete(f"{BASE_URL}/category/{cat['id']}", headers=auth_headers(auditor_token), timeout=5).status_code == 403
    assert requests.post(
        f"{BASE_URL}/record",
        json={"category_id": cat["id"], "amount": 10.0},
        headers=auth_headers(auditor_token),
        timeout=5,
    ).status_code == 403
    assert requests.delete(f"{BASE_URL}/record/{rec['id']}", headers=auth_headers(auditor_token), timeout=5).status_code == 403
    assert requests.delete(f"{BASE_URL}/user/{target_user['id']}", headers=auth_headers(auditor_token), timeout=5).status_code == 403
    assert requests.patch(
        f"{BASE_URL}/user/{target_user['id']}/role",
        json={"role": "admin"},
        headers=auth_headers(auditor_token),
        timeout=5,
    ).status_code == 403

    # admin може видалити чужий запис, категорію і самого користувача (204)
    assert requests.delete(f"{BASE_URL}/record/{rec['id']}", headers=auth_headers(admin_token), timeout=5).status_code == 204
    assert requests.delete(f"{BASE_URL}/category/{cat['id']}", headers=auth_headers(admin_token), timeout=5).status_code == 204
    assert requests.delete(f"{BASE_URL}/user/{target_user['id']}", headers=auth_headers(admin_token), timeout=5).status_code == 204
    assert requests.delete(f"{BASE_URL}/user/{auditor_user['id']}", headers=auth_headers(admin_token), timeout=5).status_code == 204