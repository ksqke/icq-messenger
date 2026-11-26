add_library(icq_common STATIC
    src/errors.cpp
    src/protocol.cpp
)

target_include_directories(icq_common
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(icq_common
    PUBLIC
        Qt6::Core
)

target_compile_features(icq_common PUBLIC cxx_std_17)
