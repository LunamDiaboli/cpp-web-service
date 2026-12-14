# C++ Web Service — Expense Tracker (REST / gRPC / JSON-RPC 2.0 / OpenTelemetry)

Вебсервіс на мові C++, розроблений у межах курсу *«Технології розроблення серверних компонентів»*:
* **Лабораторна робота №1:** Налаштування середовища, Docker Compose, Healthcheck API, керування залежностями (`vcpkg`) та GitHub Actions CI.
* **Лабораторна робота №2:** Проєктування базового RESTful API (`User`, `Category`, `Record`) зі збереженням даних в оперативній пам'яті (**In-Memory**) та тестування через **Bruno OpenCollection**.
* **Лабораторна робота №3:** Інтеграція реляційної БД **PostgreSQL 16**, ORM-шару (`libpqxx`), версіонованих SQL-міграцій, DTO-валідації та бізнес-логіки згідно індивідуального варіанта (**Варіант №2**).
* **Лабораторна робота №4:** Реалізація реєстрації та автентифікації користувачів (**Argon2id** + **JWT HS256**), рольового розмежування доступу (**RBAC**: `user`, `auditor`, `admin`) та інтеграційних тестів на **Pytest** у CI/CD.
* **Лабораторна робота №5:** Мікросервісна декомпозиція на `user-service` та `expense-service` з незалежними базами даних (`user_db`, `expense_db`), синхронна міжсервісна авторизація через **gRPC** + **`RBACServerInterceptor`** та реалізація протоколу **JSON-RPC 2.0** (`POST /rpc`, single & batch).
* **Лабораторна робота №6:** Спостережуваність (**Observability**) на базі **CNCF OpenTelemetry C++ SDK (`v1.17.0`)**: розподілене трасування з W3C Trace Context через HTTP та gRPC Metadata (**Jaeger**), технічні та бізнес-метрики (**OTel Collector** → **Prometheus** → **Grafana**), структуровані JSON-логи з кореляцією `trace_id`/`span_id` та автоматизовані Observability-тести в CI.

---

## Стек технологій
* **Мова програмування:** `C++20`
* **Веб-фреймворк:** `Crow`
* **Міжсервісна взаємодія та RPC:** `gRPC` (`libgrpc++`), `Protocol Buffers`, `JSON-RPC 2.0`
* **База даних та ORM:** `PostgreSQL 16`, `libpqxx`
* **Безпека та автентифікація:** `libsodium` (Argon2id), `jwt-cpp`, `nlohmann-json`
* **Спостережуваність (Observability):** `OpenTelemetry C++ SDK (v1.17.0)`, `OpenTelemetry Collector`, `Jaeger`, `Prometheus`, `Grafana`
* **Система збірки:** `CMake / Ninja` (`vcpkg` у ЛР №1–4; системні пакети Ubuntu 24.04 + multi-stage Docker у ЛР №5–6)
* **Контейнеризація:** `Docker`, `Docker Compose`
* **CI/CD:** `GitHub Actions`
* **Тестування API:** `Pytest`, `Bruno OpenCollection`

---

## Лабораторна робота №1
### Системні ендпоінти (Healthcheck API)
Сервіс прослуховує порт `8080` та надає два маршрути перевірки стану:

| Ендпоінт | HTTP Метод | Статус | Опис / JSON-структура |
| :--- | :---: | :---: | :--- |
| `/healthz/live` | `GET` | `200 OK` | **Liveness Probe** — перевірка виконання процесу застосунку |
| `/healthz/ready` | `GET` | `200 OK` | **Readiness Probe** — перевірка готовності обробляти трафік |

Приклади JSON-відповідей:

* **GET `/healthz/live`**
  ```json
  {
    "status": "alive",
    "timestamp": "2026-10-14T15:00:00Z"
  }
  ```

* **GET `/healthz/ready`**
  ```json
  {
    "status": "ready",
    "database": "not_connected_yet",
    "timestamp": "2026-10-14T15:00:00Z"
  }
  ```

---

## Лабораторна робота №2
### RESTful-ендпоінти системи обліку витрат
Усі дані зберігаються в потокобезпечному In-Memory сховищі протягом життєвого циклу процесу.

### 1. Користувачі (`User`)

