add_library(icq_server_core STATIC
    include/icq/server/client_connection.h
    include/icq/server/contact_service.h
    include/icq/server/dispatcher.h
    include/icq/server/file_service.h
    include/icq/server/message_service.h
    include/icq/server/presence_service.h
    include/icq/server/server.h
    include/icq/server/service_result.h
    include/icq/server/user_repository.h
    src/auth_service.cpp
    src/client_connection.cpp
    src/config.cpp
    src/contact_service.cpp
    src/database.cpp
    src/dispatcher.cpp
    src/file_service.cpp
    src/message_service.cpp
    src/password.cpp
    src/presence_service.cpp
    src/server.cpp
    src/session_manager.cpp
    src/user_repository.cpp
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
