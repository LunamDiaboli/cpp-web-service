# Stage 1: Builder
FROM ubuntu:24.04 AS builder

# Вимикання інтерактивних запитів під час встановлення пакетів
ENV DEBIAN_FRONTEND=noninteractive

# Встановлення необхідних утиліт для збірки C++ проєкту
RUN apt-get update && apt-get install -y --no-install-recommends -o Acquire::Retries=5 \
    ca-certificates \
    build-essential \
    cmake \
    ninja-build \
    git \
    curl \
    zip \
    unzip \
    tar \
    pkg-config \
    perl \
    python3 \
    linux-libc-dev \
    bison \
    flex \
    autoconf \
    autoconf-archive \
    automake \
    libtool \
    && rm -rf /var/lib/apt/lists/*

# Встановлення менеджеру залежностей vcpkg
WORKDIR /opt/vcpkg
RUN git clone https://github.com/microsoft/vcpkg.git . \
    && ./bootstrap-vcpkg.sh -disableMetrics

# Перехід в робочу директорію проєкту
WORKDIR /app

# Копіювання конфігурації vcpkg
COPY vcpkg.json vcpkg-configuration.json ./
RUN /opt/vcpkg/vcpkg install --triplet x64-linux

# Копіювання вихідного коду та збірка проєкту
COPY CMakeLists.txt .
COPY src ./src

# Конфігурування та збирання проєкту у режимі Release через Ninja
RUN cmake -B build -S . \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=/opt/vcpkg/scripts/buildsystems/vcpkg.cmake \
    -G Ninja \
    && cmake --build build --config Release

# Stage 2: Runner
FROM ubuntu:24.04 AS runner

# Встановлення стандартних бібліотек С++й
RUN apt-get update && apt-get install -y --no-install-recommends -o Acquire::Retries=5 \
    libstdc++6 \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

# Копіювання з stage 1 виключно скомпільований виконуваний файл
COPY --from=builder /app/build/cpp-web-service .
# Копіювання папки migrations, щоб SQL-міграції автоматично застосовувалися при запуску контейнера
COPY migrations ./migrations

# Відкривання порту 8080
EXPOSE 8080

# Точка входу для запуску сервісу
ENTRYPOINT ["./cpp-web-service"]