| Ендпоінт | HTTP Метод | Коди відповіді | Опис |
| :--- | :---: | :---: | :--- |
| `/users` | `GET` | `200 OK` | Отримати список усіх користувачів |
| `/user/<user_id>` | `GET` | `200 OK`, `404 Not Found` | Отримати користувача за ID |
| `/user` | `POST` | `201 Created`, `400 Bad Request` | Створити нового користувача |
| `/user/<user_id>` | `DELETE` | `204 No Content`, `404 Not Found` | Видалити користувача за ID |

* **Приклад тіла запиту `POST /user`:**
  ```json
  {
    "name": "Ivan Petrenko"
  }
  ```

### 2. Категорії витрат (`Category`)

| Ендпоінт | HTTP Метод | Коди відповіді | Опис |
| :--- | :---: | :---: | :--- |
| `/category` | `GET` | `200 OK` | Отримати список усіх категорій |
| `/category` | `POST` | `201 Created`, `400 Bad Request` | Створити нову категорію |
| `/category/<category_id>` | `DELETE` | `204 No Content`, `404 Not Found` | Видалити категорію за ID |

* **Приклад тіла запиту `POST /category`:**
  ```json
  {
    "name": "Food & Groceries"
  }
  ```

### 3. Записи витрат (`Record`)

| Ендпоінт | HTTP Метод | Коди відповіді | Опис |
| :--- | :---: | :---: | :--- |
| `/record` | `POST` | `201 Created`, `400 Bad Request`, `404 Not Found` | Створити запис про витрату |
| `/record/<record_id>` | `GET` | `200 OK`, `404 Not Found` | Отримати запис за ID |
| `/record/<record_id>` | `DELETE` | `204 No Content`, `404 Not Found` | Видалити запис за ID |
| `/record?user_id=X&category_id=Y` | `GET` | `200 OK`, `400 Bad Request` | Фільтрація записів за `user_id` та/або `category_id` |

* **Приклад тіла запиту `POST /record`:**
  ```json
  {
    "user_id": 1,
    "category_id": 1,
    "amount": 245.50
  }
  ```

* **Валідація `GET /record` без query-параметрів (`400 Bad Request`):**
  ```json
  {
    "error": "invalid_request",
    "message": "At least one query parameter ('user_id' or 'category_id') is required for filtration"
  }
  ```

---

## Лабораторна робота №3
### Інтеграція PostgreSQL, ORM, міграцій, валідації та бізнес-логіка (Варіант №2)

У межах **Лабораторної роботи №3** застосунок переведено з In-Memory сховища на персистентну реляційну базу даних **PostgreSQL 16** із використанням C++ ORM-шару на базі **libpqxx**, версіонованих SQL-міграцій та DTO-валідації вхідних даних.

### Розрахунок індивідуального варіанта
* **Порядковий номер у списку групи ($N$):** `10`
* **Формула:** $V = (N \bmod 3) + 1 = (10 \bmod 3) + 1 = 1 + 1 = 2$
* **Обраний варіант ($V = 2$):** **Персональні та глобальні категорії**

### Реалізована бізнес-логіка (Варіант №2)
* **Глобальні категорії (`user_id = NULL`):** створюються без зазначення `user_id`, доступні для перегляду та вибору всім користувачам.
* **Персональні категорії (`user_id` вказано):** прив'язані до конкретного власника; відображаються лише при запиті `GET /category?user_id=<id>` для їхнього власника та можуть використовуватися при створенні витрати (`POST /record`) виключно ним (при спробі вибору іншим користувачем повертається `400 Bad Request` з кодом `category_access_denied`).

### Оновлення API та бази даних
* **База даних:** `PostgreSQL 16` (`docker-compose.yaml`, збереження даних у volume `postgres_data`).
* **Міграції (`migrations/`):**
  * `V1__init_schema.sql` — створення таблиць `users`, `categories`, `records` зі зв'язками `FOREIGN KEY` та `ON DELETE CASCADE`.
  * `V2__personal_and_global_categories.sql` — додавання колонки `user_id` та індексу до таблиці `categories`.
* **Оновлені маршрути категорій:**
  * `POST /category` — приймає необов'язкове поле `user_id` (якщо не передано або `null` — створюється глобальна категорія).
  * `GET /category?user_id=<id>` — повертає глобальні категорії та персональні категорії вказаного користувача (без параметра — лише глобальні).

