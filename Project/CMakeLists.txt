cmake_minimum_required(VERSION 3.20)

project(agent_aware_storage
    VERSION 0.1.0
    DESCRIPTION "Agent-aware tiered storage engine prototype"
    LANGUAGES CXX
)

include(CTest)

option(AGENT_STORAGE_BUILD_TESTS "Build tests" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(agent_storage
    src/page.cpp
    src/storage_engine.cpp
    src/disk_manager.cpp
)

target_include_directories(agent_storage
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(MSVC)
    target_compile_options(agent_storage PRIVATE /W4 /permissive-)
else()
    target_compile_options(agent_storage PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(AGENT_STORAGE_BUILD_TESTS)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/063de7e9578f82b369302001269680b4b1553359.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(googletest)

    add_executable(agent_storage_smoke_test
        tests/smoke_test.cpp
    )

    target_link_libraries(agent_storage_smoke_test PRIVATE agent_storage GTest::gtest_main)

    add_test(
        NAME agent_storage_smoke_test
        COMMAND agent_storage_smoke_test
    )

    add_executable(agent_storage_page_test
        tests/page_test.cpp
    )
    target_link_libraries(agent_storage_page_test PRIVATE agent_storage GTest::gtest_main)
    add_test(NAME agent_storage_page_test COMMAND agent_storage_page_test)

    add_executable(agent_storage_buffer_pool_test
        tests/buffer_pool_test.cpp
    )
    target_link_libraries(agent_storage_buffer_pool_test PRIVATE agent_storage GTest::gtest_main)
    add_test(NAME agent_storage_buffer_pool_test COMMAND agent_storage_buffer_pool_test)
    add_executable(agent_storage_lru_eviction_test
        tests/lru_eviction_test.cpp
    )
    target_link_libraries(agent_storage_lru_eviction_test PRIVATE agent_storage GTest::gtest_main)
    add_test(NAME agent_storage_lru_eviction_test COMMAND agent_storage_lru_eviction_test)
endif()
