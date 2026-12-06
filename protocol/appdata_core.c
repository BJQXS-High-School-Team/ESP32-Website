#include "appdata_core.h"

#include <string.h>

static bool lower_digit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

bool appdata_key_ok(const char* key, size_t len) {
  if (key == NULL || len == 0 || len > APPDATA_KEY_MAX) return false;
  if (!lower_digit(key[0])) return false;
  for (size_t i = 1; i < len; ++i) {
    const char c = key[i];
    const bool ok = lower_digit(c) || c == '_' || c == '.' || c == '-';
    if (!ok) return false;
  }
  return true;
}

bool appdata_token_ok(const char* token, size_t len) {
  if (token == NULL || len != APPDATA_TOKEN_LEN) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = token[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

appdata_status_t appdata_check_write(size_t value_len, uint32_t used_bytes,
                                     uint16_t key_count, bool replacing) {
  if (value_len > APPDATA_VALUE_MAX) return APPDATA_ERR_VALUE;
  if (!replacing && key_count >= APPDATA_KEYS_MAX) return APPDATA_ERR_KEYS;
  // Adding to a uint32 total: saturate the comparison rather than let it wrap.
  if (used_bytes >= APPDATA_APP_BYTES) return APPDATA_ERR_QUOTA;
  if (value_len > (size_t)(APPDATA_APP_BYTES - used_bytes)) return APPDATA_ERR_QUOTA;
  return APPDATA_OK;
}

const char* appdata_status_name(appdata_status_t status) {
  switch (status) {
    case APPDATA_OK: return "ok";
    case APPDATA_ERR_KEY: return "key";
    case APPDATA_ERR_TOKEN: return "token";
    case APPDATA_ERR_VALUE: return "value";
    case APPDATA_ERR_QUOTA: return "quota";
    case APPDATA_ERR_KEYS: return "keys";
    case APPDATA_ERR_APP: return "app";
  }
  return "unknown";
}

const char* appdata_status_text(appdata_status_t status) {
  switch (status) {
    case APPDATA_OK: return "成功";
    case APPDATA_ERR_KEY:
      return "键名只能用小写字母、数字和 _ . -，第一个字符要是字母或数字，最多 32 字节";
    case APPDATA_ERR_TOKEN:
      return "应用的令牌不对：应用数据只对它自己的应用开放";
    case APPDATA_ERR_VALUE: return "一个键最多存 8 KB";
    case APPDATA_ERR_QUOTA: return "这个应用的数据总量到上限了（32 KB），先删掉一点";
    case APPDATA_ERR_KEYS: return "这个应用最多 24 个键";
    case APPDATA_ERR_APP: return "没有这个应用";
  }
  return "未知错误";
}