---

## Лабораторна робота №4
### Автентифікація (Argon2id + JWT HS256), авторизація (RBAC) та інтеграційні тести

У межах **Лабораторної роботи №4** систему захищено повноцінним механізмом автентифікації та рольового розмежування доступу (RBAC).

### Зміни в БД та конфігурації
* **Міграція `V3__auth_and_rbac.sql`:** додано унікальне поле `username`, `password_hash` та `role` (значення за замовчуванням `'user'`) до таблиці `users`.
* **Автоматична ініціалізація адміністратора:** під час старту сервер перевіряє наявність початкового адміністратора (`ADMIN_USERNAME` / `ADMIN_PASSWORD`) та створює його, якщо обліковий запис ще не існує.

### Змінні оточення

| Змінна | Призначення | Значення за замовчуванням |
| :--- | :--- | :--- |
| `DATABASE_URL` | Рядок підключення до PostgreSQL | `postgresql://postgres:postgres_password@postgres:5432/expense_tracker` |
| `JWT_SECRET_KEY` | Секретний ключ для підпису та перевірки JWT (HS256) | `dev_jwt_secret_key_change_in_prod` |
| `ADMIN_USERNAME` | Логін початкового адміністратора | `admin` |
| `ADMIN_PASSWORD` | Пароль початкового адміністратора | `admin123` |
| `TEST_FROZEN_TIME` | Фіксований UTC-час (ISO-8601) для детермінованих тестів | *(не задано — системний час)* |

### Ендпоінти автентифікації та адміністрування

| Ендпоінт | HTTP Метод | Коди відповіді | Опис |
| :--- | :---: | :---: | :--- |
| `/register` | `POST` | `201 Created`, `400 Bad Request`, `409 Conflict` | Реєстрація нового користувача з роллю `user` (пароль хешується через **Argon2id**) |
| `/login` | `POST` | `200 OK`, `400 Bad Request`, `401 Unauthorized` | Перевірка облікових даних та видача **JWT (HS256)** строком дії 24 години |
| `/user/<user_id>/role` | `PATCH` | `200 OK`, `400 Bad Request`, `403 Forbidden`, `404 Not Found` | Зміна ролі користувача (`user`, `auditor`, `admin`) — лише для `admin` |
| `/category/global` | `POST` | `201 Created`, `400 Bad Request`, `403 Forbidden` | Створення глобальної категорії (`user_id = null`) — лише для `admin` |

* **Приклад запиту `POST /register`:**
  ```json
  {
    "username": "alice",
    "password": "StrongPassword123",
    "name": "Alice"
  }
  ```

* **Приклад запиту та відповіді `POST /login`:**
  ```json
  // Запит
  {
    "username": "alice",
    "password": "StrongPassword123"
  }

  // Відповідь 200 OK
  {
    "access_token": "<JWT_TOKEN>",
    "token_type": "Bearer",
    "user": {
      "id": 2,
      "username": "alice",
      "name": "Alice",
      "role": "user"
    }
  }
  ```

Усі захищені маршрути вимагають передачі заголовка:
```http
Authorization: Bearer <access_token>
```
JWT містить claims `iss` (`"expense-tracker"`), `sub` (ID користувача), `username`, `roles`, `iat` та `exp`. Поле `password_hash` ніколи не повертається у відповідях API.

### Рольова модель доступу (RBAC)

* **`user`** (призначається при реєстрації) — має доступ лише до власного профілю, своїх персональних і глобальних категорій, а також власних записів витрат. Спроба викликати адміністративні маршрути повертає `403 Forbidden`, а спроба доступу до чужих ресурсів за ID — `404 Not Found` (захист від перебору ID).
* **`auditor`** — глобальний доступ лише для читання (`GET`) усіх користувачів, категорій та записів витрат для аудиту й аналітики. Будь-які операції створення, оновлення або видалення повертають `403 Forbidden`.
* **`admin`** — повний доступ до системи: перегляд усіх даних, створення глобальних категорій, зміна ролей користувачів, видалення будь-яких записів, категорій і облікових записів.

### Матриця прав доступу

