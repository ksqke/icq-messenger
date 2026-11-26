add_library(icq_server_core STATIC
    include/icq/server/client_connection.h
    include/icq/server/dispatcher.h
    include/icq/server/server.h
    src/auth_service.cpp
    src/client_connection.cpp
    src/config.cpp
    src/database.cpp
    src/dispatcher.cpp
    src/password.cpp
    src/server.cpp
    src/session_manager.cpp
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

qt_add_executable(icq_server
    src/main.cpp
)

target_link_libraries(icq_server
    PRIVATE
        icq_server_core
)
