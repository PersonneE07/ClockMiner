set(reqs esp_lcd esp_lcd_gc9a01 esp_driver_gpio esp_driver_ledc esp_driver_spi esp_driver_i2c
         esp_driver_i2s esp_adc nvs_flash esp_wifi esp_netif esp_event esp_http_server
         esp_http_client esp-tls mbedtls json esp_timer lwip esp_hw_support esp_security app_update esp_app_format)
if(DEFINED ENV{MINEUR_QEMU})
    list(APPEND reqs esp_eth)
endif()
idf_component_register(
    SRCS "main.c" "stats.c" "clockcal.c" "blockclock.c" "sha_hw_s3.S" "board.c" "gfx.c" "fonts.c" "ui.c" "sha256_sw.c" "stratum_job.c"
         "mining.c" "stratum.c" "settings.c" "netsvc.c" "gesture.c" "qrcodegen.c"
    INCLUDE_DIRS "."
    REQUIRES ${reqs})
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-format-truncation)
# the software hashing loop of the second core
set_source_files_properties(sha256_sw.c PROPERTIES COMPILE_OPTIONS "-O3;-funroll-loops")
if(DEFINED ENV{MINEUR_QEMU})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MINEUR_QEMU=1)
endif()
# settings page: www/index.html, gzip-compressed at build time and embedded
set(page_gz ${CMAKE_CURRENT_BINARY_DIR}/index.html.gz)
add_custom_command(OUTPUT ${page_gz}
    COMMAND gzip -9 -n -c ${CMAKE_CURRENT_SOURCE_DIR}/www/index.html > ${page_gz}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/www/index.html
    VERBATIM)
add_custom_target(page_gz DEPENDS ${page_gz})
add_dependencies(${COMPONENT_LIB} page_gz)
target_add_binary_data(${COMPONENT_LIB} ${page_gz} BINARY)
