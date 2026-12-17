cmake_minimum_required(VERSION 3.20)

project(AlpacaMultiSwitchHub VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(ALPACA_BUILD_NUMBER "0" CACHE STRING "Build number appended to the application version")
if(NOT DEFINED ALPACA_BUILD_VERSION OR ALPACA_BUILD_VERSION STREQUAL "")
    set(ALPACA_BUILD_VERSION "0.1.${ALPACA_BUILD_NUMBER}")
endif()

include(CTest)
include(FetchContent)

find_package(nlohmann_json 3.11 QUIET CONFIG)
if(NOT TARGET nlohmann_json::nlohmann_json)
    FetchContent_Declare(
        nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.11.3
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.18.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(httplib)

FetchContent_Declare(
    asio
    GIT_REPOSITORY https://github.com/chriskohlhoff/asio.git
    GIT_TAG asio-1-30-2
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(asio)
add_library(asio_standalone INTERFACE)
target_include_directories(asio_standalone SYSTEM INTERFACE "${asio_SOURCE_DIR}/asio/include")
target_compile_definitions(asio_standalone INTERFACE ASIO_STANDALONE)
if(WIN32)
    target_compile_definitions(asio_standalone INTERFACE _WIN32_WINNT=0x0A00)
endif()

add_library(alpaca_hub_core
    src/alpaca_switch_server.cpp
    src/configuration_server.cpp
    src/discovery.cpp
    src/discovery_responder.cpp
    src/profile_store.cpp
    src/remote_client.cpp
    src/switch_hub.cpp
)
target_include_directories(alpaca_hub_core PUBLIC include)
target_compile_definitions(alpaca_hub_core PUBLIC ALPACA_BUILD_VERSION="${ALPACA_BUILD_VERSION}")
target_link_libraries(alpaca_hub_core PUBLIC
    nlohmann_json::nlohmann_json
    httplib::httplib
    asio_standalone
)
target_compile_features(alpaca_hub_core PUBLIC cxx_std_20)
if(WIN32)
    target_link_libraries(alpaca_hub_core PUBLIC ws2_32 iphlpapi)
endif()

if(MSVC)
    target_compile_options(alpaca_hub_core PRIVATE /W4 /permissive-)
else()
    target_compile_options(alpaca_hub_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(AlpacaMultiSwitchHub src/main.cpp)
target_link_libraries(AlpacaMultiSwitchHub PRIVATE alpaca_hub_core)
if(WIN32)
    target_link_libraries(AlpacaMultiSwitchHub PRIVATE advapi32)
endif()
add_custom_target(alpaca_web_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/web"
        "$<TARGET_FILE_DIR:AlpacaMultiSwitchHub>/web"
    VERBATIM
)
add_dependencies(AlpacaMultiSwitchHub alpaca_web_assets)

if(BUILD_TESTING)
    add_executable(profile_store_tests tests/profile_store_tests.cpp)
    target_link_libraries(profile_store_tests PRIVATE alpaca_hub_core)
    add_test(NAME profile_store_tests COMMAND profile_store_tests)

    add_executable(remote_client_tests tests/remote_client_tests.cpp)
    target_link_libraries(remote_client_tests PRIVATE alpaca_hub_core)
    add_test(NAME remote_client_tests COMMAND remote_client_tests)

    add_executable(switch_hub_tests tests/switch_hub_tests.cpp)
    target_link_libraries(switch_hub_tests PRIVATE alpaca_hub_core)
    add_test(NAME switch_hub_tests COMMAND switch_hub_tests)
endif()