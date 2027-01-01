add_library(core_lib
    system_state.c
    data_layer.c
    comm_init.c
    flash_backend_stub.c
    flash_backend.c
    mpu_init.c
    boot_info.c
    boot_meta.c
    boot_log.c
    fw_upload.c
    key_store.c
    key_store_backend_host.c
    key_store_backend_pico.c
    ../protocols/uart_rx_demux.c
    secure_link.c
    ota_verify.c
    ota_sha256.c
    ota_key.c
    ota_policy.c
)

target_include_directories(core_lib PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../config)

if(PICO_BUILD)
    target_link_libraries(core_lib PUBLIC FreeRTOS-Kernel csp pico_stdlib hardware_flash lib_lib micro_ecc)
else()
    target_sources(core_lib PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../control/quaternion.c)
    target_link_libraries(core_lib PUBLIC csp m lib_lib micro_ecc)
endif()
