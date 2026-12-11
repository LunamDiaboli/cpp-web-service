# CMakeList.txt : CMake project for cpp-web-service, include source and define
# project specific logic here.
#
cmake_minimum_required (VERSION 3.10)

# Enable Hot Reload for MSVC compilers if supported.
if (POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:EditAndContinue>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

project ("cpp-web-service")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Crow CONFIG REQUIRED)
find_package(libpqxx CONFIG REQUIRED)
find_package(unofficial-sodium CONFIG REQUIRED)
find_package(jwt-cpp CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# Add source to this project's executable.
add_executable (cpp-web-service "src/main.cpp" )

target_link_libraries(cpp-web-service PRIVATE 
    Crow::Crow
    libpqxx::pqxx
    unofficial-sodium::sodium
    jwt-cpp::jwt-cpp
    nlohmann_json::nlohmann_json
)

if (CMAKE_VERSION VERSION_GREATER 3.12)
  set_property(TARGET cpp-web-service PROPERTY CXX_STANDARD 20)
endif()

if(MSVC)
    target_compile_definitions(cpp-web-service PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# TODO: Add tests and install targets if needed.
