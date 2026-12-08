// Host tests for protocol/usage_core.c.
//
// The parser decides whether the board reports a token count or a guess, so the
// cases here are the shapes the endpoint actually emits: a final chunk with the
// whole usage object, the same object with the cache breakdown, and the chunks in
// between that carry none. The negative cases matter as much as the positive
// ones — a number invented out of message text would be worse than no number.

#include "usage_core.h"

#include <cstdio>
#include <cstring>

static int gChecks = 0;
static int gFailed = 0;

static void check(const char* what, const char* text, bool want_seen, uint32_t want_prompt,
                  uint32_t want_completion, uint32_t want_cached) {
  usage_tokens_t got;
  const bool seen = usage_scan(text, text == nullptr ? 0 : std::strlen(text), &got);
  ++gChecks;
  if (seen != want_seen || got.prompt != want_prompt || got.completion != want_completion ||
      got.cached != want_cached || got.seen != want_seen) {
    std::printf("FAIL %s: seen=%d prompt=%u completion=%u cached=%u (want %d/%u/%u/%u)\n", what,
                (int)seen, (unsigned)got.prompt, (unsigned)got.completion, (unsigned)got.cached,
                (int)want_seen, (unsigned)want_prompt, (unsigned)want_completion,
                (unsigned)want_cached);
    ++gFailed;
  }
}

static void test_final_chunk() {
  // What api.deepseek.com sends last when stream_options.include_usage is set:
  // an empty choices array and the usage object.
  check("deepseek final chunk",
        "{\"id\":\"c1\",\"object\":\"chat.completion.chunk\",\"choices\":[],"
        "\"usage\":{\"prompt_tokens\":23,\"completion_tokens\":176,\"total_tokens\":199}}",
        true, 23, 176, 0);
  // The same with the cache breakdown; zero cached is a real answer, not "absent".
  check("cache breakdown",
        "{\"usage\":{\"prompt_tokens\":1024,\"completion_tokens\":9,\"total_tokens\":1033,"
        "\"prompt_cache_hit_tokens\":896,\"prompt_cache_miss_tokens\":128}}",
        true, 1024, 9, 896);
  // Whitespace between the key, the colon and the number is legal JSON.
  check("spaces", "{\"usage\" : { \"prompt_tokens\" : 7 , \"completion_tokens\" : 5 }}", true, 7,
        5, 0);
  // Verbatim from api.deepseek.com on 2026-12-08, the last chunk of a streamed
  // answer with stream_options.include_usage: a finish_reason chunk AND the usage
  // object in the same payload, with a prompt_tokens_details sub-object that must
  // not be mistaken for the count itself.
  check("what the endpoint actually sent",
        "{\"id\":\"9925025c\",\"object\":\"chat.completion.chunk\",\"model\":\"deepseek-flash\","
        "\"choices\":[{\"index\":0,\"delta\":{\"content\":\"\"},\"finish_reason\":\"stop\"}],"
        "\"usage\":{\"prompt_tokens\":14,\"completion_tokens\":1,\"total_tokens\":15,"
        "\"prompt_tokens_details\":{\"cached_tokens\":0},\"prompt_cache_hit_tokens\":0,"
        "\"prompt_cache_miss_tokens\":14}}",
        true, 14, 1, 0);
  // The details sub-object on its own is not a count.
  check("details without counts",
        "{\"usage\":{\"prompt_tokens_details\":{\"cached_tokens\":7}}}", false, 0, 0, 0);
  // A cache hit of a long prompt: the number that makes caching worth having.
  check("cache hit", "{\"usage\":{\"prompt_tokens\":4096,\"completion_tokens\":64,"
                     "\"prompt_cache_hit_tokens\":3968}}",
        true, 4096, 64, 3968);
}

static void test_negative() {
  check("no usage at all",
        "{\"choices\":[{\"delta\":{\"content\":\"hello\"}}],\"usage\":null}", false, 0, 0, 0);
  check("plain text chunk", "{\"choices\":[{\"delta\":{\"content\":\"hi\"}}]}", false, 0, 0, 0);
  // The word appears in the answer itself: nothing after it looks like a count.
  check("the word in content",
        "{\"choices\":[{\"delta\":{\"content\":\"ask about \\\"usage\\\" metrics\"}}]}", false, 0,
        0, 0);
  // Counts without the usage object are not this endpoint's shape, and guessing
  // that they are would mean parsing the model's own JSON output as metadata.
  check("bare counts", "{\"prompt_tokens\":23,\"completion_tokens\":176}", false, 0, 0, 0);
  // Numbers as strings, and floats, are shapes this parser refuses rather than
  // rounds.
  check("string numbers", "{\"usage\":{\"prompt_tokens\":\"23\",\"completion_tokens\":\"176\"}}",
        false, 0, 0, 0);
  check("float numbers", "{\"usage\":{\"prompt_tokens\":23.5,\"completion_tokens\":176.0}}",
        false, 0, 0, 0);
  check("null args", nullptr, false, 0, 0, 0);
  check("empty", "", false, 0, 0, 0);
}

static void test_edges() {
  // Only completion was reported: still usable, prompt stays zero.
  check("completion only", "{\"usage\":{\"completion_tokens\":42}}", true, 0, 42, 0);
  // A count past 32 bits is refused instead of wrapping into a small number.
  check("overflow", "{\"usage\":{\"prompt_tokens\":5000000000,\"completion_tokens\":3}}", true, 0,
        3, 0);
  check("fits", "{\"usage\":{\"prompt_tokens\":4294967295,\"completion_tokens\":1}}", true,
        4294967295u, 1, 0);
  // A stream cut mid-number still reports what it got: better a floor than zero.
  check("truncated", "{\"usage\":{\"prompt_tokens\":17", true, 17, 0, 0);
  // `usage` twice in one payload (a proxy echoing metadata): the first object wins
  // the region scan, and it is the one with numbers in it.
  check("two objects",
        "{\"usage\":{\"prompt_tokens\":4,\"completion_tokens\":2},\"x\":{\"usage\":null}}", true, 4,
        2, 0);
}

static void test_null_out() {
  usage_tokens_t scratch;
  const char* text = "{\"usage\":{\"prompt_tokens\":1}}";
  const size_t len = std::strlen(text);
  ++gChecks;
  if (usage_scan(text, len, nullptr)) {
    std::printf("FAIL a null destination must be refused\n");
    ++gFailed;
  }
  ++gChecks;
  if (!usage_scan(text, len, &scratch) || scratch.prompt != 1) {
    std::printf("FAIL the same text must parse once a destination is given\n");
    ++gFailed;
  }
}

int main() {
  test_final_chunk();
  test_negative();
  test_edges();
  test_null_out();
  if (gFailed == 0) {
    std::printf("PASS usage_core (%d checks)\n", gChecks);
    return 0;
  }
  std::printf("FAIL usage_core (%d of %d checks failed)\n", gFailed, gChecks);
  return 1;
}
