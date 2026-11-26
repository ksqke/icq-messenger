add_library(icq_server_core STATIC
    src/config.cpp
    src/database.cpp
    src/password.cpp
)

target_include_directories(icq_server_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(icq_server_core
    PUBLIC
        icq_common
        Qt6::Core
        Qt6::Network
        Qt6::Sql
)