| Метод та маршрут | `user` | `auditor` | `admin` |
| :--- | :---: | :---: | :---: |
| `GET /healthz/live`, `GET /healthz/ready` | Публічний | Публічний | Публічний |
| `POST /register`, `POST /login` | Публічний | Публічний | Публічний |
| `GET /users` | `403` | `200` (усі) | `200` (усі) |
| `GET /user/<id>` | Лише свій (чужий → `404`) | `200` (будь-який) | `200` (будь-який) |
| `PATCH /user/<id>/role` | `403` | `403` | `200` |
| `DELETE /user/<id>` | `403` | `403` | `204` |
| `GET /category` | Глобальні + власні | Усі (або `?user_id=`) | Усі (або `?user_id=`) |
| `POST /category` | Лише власна (`201`) | `403` | Для будь-кого (`201`) |
| `POST /category/global` | `403` | `403` | `201` |
| `DELETE /category/<id>` | Власна → `204`, глобальна → `403`, чужа → `404` | `403` | Будь-яка (`204`) |
| `POST /record` | Лише власний (`201`) | `403` | Для будь-кого (`201`) |
| `GET /record/<id>` | Лише свій (чужий → `404`) | Будь-який (`200`) | Будь-який (`200`) |
| `GET /record` | Лише свої (чужий `user_id` → `404`) | За всіма користувачами | За всіма користувачами |
| `DELETE /record/<id>` | Лише свій (чужий → `404`) | `403` | Будь-який (`204`) |

---

# Лабораторна робота №5
### Мікросервісна декомпозиція, gRPC RBAC Interceptor та JSON-RPC 2.0

У межах **Лабораторної роботи №5** моноліт декомпозовано на два незалежні мікросервіси з автономними базами даних (патерн **Database-per-Service**), синхронною міжсервісною авторизацією через **gRPC** та підтримкою **JSON-RPC 2.0**.

### Архітектура мікросервісів

```text
                       ┌───────────────────────────────────────┐
                       │             Клієнт / Тести            │
                       └──────────┬──────────────────┬─────────┘
                                  │ HTTP :8081       │ HTTP :8082
                                  │ (REST)           │ (REST + JSON-RPC 2.0 /rpc)
                                  ▼                  ▼
                     ┌────────────────────┐    ┌────────────────────┐
                     │    user-service    │◄───│  expense-service   │
                     │                    │gRPC│                    │
                     │ • Crow HTTP :8081  │:50051 • Crow HTTP :8082 │
                     │ • gRPC AuthService │    │ • AuthGrpcClient   │
                     │ • RBAC Interceptor │    │ • JsonRpcDispatcher│
                     │ • Argon2id + JWT   │    │ • Categories/Recs  │
                     └─────────┬──────────┘    └─────────┬──────────┘
                               │                         │
                               ▼                         ▼
                     ┌────────────────────┐    ┌────────────────────┐
                     │      user_db       │    │     expense_db     │
                     │   PostgreSQL 16    │    │   PostgreSQL 16    │
                     │   (таблиця users)  │    │ (categories,       │
                     │                    │    │  records)          │
                     └────────────────────┘    └────────────────────┘
```

| Сервіс | Порти | База даних | Зона відповідальності |
| :--- | :--- | :--- | :--- |
| **`user-service`** | HTTP `:8081`, gRPC `:50051` | `user_db` | Реєстрація, Argon2id, JWT (HS256), керування ролями, gRPC `AuthService.ValidateToken` + `RBACServerInterceptor` |
| **`expense-service`** | HTTP `:8082` | `expense_db` | Персональні та глобальні категорії (Варіант №2), витрати без FK на `users`, REST API, JSON-RPC 2.0 (`POST /rpc`), gRPC-клієнт до `user-service` |

### Міжсервісна взаємодія (gRPC + `RBACServerInterceptor`)
`expense-service` не зберігає `JWT_SECRET_KEY` і не звертається до `user_db`. Для кожного захищеного REST- або JSON-RPC-запиту виконується такий ланцюг:
1. `expense-service` вилучає `Bearer`-токен із заголовка `Authorization` і викликає gRPC-метод `auth.AuthService/ValidateToken` на `user_service:50051`, передаючи `authorization` та `x-required-roles` у **gRPC Metadata**.
2. **`RBACServerInterceptor`** у `user-service` перехоплює виклик на етапі `POST_RECV_INITIAL_METADATA`, валідує підпис/термін дії JWT і дозволені ролі:
   * при невалідному або відсутньому токені повертає `UNAUTHENTICATED` (HTTP `401` / JSON-RPC `-32001`);
   * при недостатніх правах повертає `PERMISSION_DENIED` (HTTP `403` / JSON-RPC `-32001`).
