cmake_minimum_required(VERSION 3.16)

project(mini_api_gateway VERSION 1.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

option(MINIGW_WITH_TLS "Build with OpenSSL TLS support" OFF)
option(MINIGW_BUILD_TESTS "Build unit and integration tests" ON)
option(MINIGW_BUILD_PLUGINS "Build the example plugins" ON)
option(MINIGW_BUILD_BENCH "Build the load generator" ON)
option(MINIGW_ENABLE_ASAN "Enable address/undefined sanitizers" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# Keep every artefact in one directory so tests and plugins can find each other.
foreach(cfg "" _DEBUG _RELEASE _RELWITHDEBINFO _MINSIZEREL)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY${cfg} ${CMAKE_BINARY_DIR}/bin)
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY${cfg} ${CMAKE_BINARY_DIR}/bin)
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY${cfg} ${CMAKE_BINARY_DIR}/lib)
endforeach()

set(CORE_SOURCES
    src/core/arena.c
    src/core/common.c
    src/core/json.c
    src/core/static.c
    src/core/filters.c
    src/core/server.c
    src/core/admin.c
    src/core/gateway.c
    src/network/platform.c
    src/network/net.c
    src/network/conn.c
    src/http/http.c
    src/router/router.c
    src/upstream/upstream.c
    src/proxy/proxy.c
    src/loadbalance/lb.c
    src/connection_pool/pool.c
    src/ratelimit/ratelimit.c
    src/circuitbreaker/breaker.c
    src/auth/crypto.c
    src/auth/jwt.c
    src/acl/acl.c
    src/plugin/plugin.c
    src/healthcheck/health.c
    src/discovery/etcd.c
    src/config/ini.c
    src/config/config.c
    src/metrics/metrics.c
    src/tracing/tracing.c
    src/logging/log.c)

add_library(minigw_core SHARED ${CORE_SOURCES})
set_target_properties(minigw_core PROPERTIES OUTPUT_NAME minigw C_VISIBILITY_PRESET default)
target_include_directories(minigw_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/internal ${CMAKE_CURRENT_SOURCE_DIR}/src)

find_package(Threads REQUIRED)
target_link_libraries(minigw_core PRIVATE Threads::Threads)

if(WIN32)
  target_link_libraries(minigw_core PRIVATE ws2_32 mswsock)
  target_compile_definitions(minigw_core PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  # Plugins link against the import library, so every public symbol the ABI
  # exposes has to end up in minigw.dll's export table.
  set_target_properties(minigw_core PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()

if(MINIGW_WITH_TLS)
  find_package(OpenSSL REQUIRED)
  target_link_libraries(minigw_core PUBLIC OpenSSL::SSL OpenSSL::Crypto)
  target_compile_definitions(minigw_core PUBLIC GW_WITH_TLS=1)
endif()

if(MSVC)
  target_compile_options(minigw_core PRIVATE /W4)
else()
  target_compile_options(minigw_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(MINIGW_ENABLE_ASAN AND NOT MSVC)
  target_compile_options(minigw_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(minigw_core PRIVATE -fsanitize=address,undefined)
endif()

add_executable(minigw src/main.c)
set_target_properties(minigw PROPERTIES OUTPUT_NAME minigw)
target_link_libraries(minigw PRIVATE minigw_core)
target_include_directories(minigw PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/internal ${CMAKE_CURRENT_SOURCE_DIR}/src)

install(TARGETS minigw minigw_core RUNTIME DESTINATION bin LIBRARY DESTINATION lib)
install(DIRECTORY conf/ DESTINATION etc/minigw)

if(MINIGW_BUILD_PLUGINS)
  add_library(header_plugin MODULE plugins/header_plugin.c)
  add_library(maintenance_plugin MODULE plugins/maintenance_plugin.c)
  foreach(plugin header_plugin maintenance_plugin)
    target_link_libraries(${plugin} PRIVATE minigw_core)
    set_target_properties(${plugin} PROPERTIES PREFIX "" OUTPUT_NAME ${plugin})
    if(MSVC)
      target_compile_options(${plugin} PRIVATE /W4)
    else()
      target_compile_options(${plugin} PRIVATE -Wall -Wextra)
    endif()
  endforeach()
endif()

if(MINIGW_BUILD_BENCH)
  add_executable(minigw-bench bench/bench.c)
  target_link_libraries(minigw-bench PRIVATE minigw_core)
  target_include_directories(minigw-bench PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/internal ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()

if(MINIGW_BUILD_TESTS)
  enable_testing()
  set(TEST_TARGETS test_http test_router test_lb test_ratelimit test_breaker test_crypto
                   test_jwt test_config test_json test_misc)
  foreach(t ${TEST_TARGETS})
    add_executable(${t} tests/${t}.c)
    target_link_libraries(${t} PRIVATE minigw_core)
    target_include_directories(${t} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/internal
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(MINIGW_ENABLE_ASAN AND NOT MSVC)
      target_compile_options(${t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
      target_link_options(${t} PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME ${t} COMMAND ${t})
  endforeach()

  add_test(NAME config_check
           COMMAND $<TARGET_FILE:minigw> -t -c ${CMAKE_CURRENT_SOURCE_DIR}/conf/gateway.conf)

  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_FOUND AND MINIGW_BUILD_PLUGINS)
    add_test(NAME integration
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration_test.py
                     $<TARGET_FILE:minigw> ${CMAKE_CURRENT_SOURCE_DIR}
                     $<TARGET_FILE_DIR:header_plugin>)
    set_tests_properties(integration PROPERTIES TIMEOUT 180)
  endif()
endif()
