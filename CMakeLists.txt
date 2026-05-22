cmake_minimum_required(VERSION 3.10)

project(ShortUrlService
    VERSION 1.0.0
    DESCRIPTION "Short URL service modules based on C++ web server"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(short_url_core
    src/Base62.cpp
    src/SqlStore.cpp
    src/CacheStore.cpp
    src/ShortUrlService.cpp
)

target_include_directories(short_url_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

find_library(MYSQLCLIENT_LIBRARY mysqlclient)
if(NOT MYSQLCLIENT_LIBRARY)
    message(FATAL_ERROR "mysqlclient library not found. Please install libmysqlclient-dev/default-libmysqlclient-dev.")
endif()

find_library(HIREDIS_LIBRARY hiredis)
if(NOT HIREDIS_LIBRARY)
    message(FATAL_ERROR "hiredis library not found. Please install libhiredis-dev.")
endif()

find_package(Threads REQUIRED)

target_link_libraries(short_url_core
    PUBLIC
        ${MYSQLCLIENT_LIBRARY}
        ${HIREDIS_LIBRARY}
        Threads::Threads
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(short_url_core PRIVATE -Wall -Wextra -Wpedantic)
endif()