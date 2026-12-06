# ESP-IDF component description for the napt env (framework = arduino, espidf).
#
# The Arduino-as-a-component builder generates this file on its own, but the
# generated version only globs src/ and knows nothing about the shared wire codec
# in protocol/. Overriding it here is how protocol/proto_codec.c and
# protocol/c5link_core.c get compiled into the same image the Arduino code links
# against: one copy of the codec, byte-identical with the C5 and with the PC
# tests, instead of a second hand-written implementation drifting apart.
#
# Keep the glob: the esa builder relies on every source under src/ being part of
# the component, and a file added to src/ must not need a build-system edit.

FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)

# protocol/*.c are NOT listed here: PlatformIO's ESP-IDF builder honours
# build_src_filter for this env too, queues those sources itself, and ninja refuses
# the same target being produced by two actions. That filter is
# `+<*> +<../protocol/>` for this env in platformio.ini.
#
# The ESSL SDIO host backend is the opposite case. ESP-IDF 4.4.7's
# esp_serial_slave_link component is built with `#if SOC_SDIO_SLAVE_SUPPORTED`
# around the whole of essl_sdio.c, and an ESP32-S3 defines only
# SOC_SDMMC_HOST_SUPPORTED — so that component links without the SDIO backend and
# essl_sdio_init_dev/send/get do not exist. The ESP32-S3 is a *host*, so waiting
# for that macro would wait forever.
#
# The choice here: compile all three vendored files, and let the IDF component be
# unused. Its essl.c defines the same essl_* symbols, but an archive member is only
# pulled in when it resolves an undefined symbol, and nothing here is left
# undefined, so the IDF copy stays out of the image. Compiling only the two backend
# files was tried first and failed: the generic wrapper lives in essl.c, and the
# IDF archive was not actually supplying it at link time.
set(ESSL_DIR ${CMAKE_SOURCE_DIR}/vendor/essl)
set(ESSL_BACKEND ${ESSL_DIR}/essl.c
                 ${ESSL_DIR}/essl_sdio.c
                 ${ESSL_DIR}/essl_sdio_defs.c)

set(PROTOCOL_DIR ${CMAKE_SOURCE_DIR}/protocol)

# A flat list, one entry per file. `${ESSL_BACKEND}` must stay expanded here:
# passing the list variable unexpanded makes the loop check a single
# semicolon-joined string, which EXISTS() always rejects.
foreach(shared ${PROTOCOL_DIR}/proto_codec.c ${PROTOCOL_DIR}/proto_data.c
               ${PROTOCOL_DIR}/storage_core.c ${PROTOCOL_DIR}/sched_core.c
               ${PROTOCOL_DIR}/eventbus_core.c
    ${PROTOCOL_DIR}/monitor_core.c ${PROTOCOL_DIR}/http_stats_core.c
${PROTOCOL_DIR}/auth_core.c ${PROTOCOL_DIR}/provider_core.c
                ${PROTOCOL_DIR}/session_core.c
    ${PROTOCOL_DIR}/harness_core.c
                ${PROTOCOL_DIR}/context_core.c ${PROTOCOL_DIR}/skills_core.c
                ${PROTOCOL_DIR}/ui_core.c
                ${PROTOCOL_DIR}/workspace_core.c
  ${PROTOCOL_DIR}/appdata_core.c
  ${PROTOCOL_DIR}/kb_core.c
  ${PROTOCOL_DIR}/sync_core.c
${PROTOCOL_DIR}/cloudlink_core.c
  ${PROTOCOL_DIR}/workflow_core.c
  ${PROTOCOL_DIR}/appmgr_core.c
  ${PROTOCOL_DIR}/backup_core.c
               ${ESSL_DIR}/essl.c ${ESSL_DIR}/essl_sdio.c ${ESSL_DIR}/essl_sdio_defs.c)
  if(NOT EXISTS "${shared}")
    message(FATAL_ERROR "${shared} is missing; the S3 cannot talk to the C5 without it")
  endif()
endforeach()

idf_component_register(SRCS ${app_sources} ${ESSL_BACKEND}
                       INCLUDE_DIRS ${CMAKE_SOURCE_DIR}/include
                                    ${PROTOCOL_DIR}
                                    ${ESSL_DIR}/include
                                    ${ESSL_DIR}/include/esp_serial_slave_link
                       PRIV_INCLUDE_DIRS ${ESSL_DIR}
                       REQUIRES esp_serial_slave_link sdmmc)
