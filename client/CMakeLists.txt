add_library(icq_client_core STATIC
    include/icq/client/app_controller.h
    include/icq/client/chat_model.h
    include/icq/client/chat_window.h
    include/icq/client/client_link.h
    include/icq/client/contact_list_model.h
    include/icq/client/local_store.h
    include/icq/client/login_dialog.h
    include/icq/client/main_window.h
    include/icq/client/outbox.h
    include/icq/client/transfer_manager.h
    include/icq/client/types.h
    src/app_controller.cpp
    src/chat_model.cpp
    src/chat_window.cpp
    src/client_link.cpp
    src/contact_list_model.cpp
    src/local_store.cpp
    src/login_dialog.cpp
    src/main_window.cpp
    src/outbox.cpp
    src/transfer_manager.cpp
)

target_include_directories(icq_client_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(icq_client_core
    PUBLIC
        icq_common
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Qt6::Sql
        Qt6::Widgets
)

qt_add_executable(icq_client
    src/main.cpp
)

target_link_libraries(icq_client
    PRIVATE
        icq_client_core
)
