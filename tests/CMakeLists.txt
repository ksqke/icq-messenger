qt_add_executable(tst_protocol_codec
    tst_protocol_codec.cpp
)

target_link_libraries(tst_protocol_codec
    PRIVATE
        icq_common
        Qt6::Test
)

add_test(NAME tst_protocol_codec COMMAND tst_protocol_codec)
