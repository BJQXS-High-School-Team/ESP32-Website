cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET esp32s3)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
# The local TLS capture portal embeds a disposable demo certificate from an
# ignored header. Generate it for native builds too (PlatformIO already has
# its own hook); never commit or reuse the generated private key as a secret.
if(NOT EXISTS "${REPO_ROOT}/include/PortalCerts.h" OR
   NOT EXISTS "${REPO_ROOT}/certs/ca.crt")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${REPO_ROOT}/tools/gen_certs.py"
        WORKING_DIRECTORY "${REPO_ROOT}"
        RESULT_VARIABLE CERT_GENERATOR_RESULT)
    if(NOT CERT_GENERATOR_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to generate the local TLS portal certificate")
    endif()
endif()
# Built-in offline games are generated artifacts too; regenerate them from the
# committed HTML on native builds rather than requiring a previous PlatformIO
# build to happen first. The script is a no-op when the output is unchanged.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${REPO_ROOT}/tools/gen_builtin_games.py"
    WORKING_DIRECTORY "${REPO_ROOT}"
    RESULT_VARIABLE GAME_GENERATOR_RESULT)
if(NOT GAME_GENERATOR_RESULT EQUAL 0)
    message(FATAL_ERROR "Failed to generate the built-in offline games")
endif()
if(SDKCONFIG MATCHES "sdkconfig[.]ab$")
    project(website_s3_ab)
else()
    project(website_s3_native)
endif()