3. Обробник `AuthGrpcServiceImpl::ValidateToken` додатково перевіряє існування користувача та актуальну роль у `user_db` (токен видаленого користувача відхиляється одразу).

### JSON-RPC 2.0 (`POST http://localhost:8082/rpc`)
Ендпоінт підтримує одиночні запити (**single**), пакетні масиви (**batch**) та нотифікації без поля `id` (`204 No Content`).

| Метод | Дозволені ролі | Параметри (`params`) |
| :--- | :--- | :--- |
| `create_category` | `user`, `admin` | `{"name": "string", "user_id"?: int \| null}` |
| `create_global_category` | `admin` | `{"name": "string"}` |
| `get_categories` | `user`, `auditor`, `admin` | `{"user_id"?: int}` |
| `create_record` | `user`, `admin` | `{"category_id": int, "amount": number, "user_id"?: int}` |
| `get_records` | `user`, `auditor`, `admin` | `{"user_id"?: int, "category_id"?: int}` |
| `get_record` | `user`, `auditor`, `admin` | `{"record_id": int}` |
| `delete_record` | `user`, `admin` | `{"record_id": int}` |

* **Коди помилок:** `-32700` (Parse error), `-32600` (Invalid Request), `-32601` (Method not found), `-32602` (Invalid params), `-32001` (Auth / RBAC denied), `-32002` (Resource not found / Category access denied).

* **Приклад пакетного запиту (Batch) `POST /rpc`:**
  ```json
  [
    {
      "jsonrpc": "2.0",
      "method": "create_record",
      "params": { "category_id": 1, "amount": 100.0 },
      "id": 1
    },
    {
      "jsonrpc": "2.0",
      "method": "get_records",
      "params": {},
      "id": 2
    }
  ]
  ```

---

# Лабораторна робота №6
### Спостережуваність (Observability): OpenTelemetry, Jaeger, Prometheus, Grafana

У межах **Лабораторної роботи №6** обидва мікросервіси (`user-service` та `expense-service`) інструментовано нативним **CNCF OpenTelemetry C++ SDK (`v1.17.0`)** та інтегровано з повним стеком спостережуваності (**Traces + Metrics + Correlated JSON Logs**).

### Архітектура телеметрії

```text
  ┌───────────────────┐  gRPC + W3C traceparent   ┌───────────────────┐
  │  expense-service  │──────────────────────────►│   user-service    │
  │  (OTel C++ SDK)   │                           │  (OTel C++ SDK)   │
  └─────────┬─────────┘                           └─────────┬─────────┘
            │ OTLP/HTTP (:4318)                             │ OTLP/HTTP (:4318)
            └───────────────────────┬───────────────────────┘
                                    ▼
                     ┌─────────────────────────────┐
                     │   OpenTelemetry Collector   │
                     └──────┬───────────────┬──────┘
                            │ OTLP/gRPC     │ Prometheus Exporter (:8889)
                            ▼               ▼
                     ┌─────────────┐ ┌─────────────┐
                     │   Jaeger    │ │ Prometheus  │
                     │ UI :16686   │ │ UI :9090    │
                     └─────────────┘ └──────┬──────┘
                                            │ PromQL
                                            ▼
                                     ┌─────────────┐
                                     │   Grafana   │
                                     │ UI :3000    │
                                     └─────────────┘
```

### Компоненти стеку спостережуваності

| Контейнер / Сервіс | Порти | Призначення |
| :--- | :--- | :--- |
| **`otel-collector`** | `:4318` (OTLP/HTTP), `:8889` (metrics) | Приймає спани та метрики від обох C++-сервісів, маршрутизує трейси у Jaeger і віддає метрики для Prometheus |
| **`jaeger`** | `:16686` (UI & API) | Зберігання та візуалізація розподілених трасувань (`expense-service` → gRPC → `user-service` → PostgreSQL) |
| **`prometheus`** | `:9090` (UI & API) | Збір і зберігання часових рядів (scrape `otel-collector:8889`) |
| **`grafana`** | `:3000` (UI, `admin`/`admin`) | Автоматично налаштований Prometheus datasource та провіжнений дашборд мікросервісів |

