cmake_minimum_required(VERSION 3.25)
project(alexandria_shared_memory VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(MONGOC_ROOT "$ENV{MONGOC_ROOT}" CACHE PATH "mongo-c-driver install prefix")
if(NOT MONGOC_ROOT AND WIN32)
    set(MONGOC_ROOT "C:/Tools/mongo-c-driver")
endif()

set(CMAKE_MAP_IMPORTED_CONFIG_RELEASE RelWithDebInfo Release)
set(CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO RelWithDebInfo Release)
set(CMAKE_MAP_IMPORTED_CONFIG_MINSIZEREL RelWithDebInfo MinSizeRel Release)
set(CMAKE_MAP_IMPORTED_CONFIG_DEBUG RelWithDebInfo Release Debug)
if(MONGOC_ROOT)
    list(APPEND CMAKE_PREFIX_PATH "${MONGOC_ROOT}")
endif()
find_package(mongoc-1.0 CONFIG QUIET)

add_library(cpp_memory_store_core
    src/json.cpp
    src/protocol.cpp
    src/shelf.cpp
    src/state_machine.cpp
    src/store.cpp
    src/evidence.cpp
    src/embedding.cpp
    src/rag_snapshot.cpp
)
target_include_directories(cpp_memory_store_core
    PUBLIC include include/alexandria
    PRIVATE src
)
target_include_directories(cpp_memory_store_core SYSTEM PUBLIC third_party)
target_compile_definitions(cpp_memory_store_core
    PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
    target_compile_options(cpp_memory_store_core PRIVATE /W4 /WX /permissive- /EHsc)
else()
    target_compile_options(cpp_memory_store_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
if(WIN32)
    target_link_libraries(cpp_memory_store_core PUBLIC winhttp bcrypt Normaliz)
endif()

if(mongoc-1.0_FOUND)
    target_sources(cpp_memory_store_core PRIVATE src/projector.cpp)
    target_compile_definitions(cpp_memory_store_core PRIVATE GODBRAIN_HAVE_MONGOC)
    if(TARGET mongo::mongoc_static)
        target_link_libraries(cpp_memory_store_core PUBLIC mongo::mongoc_static)
    else()
        target_link_libraries(cpp_memory_store_core PUBLIC mongo::mongoc_shared)
    endif()
    if(WIN32)
        target_link_libraries(cpp_memory_store_core PUBLIC rpcrt4)
    endif()
    message(STATUS "Alexandria: mongoc-1.0 found (full MongoDB + HTTP server targets enabled)")
else()
    message(STATUS "Alexandria: mongoc-1.0 not found (offline protocol + server-logic build). On Windows run scripts/Fetch-MongoCDriver.ps1")
endif()

add_executable(rag-eval src/rag_eval_main.cpp)
target_link_libraries(rag-eval PRIVATE cpp_memory_store_core)
target_compile_definitions(rag-eval PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(rag-eval PRIVATE /W4 /WX /permissive- /EHsc)
endif()

add_executable(memory-store src/main.cpp)
target_link_libraries(memory-store PRIVATE cpp_memory_store_core)
if(MSVC)
    target_compile_options(memory-store PRIVATE /W4 /WX /permissive- /EHsc)
endif()

if(mongoc-1.0_FOUND)
    add_executable(rag-rebuild src/rag_rebuild_main.cpp)
    target_link_libraries(rag-rebuild PRIVATE cpp_memory_store_core)
    target_include_directories(rag-rebuild PRIVATE src)
    target_compile_definitions(rag-rebuild PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(rag-rebuild PRIVATE /W4 /WX /permissive- /EHsc)
    endif()

    add_executable(rag-service
        src/rag_service_main.cpp
        src/http_loopback.cpp
        src/rag_engine.cpp
    )
    target_link_libraries(rag-service PRIVATE cpp_memory_store_core)
    target_include_directories(rag-service PRIVATE src)
    target_compile_definitions(rag-service PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    if(WIN32)
        target_link_libraries(rag-service PRIVATE ws2_32)
    endif()
    if(MSVC)
        target_compile_options(rag-service PRIVATE /W4 /WX /permissive- /EHsc)
    endif()

    add_executable(alexandria-server
        src/alexandria_server_main.cpp
        src/rag_engine.cpp
    )
    target_link_libraries(alexandria-server PRIVATE cpp_memory_store_core)
    target_include_directories(alexandria-server PRIVATE src)
    target_compile_definitions(alexandria-server PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    if(WIN32)
        target_link_libraries(alexandria-server PRIVATE ws2_32)
    else()
        find_package(Threads REQUIRED)
        target_link_libraries(alexandria-server PRIVATE Threads::Threads)
    endif()
    if(MSVC)
        target_compile_options(alexandria-server PRIVATE /W4 /WX /permissive- /EHsc)
    else()
        target_compile_options(alexandria-server PRIVATE -Wall -Wextra -Werror)
    endif()
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(cpp_shelf_tests tests/shelf_tests.cpp)
    target_link_libraries(cpp_shelf_tests PRIVATE cpp_memory_store_core)
    target_compile_definitions(cpp_shelf_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    if(mongoc-1.0_FOUND)
        target_compile_definitions(cpp_shelf_tests PRIVATE GODBRAIN_HAVE_MONGOC)
    endif()
    if(MSVC)
        target_compile_options(cpp_shelf_tests PRIVATE /W4 /WX /permissive- /EHsc)
    endif()
    add_test(NAME cpp_working_shelves COMMAND cpp_shelf_tests)

    add_executable(cpp_evidence_policy_tests tests/evidence_policy_tests.cpp)
    target_link_libraries(cpp_evidence_policy_tests PRIVATE cpp_memory_store_core)
    if(MSVC)
        target_compile_options(cpp_evidence_policy_tests PRIVATE /W4 /WX /permissive- /EHsc)
    endif()
    add_test(NAME cpp_evidence_policy COMMAND cpp_evidence_policy_tests)

    add_executable(cpp_memory_store_tests tests/tests.cpp)
    target_link_libraries(cpp_memory_store_tests PRIVATE cpp_memory_store_core)
    if(MSVC)
        target_compile_options(cpp_memory_store_tests PRIVATE /W4 /WX /permissive- /EHsc)
    endif()
    file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/identity_parity.txt" IDENTITY_FIXTURE)
    target_compile_definitions(cpp_memory_store_tests PRIVATE "GODBRAIN_IDENTITY_FIXTURE=\"${IDENTITY_FIXTURE}\"")
    if(mongoc-1.0_FOUND)
        add_executable(cpp_skill_lookup_tests tests/skills_tests.cpp src/rag_engine.cpp)
        target_link_libraries(cpp_skill_lookup_tests PRIVATE cpp_memory_store_core)
        target_include_directories(cpp_skill_lookup_tests PRIVATE src)
        target_compile_definitions(cpp_skill_lookup_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
        file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/skill_lookup_parity.json" SKILL_FIXTURE)
        target_compile_definitions(cpp_skill_lookup_tests PRIVATE "GODBRAIN_SKILL_FIXTURE=\"${SKILL_FIXTURE}\"")
        if(MSVC)
            target_compile_options(cpp_skill_lookup_tests PRIVATE /W4 /WX /permissive- /EHsc)
        endif()
        add_test(NAME cpp_skill_lookup COMMAND cpp_skill_lookup_tests)
        set_tests_properties(cpp_skill_lookup PROPERTIES SKIP_RETURN_CODE 77)

        target_sources(cpp_memory_store_tests PRIVATE src/rag_engine.cpp)
        target_include_directories(cpp_memory_store_tests PRIVATE src)
        target_compile_definitions(cpp_memory_store_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME cpp_memory_store_protocol COMMAND cpp_memory_store_tests)

    add_executable(alexandria_server_tests tests/alexandria_server_tests.cpp)
    target_link_libraries(alexandria_server_tests PRIVATE cpp_memory_store_core)
    target_include_directories(alexandria_server_tests PRIVATE src)
    target_compile_definitions(alexandria_server_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/workspace" WORKSPACE_DIR)
    target_compile_definitions(alexandria_server_tests PRIVATE "ALEXANDRIA_WORKSPACE_DIR=\"${WORKSPACE_DIR}\"")
    if(MSVC)
        target_compile_options(alexandria_server_tests PRIVATE /W4 /WX /permissive- /EHsc)
    else()
        target_compile_options(alexandria_server_tests PRIVATE -Wall -Wextra -Werror)
    endif()
    add_test(NAME alexandria_server_unit COMMAND alexandria_server_tests)

    add_test(NAME cpp_rag_eval_self COMMAND rag-eval --self-test)
    add_test(
        NAME cpp_rag_eval_offline
        COMMAND rag-eval -corpus "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/hybrid_eval_corpus.json"
    )
endif()
