cmake_minimum_required(VERSION 3.20)
project(user_service LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json REQUIRED)
find_package(CURL REQUIRED)
find_package(Protobuf REQUIRED)
find_package(opentelemetry-cpp CONFIG REQUIRED)

pkg_check_modules(PQXX REQUIRED IMPORTED_TARGET libpqxx)
pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)
pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET openssl)
pkg_check_modules(PROTOBUF REQUIRED IMPORTED_TARGET protobuf)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

find_program(PROTOC protoc REQUIRED)
find_program(GRPC_CPP_PLUGIN grpc_cpp_plugin REQUIRED)

set(PROTO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/proto")
set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GEN_DIR}")

set(PROTO_FILE "${PROTO_DIR}/auth.proto")
set(PROTO_SRCS "${GEN_DIR}/auth.pb.cc")
set(PROTO_HDRS "${GEN_DIR}/auth.pb.h")
set(GRPC_SRCS "${GEN_DIR}/auth.grpc.pb.cc")
set(GRPC_HDRS "${GEN_DIR}/auth.grpc.pb.h")

add_custom_command(
    OUTPUT "${PROTO_SRCS}" "${PROTO_HDRS}" "${GRPC_SRCS}" "${GRPC_HDRS}"
    COMMAND "${PROTOC}"
    ARGS --grpc_out="${GEN_DIR}"
         --cpp_out="${GEN_DIR}"
         -I "${PROTO_DIR}"
         --plugin=protoc-gen-grpc="${GRPC_CPP_PLUGIN}"
         "${PROTO_FILE}"
    DEPENDS "${PROTO_FILE}"
    COMMENT "Generating C++ Protobuf and gRPC files from auth.proto"
)

add_executable(user_service
    src/main.cpp
    ${PROTO_SRCS}
    ${GRPC_SRCS}
)

target_include_directories(user_service PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${GEN_DIR}"
    "/opt/Crow/include"
    "/opt/jwt-cpp/include"
)

target_compile_definitions(user_service PRIVATE
    JWT_DISABLE_PICOJSON
    ASIO_STANDALONE
)

target_link_libraries(user_service PRIVATE
    Threads::Threads
    nlohmann_json::nlohmann_json
    CURL::libcurl
    opentelemetry-cpp::trace
    opentelemetry-cpp::metrics
    opentelemetry-cpp::resources
    opentelemetry-cpp::otlp_http_exporter
    opentelemetry-cpp::otlp_http_metric_exporter
    PkgConfig::PQXX
    PkgConfig::SODIUM
    PkgConfig::OPENSSL
    PkgConfig::GRPC
    PkgConfig::PROTOBUF
)