### Три стовпи Observability

1. **Distributed Tracing (W3C Trace Context):**
   * Вхідний HTTP-заголовок `traceparent` автоматично вилучається в `observe_http(...)`, а кожна відповідь містить заголовок **`X-Trace-Id`**.
   * При міжсервісному виклику `AuthGrpcClient::validate_token` інжектить поточний W3C-контекст у **gRPC Metadata**, а `AuthGrpcServiceImpl` у `user-service` вилучає його — у результаті HTTP-, gRPC-, JSON-RPC- та DB-спани обох мікросервісів об'єднуються в єдиний трейс у Jaeger.
2. **Metrics (RED + бізнес-метрики):**
   * HTTP-метрики: лічильник запитів та гістограма тривалості за `method`, `route`, `status`.
   * gRPC та JSON-RPC метрики: кількість викликів автентифікації та RPC-методів із результатом (`ok` / `error`).
   * Бізнес-метрики витрат: кількість створених витрат і сумарна сума витрат.
3. **Structured JSON Logs із кореляцією трасувань:**
   * Обидва сервіси пишуть структуровані JSON-логи у `stdout`, автоматично прикріплюючи активні `trace_id` та `span_id`:
     ```json
     {"fields":{"duration_ms":7.68,"method":"GET","route":"/healthz/ready","status":200},"level":"INFO","message":"HTTP request completed","service":"user-service","span_id":"9c285ebff362a804","timestamp":"2026-12-14T13:24:50Z","trace_id":"b39cd1fc2d3ffd860542d38e205474f8"}
     ```

### Структура репозиторію

```text
.
├── observability/                              # Конфігурації OTel Collector, Prometheus та Grafana provisioning
├── proto/
│   └── auth.proto                              # Protobuf-контракт AuthService (ValidateToken)
├── services/
│   ├── user-service/
│   │   ├── Dockerfile
│   │   ├── CMakeLists.txt
│   │   ├── migrations/V1__init_users.sql
│   │   └── src/                                # main.cpp, telemetry.hpp, auth.hpp, grpc_server.hpp, orm.hpp, models.hpp, schemas.hpp, migrator.hpp
│   └── expense-service/
│       ├── Dockerfile
│       ├── CMakeLists.txt
│       ├── migrations/V1__init_expenses.sql
│       └── src/                                # main.cpp, telemetry.hpp, grpc_client.hpp, json_rpc.hpp, orm.hpp, models.hpp, migrator.hpp
├── tests/
│   ├── requirements.txt
│   ├── test_api.py                             # Тести REST, gRPC RBAC, JSON-RPC 2.0
│   └── test_observability.py                   # Тести Jaeger W3C tracing, Prometheus metrics, Grafana, JSON logs
├── .github/workflows/ci.yml
└── docker-compose.yml
```

### Змінні оточення (ЛР №5–6)

| Змінна | Сервіс | Значення за замовчуванням |
| :--- | :--- | :--- |
| `DATABASE_URL` | обидва | `postgresql://postgres:postgres_password@user_db:5432/user_db` / `...@expense_db:5432/expense_db` |
| `HTTP_PORT` | обидва | `8081` (`user-service`), `8082` (`expense-service`) |
| `GRPC_PORT` | `user-service` | `50051` |
| `JWT_SECRET_KEY` | `user-service` | `dev_jwt_secret_key_change_in_prod` |
| `ADMIN_USERNAME` / `ADMIN_PASSWORD` | `user-service` | `admin` / `admin123` |
| `USER_SERVICE_GRPC_ADDR` | `expense-service` | `user_service:50051` |
| `OTEL_EXPORTER_OTLP_ENDPOINT` | обидва | `http://otel-collector:4318` |
| `TEST_FROZEN_TIME` | обидва | *(не задано — системний час)* |

---

## Інструкція локального запуску через Docker Compose

### Вимоги
* Встановлений `Docker Desktop` (Docker Compose v2).
* `git` для клонування репозиторію.

### Кроки запуску

