// 接线诊断（临时，2026-12-07）
//
// 为什么会有这个文件：C5 自己的日志说从机起来了（slave up: 4-bit），S3 却在
// 400 kHz 1-bit 下枚举不到卡，而且 GOAL 表里那六个脚的所有角色排列都不中。
// 剩下的可能只有两种：CLK/CMD 这两根线没通，或者从机收到了但没回。分辨它们
// 需要从 C5 这一侧看总线，所以就写了这个：
//
//   A 段（听）：CLK 当输入装边沿中断，其余五根当下拉输入采样 4 秒。主机跑一次
//              卡初始化，这里就能报出"收到多少个 CLK 边沿"、"CMD 上有没有动"。
//   B 段（说）：六根脚全部改成输出，依次打 101010 / 010101 / 全高 / 全低，每档
//              3 秒。S3 那一侧同时去读自己的六个脚，一次就能把"哪根 C5 的脚接
//              到 S3 的哪个脚"整张表测出来。
//
// 平时不编译这段（coproc_main.c 里 C5_WIRETEST 是 0）：它占了 SDIO 的脚，跑起来
// 就没链路了。

#include "wiretest.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "wiretest";

// C5 这一侧 SDIO 从机的六个脚（与 sdio_link.c 的 IOMUX 号一致，日志里也打过）。
static const int kPins[6] = {9, 10, 8, 7, 14, 13};
static const char* kNames[6] = {"CLK", "CMD", "D0", "D1", "D2", "D3"};

static volatile uint32_t s_clk_edges = 0;

static void IRAM_ATTR clk_isr(void* arg) {
    (void)arg;
    ++s_clk_edges;
}

static void listen_phase(int ms) {
    gpio_config_t in = {
        .pin_bit_mask = 0,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    for (int i = 0; i < 6; ++i) in.pin_bit_mask |= 1ULL << kPins[i];
    gpio_config(&in);

    gpio_set_intr_type(kPins[0], GPIO_INTR_ANYEDGE);
    gpio_install_isr_service(0);
    gpio_isr_handler_add(kPins[0], clk_isr, NULL);

    s_clk_edges = 0;
    uint32_t hi[6] = {0, 0, 0, 0, 0, 0};
    uint32_t samples = 0;
    for (int t = 0; t < ms; t += 5) {
        for (int i = 1; i < 6; ++i) {
            if (gpio_get_level(kPins[i])) ++hi[i];
        }
        ++samples;
        if (t % 500 == 0) {
            ESP_LOGI(TAG, "listen t=%dms clk_edges=%u cmd=%u/%u d0=%u/%u d1=%u/%u d2=%u/%u d3=%u/%u",
                     t, (unsigned)s_clk_edges, (unsigned)hi[1], (unsigned)samples,
                     (unsigned)hi[2], (unsigned)samples, (unsigned)hi[3], (unsigned)samples,
                     (unsigned)hi[4], (unsigned)samples, (unsigned)hi[5], (unsigned)samples);
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    gpio_isr_handler_remove(kPins[0]);
    gpio_set_intr_type(kPins[0], GPIO_INTR_DISABLE);
    ESP_LOGI(TAG, "listen done: clk_edges=%u of %d ms", (unsigned)s_clk_edges, ms);
}

static uint8_t s_pattern = 0x2A;  // bit0..5 = CLK,CMD,D0,D1,D2,D3

static void drive_phase(uint8_t pattern, const char* label, int ms) {
    s_pattern = pattern;
    gpio_config_t out = {
        .pin_bit_mask = 0,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    for (int i = 0; i < 6; ++i) out.pin_bit_mask |= 1ULL << kPins[i];
    gpio_config(&out);
    for (int i = 0; i < 6; ++i) {
        gpio_set_level(kPins[i], (pattern >> i) & 1);
    }
    ESP_LOGI(TAG, "drive %s pattern=0x%02x for %d ms", label, pattern, ms);
    vTaskDelay(pdMS_TO_TICKS(ms));
}

void wiretest_run(void) {
    ESP_LOGI(TAG, "wire test: C5 CLK=%d CMD=%d D0=%d D1=%d D2=%d D3=%d",
             kPins[0], kPins[1], kPins[2], kPins[3], kPins[4], kPins[5]);

    // 4 秒的听窗：S3 那边在同一个窗口里跑一次 400 kHz 的卡初始化。
    listen_phase(4000);

    // 4 档 x 3 秒：S3 每 400 ms 读一次自己的六个脚，对得上号就知道哪根是哪根。
    drive_phase(0x2A, "A_101010", 3000);
    drive_phase(0x15, "B_010101", 3000);
    drive_phase(0x3F, "C_all_high", 3000);
    drive_phase(0x00, "D_all_low", 3000);

    // 收回高阻，每秒说一句"我还活着"，免得看不出是跑完了还是死在这。
    gpio_config_t in = {
        .pin_bit_mask = 0,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    for (int i = 0; i < 6; ++i) in.pin_bit_mask |= 1ULL << kPins[i];
    gpio_config(&in);
    for (;;) {
        ESP_LOGI(TAG, "wire test idle, last pattern 0x%02x", s_pattern);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
