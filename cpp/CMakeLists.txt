cmake_minimum_required(VERSION 3.16)
project(minigw_cpp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(MINIGW_CPP_BUILD_TESTS "Register the Python integration test with CTest" ON)

# All artefacts land in build/bin so the CI and the integration test can find
# the binary and the plugin without guesswork.
set(MINIGW_OUT ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${MINIGW_OUT})
foreach(cfg IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${cfg} ${MINIGW_OUT})
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${cfg} ${MINIGW_OUT})
endforeach()
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${MINIGW_OUT})

add_executable(minigw
  src/main.cpp
  src/core.cpp
  src/server.cpp)
target_include_directories(minigw PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(MSVC)
  target_compile_options(minigw PRIVATE /W3)
else()
  target_compile_options(minigw PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
if(WIN32)
  target_compile_definitions(minigw PRIVATE _WIN32_WINNT=0x0601 WIN32_LEAN_AND_MEAN)
  target_link_libraries(minigw PRIVATE ws2_32)
elseif(APPLE)
  target_link_libraries(minigw PRIVATE dl)
else()
  target_link_libraries(minigw PRIVATE dl pthread)
endif()

add_library(header_plugin MODULE plugins/header_plugin.cpp)
target_include_directories(header_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
set_target_properties(header_plugin PROPERTIES PREFIX "" OUTPUT_NAME header_plugin)
if(MSVC)
  target_compile_options(header_plugin PRIVATE /W3)
else()
  target_compile_options(header_plugin PRIVATE -Wall -Wextra)
endif()

if(MINIGW_CPP_BUILD_TESTS)
  enable_testing()
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME integration
      COMMAND ${Python3_EXECUTABLE}
              ${CMAKE_CURRENT_SOURCE_DIR}/../tests/integration_test.py
              $<TARGET_FILE:minigw>
              ${CMAKE_CURRENT_SOURCE_DIR}/..
              $<TARGET_FILE_DIR:header_plugin>)
    set_tests_properties(integration PROPERTIES TIMEOUT 180)
  else()
    message(WARNING "python3 not found: integration test will not be registered")
  endif()
endif()
