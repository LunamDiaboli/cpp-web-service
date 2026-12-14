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
    libsodium-dev \
    nlohmann-json3-dev \
    libssl-dev \
    libasio-dev \
    libcurl4-openssl-dev \
    && rm -rf /var/lib/apt/lists/*

RUN git clone --depth 1 --branch v1.2.0 https://github.com/CrowCpp/Crow.git /opt/Crow \
 && git clone --depth 1 --branch v0.7.0 https://github.com/Thalhammer/jwt-cpp.git /opt/jwt-cpp

RUN git clone --depth 1 --branch v1.17.0 --recurse-submodules --shallow-submodules \
    https://github.com/open-telemetry/opentelemetry-cpp.git /opt/opentelemetry-cpp \
 && cmake -S /opt/opentelemetry-cpp -B /opt/opentelemetry-cpp/build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_STANDARD=20 \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DBUILD_TESTING=OFF \
    -DWITH_EXAMPLES=OFF \
    -DWITH_BENCHMARK=OFF \
    -DWITH_OTLP_HTTP=ON \
    -DWITH_OTLP_HTTP_COMPRESSION=OFF \
    -DWITH_OTLP_GRPC=OFF \
    -DOPENTELEMETRY_INSTALL=ON \
 && cmake --build /opt/opentelemetry-cpp/build --parallel \
 && cmake --install /opt/opentelemetry-cpp/build \
 && rm -rf /opt/opentelemetry-cpp

WORKDIR /app
COPY proto /app/proto
COPY services/user-service/CMakeLists.txt /app/CMakeLists.txt
COPY services/user-service/src /app/src
COPY services/user-service/migrations /app/migrations

RUN cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
 && cmake --build build --parallel

FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    curl \
    libgrpc++-dev \
    libpqxx-dev \
    libsodium-dev \
    && rm -rf /var/lib/apt/lists/*

COPY --from=builder /usr/local/lib/ /usr/local/lib/
RUN ldconfig

WORKDIR /app
COPY --from=builder /app/build/user_service /app/user_service
COPY --from=builder /app/migrations /app/migrations

EXPOSE 8081 50051

CMD ["./user_service"]