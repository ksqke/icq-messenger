qt_add_executable(tst_protocol_codec
    tst_protocol_codec.cpp
)

target_link_libraries(tst_protocol_codec
    PRIVATE
        icq_common
        Qt6::Test
)

add_test(NAME tst_protocol_codec COMMAND tst_protocol_codec)

qt_add_executable(tst_password
    tst_password.cpp
)

target_link_libraries(tst_password
    PRIVATE
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_password COMMAND tst_password)

qt_add_executable(tst_database
    tst_database.cpp
)

target_link_libraries(tst_database
    PRIVATE
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_database COMMAND tst_database)

qt_add_executable(tst_auth_service
    tst_auth_service.cpp
)

target_link_libraries(tst_auth_service
    PRIVATE
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_auth_service COMMAND tst_auth_service)

qt_add_executable(tst_contacts
    tst_contacts.cpp
)

target_link_libraries(tst_contacts
    PRIVATE
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_contacts COMMAND tst_contacts)

qt_add_executable(tst_messages
    tst_messages.cpp
)

target_link_libraries(tst_messages
    PRIVATE
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_messages COMMAND tst_messages)

qt_add_executable(tst_files
    tst_files.cpp
)

target_link_libraries(tst_files
    PRIVATE
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_files COMMAND tst_files)

qt_add_executable(tst_transfer_manager
    tst_transfer_manager.cpp
)

target_link_libraries(tst_transfer_manager
    PRIVATE
        icq_client_core
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_transfer_manager COMMAND tst_transfer_manager)
set_tests_properties(tst_transfer_manager PROPERTIES TIMEOUT 60
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(tst_local_store
    tst_local_store.cpp
)

target_link_libraries(tst_local_store
    PRIVATE
        icq_client_core
        Qt6::Test
)

add_test(NAME tst_local_store COMMAND tst_local_store)

qt_add_executable(tst_outbox
    tst_outbox.cpp
)

target_link_libraries(tst_outbox
    PRIVATE
        icq_client_core
        Qt6::Test
)

add_test(NAME tst_outbox COMMAND tst_outbox)

qt_add_executable(tst_client_link
    tst_client_link.cpp
)

target_link_libraries(tst_client_link
    PRIVATE
        icq_client_core
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_client_link COMMAND tst_client_link)
set_tests_properties(tst_client_link PROPERTIES TIMEOUT 30
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(tst_chat_layout
    tst_chat_layout.cpp
)

target_link_libraries(tst_chat_layout
    PRIVATE
        icq_client_core
        Qt6::Test
)

add_test(NAME tst_chat_layout COMMAND tst_chat_layout)
set_tests_properties(tst_chat_layout PROPERTIES TIMEOUT 30
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(tst_client_gui
    tst_client_gui.cpp
)

target_link_libraries(tst_client_gui
    PRIVATE
        icq_client_core
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_client_gui COMMAND tst_client_gui)
set_tests_properties(tst_client_gui PROPERTIES TIMEOUT 60
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(tst_server_integration
    tst_server_integration.cpp
)

target_link_libraries(tst_server_integration
    PRIVATE
        icq_server_core
        Qt6::Test
)

add_test(NAME tst_server_integration COMMAND tst_server_integration)
set_tests_properties(tst_server_integration PROPERTIES TIMEOUT 30)
