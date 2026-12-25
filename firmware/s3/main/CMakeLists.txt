set(app_sources html_store.cpp ap_router.cpp main.cpp update.cpp link_service.cpp completion.cpp native_io.cpp native_stream.cpp model_worker.cpp device_routes.cpp music_service.cpp http_metrics.cpp capture_service.cpp)
set(modules MusicApi MusicPage SdioBench AiClient AiProvider AiKey AgentLoop AgentTools AgentSession AiServer AgentServer SystemMonitor Cloud CloudSync CloudPage ConfigPage MonitorPage AiPage AgentPage ImageStore QrJs C5Link C5Netif StorageService CaptureLog EventBus PsramJson PsramString ChatStore UserService SkillService HarnessStore SessionStore AppManager WorkspaceStore KnowledgeStore PageStore SyncStore BackupStore WorkflowStore PortalPages UiKit UiRuntime DesktopPage KnowledgePage ChatPage AccountsPage LoginPage AppsPage SkillsPage StudioPage WorkflowsPage BackupPage DuelRoom BuiltinGames PlayPage PortalRoutes PortalHost CapturePortal ProxyCache Prefetch WebProxy GatewayCookies CaptureDns RelayGateway TlsPortal TlsSniffer TlsHello RoutePolicy DomainPolicy sta_egress native_radio)
foreach(module IN LISTS modules)
    list(APPEND app_sources "../../../src/${module}.cpp")
endforeach()
file(GLOB protocol_sources "${CMAKE_CURRENT_LIST_DIR}/../../../protocol/*.c")
# Explicitly list the optional transport module for existing build directories.
list(APPEND protocol_sources "${CMAKE_CURRENT_LIST_DIR}/../../../protocol/sdio_transport.c")
list(REMOVE_DUPLICATES protocol_sources)
idf_component_register(
    SRCS ${app_sources} ${protocol_sources}
         "../../../vendor/essl/essl.c" "../../../vendor/essl/essl_sdio.c" "../../../vendor/essl/essl_sdio_defs.c"
    INCLUDE_DIRS "." "../../../protocol" "../../../include"
    PRIV_INCLUDE_DIRS "../../../vendor/essl" "../../../vendor/essl/include" "../../../vendor/essl/include/esp_serial_slave_link"
    EMBED_FILES "../../../vendor/intelligent-ui/openui.js.gz" "../../../vendor/intelligent-ui/copilot.js.gz"
                "../../../vendor/blackmi/blackmi.html.gz"
    REQUIRES app_update esp_https_server esp-tls esp_wifi esp_event esp_netif esp_http_server nvs_flash littlefs esp_driver_sdmmc esp_driver_gpio esp_timer heap esp_psram mbedtls json esp_http_client
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE C5_UPLINK_ONLY=1 C5_SDIO_PCB=1
    PIN_SDIO_CLK=12 PIN_SDIO_CMD=11 PIN_SDIO_D0=13 PIN_SDIO_D1=14 PIN_SDIO_D2=9 PIN_SDIO_D3=10 PIN_C5_RESET=42)


target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage)
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lwip_connect")
foreach(op read write read_raw write_raw erase_range)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_partition_${op}")
endforeach()