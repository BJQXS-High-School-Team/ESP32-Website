# ESP32-C5 network coprocessor
#
# Role: SDIO slave to the ESP32-S3 application master, and the only radio that
# talks upstream. The S3 keeps its own 2.4 GHz AP; this chip owns the STA link so
# the two radios never have to time-share one channel.
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp32c5_coproc)
