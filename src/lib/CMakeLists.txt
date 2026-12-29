add_library(lib_lib
    crc32.c
    sl1_crypto.c
)

target_include_directories(lib_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include
)
