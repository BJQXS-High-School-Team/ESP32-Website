#pragma once
#include "esp_err.h"
#include "driver/sdmmc_types.h"
esp_err_t sdmmc_io_read_byte(sdmmc_card_t*,uint32_t,uint32_t,uint8_t*);
esp_err_t sdmmc_io_write_byte(sdmmc_card_t*,uint32_t,uint32_t,uint8_t,uint8_t*);
esp_err_t sdmmc_io_read_bytes(sdmmc_card_t*,uint32_t,uint32_t,void*,size_t);
esp_err_t sdmmc_io_write_bytes(sdmmc_card_t*,uint32_t,uint32_t,const void*,size_t);
esp_err_t sdmmc_io_read_blocks(sdmmc_card_t*,uint32_t,uint32_t,void*,size_t);
esp_err_t sdmmc_io_write_blocks(sdmmc_card_t*,uint32_t,uint32_t,const void*,size_t);
esp_err_t sdmmc_io_wait_int(sdmmc_card_t*,uint32_t);
