// mode_core：BOOT 键那两种模式的取值、文本、AP 第三段。
//
// 这套测试守的是一件事：三张表必须互相对得上。模式切了但网段没变、或者
// NVS 里存着一个不认识的词而被当成默认值，都属于"事后很难复核"的错误 ——
// 串口上看不出、页面上也看不出，只有把三处放一起比才发现。

#include "mode_core.h"

#include <cstdio>
#include <cstring>

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::printf("    FAIL %s\n", what);
  }
}

void checkEq(long got, long want, const char* what) {
  ++checks;
  if (got != want) {
    ++failures;
    std::printf("    FAIL %s (got %ld, want %ld)\n", what, got, want);
  }
}

void checkStr(const char* got, const char* want, const char* what) {
  ++checks;
  if (got == nullptr || std::strcmp(got, want) != 0) {
    ++failures;
    std::printf("    FAIL %s (got [%s], want [%s])\n", what, got ? got : "(null)", want);
  }
}

bool parse(const char* text, app_mode_t* out) {
  return app_mode_parse(text, std::strlen(text), out);
}

void test_texts_and_octets() {
  checkStr(app_mode_text(APP_MODE_HIJACK), "hijack", "hijack text");
  checkStr(app_mode_text(APP_MODE_LAN), "lan", "lan text");
  checkEq(app_mode_ap_octet(APP_MODE_HIJACK), 4, "hijack AP third octet");
  checkEq(app_mode_ap_octet(APP_MODE_LAN), 40, "lan AP third octet");

  // 那句中文说明只有日志和页面在用，但两端拼出来必须不一样，否则用户看到的
  // 是两个一模一样的模式名。
  const char* cnHijack = app_mode_cn(APP_MODE_HIJACK);
  const char* cnLan = app_mode_cn(APP_MODE_LAN);
  check(cnHijack != nullptr && cnLan != nullptr && std::strcmp(cnHijack, cnLan) != 0,
        "the two modes read differently");

  // 越界的枚举值必须退化成出厂模式，而不是撞到 40 或者别的数。
  checkEq(app_mode_ap_octet(static_cast<app_mode_t>(7)), 4, "unknown mode falls back to hijack");
  checkStr(app_mode_text(static_cast<app_mode_t>(200)), "hijack", "unknown mode text");
}

void test_parse() {
  app_mode_t mode = APP_MODE_HIJACK;

  mode = static_cast<app_mode_t>(99);
  check(parse("lan", &mode), "lan parses");
  checkEq(mode, APP_MODE_LAN, "lan lands");

  check(parse("hijack", &mode), "hijack parses");
  checkEq(mode, APP_MODE_HIJACK, "hijack lands");

  // 大小写与空白：串口手敲、NVS 里留了换行都会发生。
  check(parse(" LAN ", &mode), "LAN with spaces parses");
  checkEq(mode, APP_MODE_LAN, "LAN with spaces lands");
  check(parse("\tLan\r\n", &mode), "mixed case and padding parses");
  checkEq(mode, APP_MODE_LAN, "mixed case lands");

  // 同义词：页面上叫 dns，命令行里有人叫 local/direct。
  check(parse("dns", &mode), "dns is the old name for hijack");
  checkEq(mode, APP_MODE_HIJACK, "dns lands on hijack");
  check(parse("local", &mode), "local is a name for lan");
  checkEq(mode, APP_MODE_LAN, "local lands on lan");
  check(parse("direct", &mode), "direct is a name for lan");

  // 拒绝的东西：空、只有空白、未知词、前缀（"lanx" 不能算 lan）。
  mode = APP_MODE_LAN;
  check(!parse("", &mode), "empty refused");
  check(!parse("   ", &mode), "blank refused");
  check(!parse("lanx", &mode), "prefix refused");
  check(!parse("la", &mode), "short refused");
  check(!parse("0", &mode), "digit refused");
  checkEq(mode, APP_MODE_LAN, "a refusal leaves the old mode alone");

  // 长度是显式的：传进来的那块内存不必以 \0 结尾。
  const char raw[] = {'l', 'a', 'n', 'x'};
  app_mode_t fromRaw = APP_MODE_HIJACK;
  check(app_mode_parse(raw, 3, &fromRaw), "length decides, not the terminator");
  checkEq(fromRaw, APP_MODE_LAN, "three bytes are enough");
  check(!app_mode_parse(raw, 4, &fromRaw), "the fourth byte is not ignored");

  // 空指针不崩。
  check(!app_mode_parse(nullptr, 4, &fromRaw), "null text refused");
  check(!app_mode_parse("lan", 3, nullptr), "null out refused");
}

void test_toggle() {
  checkEq(app_mode_toggle(APP_MODE_HIJACK), APP_MODE_LAN, "hijack toggles to lan");
  checkEq(app_mode_toggle(APP_MODE_LAN), APP_MODE_HIJACK, "lan toggles to hijack");
  // 两次来回必须是恒等：按键双击不该把板子留在第三种状态。
  checkEq(app_mode_toggle(app_mode_toggle(APP_MODE_HIJACK)), APP_MODE_HIJACK,
          "two toggles are a no-op");
  checkEq(app_mode_toggle(static_cast<app_mode_t>(42)), APP_MODE_LAN,
          "unknown toggles from the factory state");
}

void test_every_mode_has_its_own_octet() {
  const app_mode_t kModes[] = {APP_MODE_HIJACK, APP_MODE_LAN};
  for (app_mode_t m : kModes) {
    const char* text = app_mode_text(m);
    app_mode_t back = APP_MODE_HIJACK;
    check(app_mode_parse(text, std::strlen(text), &back), "text round-trips through parse");
    checkEq(back, m, "round-trip lands on the same mode");
    check(app_mode_ap_octet(m) != 1, "the AP octet is never 1 (that is .1.1)");
  }
}

}  // namespace

int main() {
  test_texts_and_octets();
  test_parse();
  test_toggle();
  test_every_mode_has_its_own_octet();
  if (failures == 0) {
    std::printf("PASS mode_core (%d checks)\n", checks);
    return 0;
  }
  std::printf("FAIL mode_core (%d of %d checks failed)\n", failures, checks);
  return 1;
}
