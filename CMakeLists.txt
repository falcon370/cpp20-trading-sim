cmake_minimum_required(VERSION 3.20)
project(sim VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(SIM_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(SIM_BUILD_TESTS "Build Catch2 unit tests" ON)

add_library(simcore
    src/types.cpp
    src/events.cpp
    src/order_book.cpp
    src/portfolio.cpp
    src/risk.cpp
    src/report.cpp
)
target_include_directories(simcore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(MSVC)
    target_compile_options(simcore PUBLIC /W4 /permissive-)
else()
    target_compile_options(simcore PUBLIC -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

if(SIM_SANITIZE)
    if(MSVC)
        target_compile_options(simcore PUBLIC /fsanitize=address)
    else()
        target_compile_options(simcore PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(simcore PUBLIC -fsanitize=address,undefined)
    endif()
endif()

add_executable(replay apps/replay.cpp)
target_link_libraries(replay PRIVATE simcore)

add_executable(gen_data apps/gen_data.cpp)
target_link_libraries(gen_data PRIVATE simcore)

add_executable(bench_engine bench/bench_engine.cpp)
target_link_libraries(bench_engine PRIVATE simcore)

if(SIM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
