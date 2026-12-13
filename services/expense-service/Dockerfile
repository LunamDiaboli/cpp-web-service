FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ninja-build \
    pkg-config \
    git \
    ca-certificates \
    libgrpc++-dev \
    protobuf-compiler \
    protobuf-compiler-grpc \
    libprotobuf-dev \
    libpqxx-dev \
    nlohmann-json3-dev \
    libasio-dev \
    && rm -rf /var/lib/apt/lists/*

RUN git clone --depth 1 --branch v1.2.0 https://github.com/CrowCpp/Crow.git /opt/Crow

WORKDIR /app
COPY proto /app/proto
COPY services/expense-service/CMakeLists.txt /app/CMakeLists.txt
COPY services/expense-service/src /app/src
COPY services/expense-service/migrations /app/migrations

RUN cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
 && cmake --build build --parallel

FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    curl \
    libgrpc++-dev \
    libpqxx-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /app/build/expense_service /app/expense_service
COPY --from=builder /app/migrations /app/migrations

EXPOSE 8082

CMD ["./expense_service"]