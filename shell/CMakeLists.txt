cmake_minimum_required(VERSION 3.16)
project(helper C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_COMMON ON CACHE BOOL "" FORCE)
foreach (part TESTS TOOLS EXAMPLES SERVER APP UI)
    set(LLAMA_BUILD_${part} OFF CACHE BOOL "" FORCE)
endforeach()
set(LLAMA_OPENSSL OFF CACHE BOOL "" FORCE)
set(LLAMA_SUBPROCESS OFF CACHE BOOL "" FORCE)
if (APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
    set(GGML_METAL OFF CACHE BOOL "")
endif()
add_subdirectory(../vendor/llama.cpp llama EXCLUDE_FROM_ALL)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(YYJSON_FLAGS YYJSON_DISABLE_FILE=1 YYJSON_DISABLE_INCR_READER=1 YYJSON_DISABLE_UTILS=1
                 YYJSON_DISABLE_NON_STANDARD=1)

add_library(helpercore STATIC
    ${ROOT}/src/arena.c ${ROOT}/src/plan.c ${ROOT}/src/registry.c ${ROOT}/src/reclaim.c ${ROOT}/src/update.c ${ROOT}/src/codec.c ${ROOT}/src/abi.c
    ${ROOT}/vendor/yyjson/yyjson.c)
target_include_directories(helpercore PUBLIC ${ROOT}/include PRIVATE ${ROOT}/src)
target_include_directories(helpercore SYSTEM PUBLIC ${ROOT}/vendor/yyjson)
target_compile_definitions(helpercore PUBLIC ${YYJSON_FLAGS})

if(WIN32)
    set(PLATFORM_SRC ${ROOT}/shell/platform_windows.c)
else()
    set(PLATFORM_SRC ${ROOT}/shell/platform_posix.c)
endif()
add_executable(helper ${ROOT}/shell/cli.c ${ROOT}/shell/chat_mode.c ${ROOT}/shell/commands.c ${ROOT}/shell/messages.c
    ${ROOT}/shell/screen.c ${ROOT}/shell/settings.c ${ROOT}/shell/markup.c ${ROOT}/shell/tools.c ${ROOT}/shell/store.c ${ROOT}/shell/editor.c
               ${PLATFORM_SRC} ${ROOT}/shell/model.cpp)
target_compile_definitions(helper PRIVATE HELPER_CHAT)
target_include_directories(helper PRIVATE ${ROOT}/shell)

add_library(sqlite STATIC ${ROOT}/vendor/sqlite/sqlite3.c)
target_include_directories(sqlite SYSTEM PUBLIC ${ROOT}/vendor/sqlite)
target_compile_definitions(sqlite PRIVATE SQLITE_ENABLE_FTS5 SQLITE_THREADSAFE=0 SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_DQS=0 SQLITE_OMIT_DEPRECATED SQLITE_OMIT_SHARED_CACHE)
find_package(Threads REQUIRED)
target_link_libraries(helper PRIVATE helpercore llama-common sqlite Threads::Threads)
