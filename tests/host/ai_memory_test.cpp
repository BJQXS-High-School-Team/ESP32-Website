#include "AiClient.h"
#include "AiMemory.h"
#include "esp_heap_caps.h"
#include <cassert>

struct Sink : StreamSink {
    std::string output;
    size_t write(const uint8_t* p, size_t n) override {
        output.assign(reinterpret_cast<const char*>(p), n);
        return n;
    }
};

int main() {
    using namespace AiMemory;
    const auto b = budget(true, psramHeadroom);
    assert(b.accepts(39935, 30720));
    assert(b.accepts(28672, 8192));
    assert(!b.accepts(28671, 8192));
    assert(!b.accepts(39935, 8191));
    assert(!budget(true, psramHeadroom - 1).accepts(120000, 30720));
    assert(!budget(false, psramHeadroom).accepts(39935, 30720));
    assert(budget(false, 0).accepts(40000, 12288));
    assert(!budget(true, psramHeadroom, 41000).accepts(40999, 30720));
    const auto normal = budget(true, comfortablePsram);
    assert(normal.accepts(16384, 8192));
    assert(!normal.accepts(16383, 8192));
    assert(!normal.accepts(39935, 8191));
    assert(!budget(true, comfortablePsram-1).accepts(16384, 8192));
    const auto pre = beforeWorker(true, comfortablePsram + modelStack);
    assert(pre.accepts(39935, 30720));
    assert(pre.accepts(24576, 8192));
    assert(!pre.accepts(24575, 8192));
    assert(!pre.accepts(39935, 8191));
    assert(!beforeWorker(true, psramHeadroom + modelStack - 1).accepts(120000, 30720));
    assert(beforeWorker(true, psramHeadroom + modelStack).accepts(36864, 8192));
    assert(!beforeWorker(false, modelStack-1).accepts(120000, 30720));
    assert(writeWindow(8191).bytes==0 && writeWindow(8191).pauseMs>0);
    assert(writeWindow(8192).bytes==256 && writeWindow(8192).pauseMs==8);
    assert(writeWindow(16384).bytes==512 && writeWindow(16384).pauseMs==2);
    assert(writeWindow(39935).bytes==1024 && writeWindow(39935).pauseMs==0);

    Sink sink;
    const char input[] = "中文\"\\\r\n\t\x01";
    assert(sink.event("text", input, sizeof(input)-1));
    assert(sink.output == "data: {\"t\":\"text\",\"d\":\"中文\\\"\\\\\\n\\t\\u0001\"}\n\n");
    assert(externalAllocs == 1);
    PsramString piece;
    const char* delta = R"({"choices":[{"delta":{"content":"你好🌍","reasoning_content":"test"}}]})";
    assert(PsramJson::stringValue(delta, strlen(delta), "\"reasoning_content\"", piece));
    assert(sink.event("think", piece.c_str(), piece.length()));
    assert(sink.output == "data: {\"t\":\"think\",\"d\":\"test\"}\n\n");
    assert(PsramJson::stringValue(delta, strlen(delta), "\"content\"", piece));
    assert(sink.event("text", piece.c_str(), piece.length()));
    assert(sink.output == "data: {\"t\":\"text\",\"d\":\"你好🌍\"}\n\n");
    assert(!PsramJson::stringValue("{}", 2, "\"content\"", piece) && piece.empty());
    const unsigned reused = externalAllocs;
    for (unsigned i=0; i<1024; ++i) assert(sink.event("text", "a", 1));
    assert(externalAllocs == reused);
    std::string large(8192, '"');
    assert(sink.event("tool", large.data(), large.size()));
    assert(sink.output.size() == 2*large.size()+std::string("data: {\"t\":\"tool\",\"d\":\"\"}\n\n").size());
    failAlloc = true;
    assert(sink.event("end", "", 0));
    assert(sink.output == "data: {\"t\":\"end\",\"d\":\"\"}\n\n");
    Sink empty;
    assert(!empty.event("tool", "x", 1) && empty.output.empty());
    failAlloc = false;
    PsramString args;
    assert(args.append("kept"));
    failExternal = true;
    {
        Psram::ExternalOnly model;
        { Psram::ExternalOnly nested; assert(!args.append(large.data(),large.size())); }
        assert(args.failed() && args.length()==4 && !strcmp(args.c_str(),"kept"));
        assert(!empty.event("tool", "x", 1) && fallbackAllocs==0);
        args.clear();
        assert(!args.failed() && args.append("ok"));
        assert(!args.append("x",SIZE_MAX) && args.failed());
    }
    assert(empty.event("end", "", 0) && fallbackAllocs==1);
    puts("PASS ai_memory");
}