1. Клонування репозиторію:
```bash
git clone [https://github.com/LunamDiaboli/cpp-web-service.git](https://github.com/LunamDiaboli/cpp-web-service.git)
cd cpp-web-service
```

2. Збірка та запуск усіх 8 контейнерів (`user_db`, `expense_db`, `user_service`, `expense_service`, `otel-collector`, `jaeger`, `prometheus`, `grafana`):
```bash
docker compose up -d --build
```

3. Перевірка готовності мікросервісів та UI спостережуваності:
* **user-service:** `http://localhost:8081/healthz/live`, `http://localhost:8081/healthz/ready`
* **expense-service:** `http://localhost:8082/healthz/live`, `http://localhost:8082/healthz/ready`
* **Jaeger UI:** `http://localhost:16686`
* **Prometheus UI:** `http://localhost:9090`
* **Grafana UI:** `http://localhost:3000` (логін/пароль: `admin` / `admin`)

4. Зупинка контейнерів (додайте `-v` для очищення томів БД):
```bash
docker compose down
```

---

## Автоматизоване тестування API та Observability (Pytest + GitHub Actions CI)

У директорії `tests/` реалізовано 9 інтеграційних тестів (`tests/test_api.py` та `tests/test_observability.py`), які автоматично запускаються у пайплайні **GitHub Actions** (`.github/workflows/ci.yml`) та перевіряють:
1. Liveness/readiness проби обох мікросервісів (`8081` та `8082`).
2. Реєстрацію, захист від дублікатів (`409`), Argon2id-паролі (`401`) та структуру JWT claims.
3. Міжсервісну валідацію через gRPC `ValidateToken` і блокування відсутніх, підроблених, прострочених токенів та токенів видалених користувачів.
4. Міжсервісний RBAC (`user`, `auditor`, `admin`), глобальні/персональні категорії та ізоляцію ресурсів.
5. JSON-RPC 2.0 (`POST /rpc`): single та batch запити, відмову `auditor` через `RBACServerInterceptor` (`-32001`) та стандартні помилки протоколу (`-32700`, `-32600`, `-32601`, `-32602`).
6. Готовність стеку спостережуваності (Jaeger, активний Prometheus scrape target, Grafana datasource і провіжнений дашборд).
7. Наскрізну передачу W3C `traceparent` через HTTP і gRPC Metadata з перевіркою `X-Trace-Id` та об'єднаного трейсу `expense-service` + `user-service` у Jaeger API.
8. Наявність HTTP-, JSON-RPC- та бізнес-метрик витрат у Prometheus API.
9. Кореляцію структурованих JSON-логів із `trace_id` та `span_id`.

### Локальний запуск тестів
```bash
pip install -r tests/requirements.txt
pytest -v tests/
```

---

## Тестування API за допомогою Bruno OpenCollection

У директорії `bruno_collection/` збережено колекцію запитів Bruno, створену в межах монолітних версій (ЛР №2–4, `baseUrl = http://localhost:8080`).

### Як запустити колекцію
1. Встановіть клієнт [Bruno](https://www.usebruno.com/).
2. Натисніть **Open Collection** та оберіть папку `bruno_collection/` у корені проєкту.
3. Оберіть середовище **`Local`** та виконайте запити з папок `Users`, `Categories`, `Records` і `Healthcheck` (для ЛР №5–6 маршрути `Users` працюють на `:8081`, а `Categories`/`Records` — на `:8082`).

---

## Теги версій лабораторних робіт
* `lab1.0` — Лабораторна робота №1 (базовий HTTP-сервіс, Healthcheck, Docker, CI).
* `lab2.0` — Лабораторна робота №2 (In-Memory REST API, Bruno OpenCollection).
* `lab3.0` — Лабораторна робота №3 (PostgreSQL, ORM, міграції, Варіант №2).
* `lab4.0` — Лабораторна робота №4 (Argon2id, JWT HS256, RBAC, Pytest CI).
* `lab5.0` — Лабораторна робота №5 (мікросервіси `user-service` і `expense-service`, gRPC RBAC Interceptor, JSON-RPC 2.0).
* `lab6.0` — Лабораторна робота №6 (OpenTelemetry C++ SDK, OTel Collector, Jaeger, Prometheus, Grafana, JSON-логи).