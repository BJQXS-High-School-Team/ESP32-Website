set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/Kconfig.projbuild")
idf_component_register(
    SRCS
        "coproc_main.c"
        "sdio_link.c"
        "net_sta.c"
        "uplink_netif.c"
        "wiretest.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        esp_wifi
        esp_netif
        esp_event
        esp_timer
        nvs_flash
        esp_driver_sdio
        esp_driver_gpio
        lwip
)

# Wire codec, compiled from the shared top-level protocol/ directory so that the
# exact same source also goes into the S3 firmware and into the host tests.
set(PROTO_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../protocol")
target_sources(${COMPONENT_LIB} PRIVATE "${PROTO_DIR}/proto_codec.c" "${PROTO_DIR}/proto_data.c" "${PROTO_DIR}/sdio_transport.c")
target_include_directories(${COMPONENT_LIB} PUBLIC "${PROTO_DIR}")
