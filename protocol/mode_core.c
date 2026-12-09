#include "mode_core.h"

#include <string.h>

const char* app_mode_text(app_mode_t m) {
  return m == APP_MODE_LAN ? "lan" : "hijack";
}

const char* app_mode_cn(app_mode_t m) {
  return m == APP_MODE_LAN ? "局域网直连（DNS 转上游，AP 192.168.40.1）"
                           : "DNS 劫持（通配应答，AP 192.168.4.1）";
}

bool app_mode_parse(const char* text, size_t len, app_mode_t* out) {
  if (text == NULL || out == NULL) return false;

  // 首尾空白不该决定模式：串口里手敲、NVS 里留了换行都见过。
  size_t begin = 0;
  size_t end = len;
  while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
                         text[begin] == '\n')) {
    ++begin;
  }
  while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' ||
                         text[end - 1] == '\n')) {
    --end;
  }
  const size_t n = end - begin;
  if (n == 0) return false;

  static const struct {
    const char* name;
    app_mode_t mode;
  } kNames[] = {
      {"hijack", APP_MODE_HIJACK},
      {"dns", APP_MODE_HIJACK},   // 页面上的旧叫法
      {"dns-hijack", APP_MODE_HIJACK},
      {"lan", APP_MODE_LAN},
      {"local", APP_MODE_LAN},    // 同一件事的另一种说法
      {"direct", APP_MODE_LAN},
  };

  for (size_t k = 0; k < sizeof(kNames) / sizeof(kNames[0]); ++k) {
    const char* candidate = kNames[k].name;
    const size_t want = strlen(candidate);
    if (want != n) continue;
    bool same = true;
    for (size_t i = 0; i < n; ++i) {
      char a = text[begin + i];
      if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
      if (a != candidate[i]) {
        same = false;
        break;
      }
    }
    if (same) {
      *out = kNames[k].mode;
      return true;
    }
  }
  return false;
}

uint8_t app_mode_ap_octet(app_mode_t m) {
  return m == APP_MODE_LAN ? APP_MODE_AP_OCTET_LAN : APP_MODE_AP_OCTET_HIJACK;
}

app_mode_t app_mode_toggle(app_mode_t m) {
  return m == APP_MODE_LAN ? APP_MODE_HIJACK : APP_MODE_LAN;
}
