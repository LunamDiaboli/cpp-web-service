# C++ Web Service — Expense Tracker REST API

Вебзастосунок на мові C++, розроблений у межах курсу *«Технології розроблення серверних компонентів»*:
* **Лабораторна робота №1:** Налаштування середовища, Docker Compose, Healthcheck API, керування залежностями (`vcpkg`) та GitHub Actions CI.
* **Лабораторна робота №2:** Проєктування базового RESTful API (`User`, `Category`, `Record`) зі збереженням даних в оперативній пам'яті (**In-Memory**) та тестування через **Bruno OpenCollection**.

---

## Стек технологій
* **Мова програмування:** `C++`
* **Веб-фреймворк:** `Crow`
* **Система збірки:** `CMake / Ninja`
* **Менеджер залежностей:** `vcpkg`
* **Контейнеризація:** `Docker, Docker Compose`
* **CI/CD:** `GitHub Actions`

---

## Системні ендпоінти (Healthcheck API — Лабораторна робота №1)
Сервіс прослуховує порт `8080` та надає два маршрути перевірки стану:

| Ендпоінт | HTTP Метод | Статус | Опис / JSON-структура |
| :--- | :---: | :---: | :--- |
| `/healthz/live` | `GET` | `200 OK` | **Liveness Probe** — перевірка виконання процесу застосунку |
| `/healthz/ready` | `GET` | `200 OK` | **Readiness Probe** — перевірка готовністі обробляти трафік |


Приклади JSON-відповідей:

* **GET `/healthz/live`**
  ```json
  {
    "status": "alive",
    "timestamp": "2026-10-14T15:00:00Z"
  }
  ```

  * **GET `/healthz/live`**
  ```json
  {
    "status": "ready",
    "database": "not_connected_yet",
    "timestamp": "2026-10-14T15:00:00Z"
  }
  ```

---

## RESTful-ендпоінти системи обліку витрат (Лабораторна робота №2)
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

## Інструкція локального запуску через Docker Compose

### Вимоги:
* Встановлений `Docker Desktop`.
* `git` для клонування репозиторію.

### Кроки запуску

1. Клонування репозиторію

```bash
git clone https://github.com/ваше-ім'я-користувача/cpp-web-service.git
cd cpp-web-service
```

2. Запустіть контейнер

```bash
docker compose up --build
```

3. Для перевірки роботи сервісу перейдіть за адресами

http://localhost:8080/healthz/live

http://localhost:8080/healthz/ready

4. Зупинити контейнери

```bash
docker compose down
```

## Тестування API за допомогою Bruno OpenCollection

У корені репозиторію в директорії `bruno_collection/` збережено готову колекцію запитів у відкритому форматі Bruno для перевірки всіх ендпоінтів.

### Як запустити колекцію:
1. Встановіть клієнт [Bruno](https://www.usebruno.com/).
2. Відкрийте Bruno, натисніть **Open Collection** та оберіть папку `bruno_collection/` у корені проєкту.
3. У правому верхньому куті вікна оберіть середовище **`Local`** (містить змінну `baseUrl = http://localhost:8080`).
4. Запустіть локальний сервер (через Docker Compose або Visual Studio) та виконайте запити з папок `Users`, `Categories`, `Records` і `Healthcheck`.