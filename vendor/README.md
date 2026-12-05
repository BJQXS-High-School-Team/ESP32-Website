# Third-party sources kept in-tree, with the upstream URL and the reason.
#
# Files here are copies of released upstream files. Two things have to stay true:
# every copy records where it came from and what pinned the version, and any
# local edit is listed below — an unmarked patch is a bug.

## espressif/esp-serial-flasher? no — ESSL: esp_serial_slave_link

`vendor/essl/` holds the ESSL (Espressif Serial Slave Link) host driver:

| file | origin |
| --- | --- |
| `essl.c` | `esp-idf` v5.5.5 `components/driver/test_apps/components/esp_serial_slave_link/essl.c` |
| `essl_sdio.c` | same tree, `essl_sdio.c` |
| `essl_sdio_defs.c` | same tree, `essl_sdio_defs.c` |
| `essl_internal.h` | same tree, `essl_internal.h` |
| `include/esp_serial_slave_link/essl.h` | same tree, `include/esp_serial_slave_link/essl.h` |
| `include/esp_serial_slave_link/essl_sdio.h` | same tree, `include/esp_serial_slave_link/essl_sdio.h` |
| `include/esp_serial_slave_link/essl_sdio_defs.h` | same tree, `include/esp_serial_slave_link/essl_sdio_defs.h` |
| `LICENSE` | Apache-2.0, from the same component |

`essl_spi.c` / `essl_spi.h` / `include/essl_spi/*` are **not** vendored: the C5
link is SDIO only, and the SPI port pulls in a second framing scheme plus per-chip
register maps for parts this board does not have.

### Local edits

One, in `essl_sdio.c`, and it is a portability fix rather than a behaviour change:
every `ESP_LOGx` format macro spelled `"PRIx8"`, `"PRIX8"` or `"PRIX32"` was
rewritten to plain `"x"` / `"X"`. The 4.4.7 SDK does not pull `<inttypes.h>` into
that translation unit transitively, and `essl_sdio.c` does not include it, so the
build stopped at `essl_sdio.c:157:31: error: expected ')' before 'PRIx8'`. The
logged values are still hex with the same width. Re-apply this if the files are
ever re-copied from upstream.

### Why vendor instead of linking the prebuilt archive

`framework-arduinoespressif32` (Arduino 2.x, IDF 4.4.7) ships
`tools/sdk/esp32s3/lib/libesp_serial_slave_link.a`, but the `essl_sdio.c.obj`
member inside it is **empty** — 55 KB of debug info, zero bytes of `.text`. The
SDIO backend was compiled out of that build (`CONFIG_ESP_SERIAL_SLAVE_LINK_*`
does not appear in the SDK's `sdkconfig` at all), so `essl_sdio_init_dev()`,
`essl_sdio_send_packet()` and friends are unresolvable and the link fails with
`undefined reference` for exactly those three symbols. Only the generic `essl_*`
wrappers and the SPI backend are real in that archive.

### Why not switch the S3 firmware to IDF v5.5

The S3 side is Arduino + a few IDF APIs (GOAL.md §4.3): 27.5 K lines and two
verified environments hang off the Arduino 2.x prebuilt libraries, and the
`espidf` framework in that env is what supplies `ip_napt_enable()` for the
`esp32-s3-napt` build. Rebuilding IDF 5.5 for the S3 is a separate, much larger
migration than the dual-SoC work in progress.

### How the two environments reach this copy

Both do, but by different mechanisms, and getting it wrong costs an afternoon:

- `esp32-s3-n16r8` puts the three directories on the `-I` list in `platformio.ini`
  (`vendor/essl`, `vendor/essl/include`, `vendor/essl/include/esp_serial_slave_link`)
  and pulls the sources in with `build_src_filter`.
- `esp32-s3-napt` must **not** put them on the `-I` list. PlatformIO applies a
  project's `build_flags` to the vendored ESP-IDF sources it compiles too, and the
  5.5 headers make `framework-espidf/components/esp_serial_slave_link/essl.c`
  collapse (`freertos/task.h` included before `FreeRTOS.h`, then a cascade of
  errors). That env compiles the three sources through `src/CMakeLists.txt`
  instead, and `src/C5Link.cpp` includes the two public headers by relative path.

The relative path also sidesteps a second trap: ESP-IDF 4.4.7's
`esp_serial_slave_link/essl.h` has no `extern "C"` guard, so a C++ TU that picks it
up references `_Z16essl_send_packetP10essl_dev_tPKvjj` while the C archive defines
`essl_send_packet`, and the link fails on three undefined references that look like
a missing library rather than a header mix-up. `src/C5Link.cpp` wraps its two
includes in `extern "C"` for that reason.

### Version note

The ESSL file-format is versioned by the **slave** (`protocol/proto_codec.h` owns the
framing here); ESSL only moves packets. This copy is pinned to IDF v5.5.5
because that is the tree the C5 firmware is built from, so both ends are read
from the same release. It does not need to match the S3's IDF version, and it
must not be upgraded without re-running the link tests in `tests/host`.
