include(FetchContent)

FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.7.1
)
FetchContent_MakeAvailable(Catch2)

add_executable(sim_tests
    test_types_rng.cpp
    test_events.cpp
    test_order_book.cpp
    test_portfolio.cpp
    test_risk.cpp
    test_engine.cpp
    test_strategies_report.cpp
    test_spsc.cpp
)
target_link_libraries(sim_tests PRIVATE simcore Catch2::Catch2WithMain)

include(CTest)
include(Catch)
catch_discover_tests(sim_tests)
