#include "completion.h"
#include "AiClient.h"
#include "native_io.h"

namespace {
struct DiscardEvents final : StreamSink {
    size_t write(const uint8_t*,size_t n) override { return n; }
};
}

bool nativeCompletion(const char* prompt, String& answer, char* why, size_t cap) {
    answer.clear();
    auto fail = [&](const char* message) {
        if(why && cap) strlcpy(why,message,cap);
        return false;
    };
    const auto& provider=AiProvider::fallbackDefault();
    if(!prompt || !*prompt || !AiProvider::ready(provider)) return fail("请先配置模型和提示词");
    if(!deviceNet.uplinkUp()) return fail("C5 尚未联网");
    if(!AiClient::runBegin()) return fail("模型忙，请稍后重试");
    DiscardEvents sink;
    AiClient::captureBegin();
    bool ok=AiClient::stream(provider,prompt,AiProvider::defaultModel(provider),sink,false);
    answer=AiClient::captureTake();
    AiClient::runEnd();
    return (ok && !answer.isEmpty()) || fail("模型未返回完整结果，请检查密钥、系统时间和网络");
}
