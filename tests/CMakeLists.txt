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
