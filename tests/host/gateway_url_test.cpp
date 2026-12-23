#include "GatewayUrl.h"
#include <cassert>
#include <cstdio>

using namespace GatewayUrl;

int main() {
  Url a, b;
  assert(parseUrl("HTTPS://EXAMPLE.test?x=1#item", a));
  assert(a.path == "/?x=1" && a.host == "example.test" && a.port == 443);
  assert(parseUrl("https://example.test:443/a/b/c?q=old", b));
  assert(sameOrigin(a, b));
  assert(joinUrl(b, "?page=2#p") == "https://example.test/a/b/c?page=2#p");
  assert(joinUrl(b, "#p") == "https://example.test/a/b/c?q=old#p");
  assert(joinUrl(b, "../") == "https://example.test/a/");
  assert(joinUrl(b, "..") == "https://example.test/a/");
  assert(joinUrl(b, "../../..") == "https://example.test/");
  assert(joinUrl(b, "./folder//img.jpg") == "https://example.test/a/b/folder//img.jpg");
  assert(joinUrl(b, "//cdn.test/a") == "https://cdn.test/a");
  assert(joinUrl(b, "file:///x").isEmpty());
  assert(parseUrl("http://example.test:8080/file name", a));
  assert(!sameOrigin(a, b) && hostHeader(a) == "example.test:8080" && a.path == "/file%20name");
  for (auto bad : {"https://x:", "https://x:0", "https://x:65536/", "http://x:80junk/",
                   "http://bad@x/", "http://bad\\x", "https://x/\r\n", "http://x..test/",
                   "https://x:9999999999", "http://x%2ftest", "http:///page", "data:text/plain,x"})
    assert(!parseUrl(bad, a));
  assert(!applyBase("<base target='_blank' data-href='ignore'>", b));
  assert(applyBase("<base target='_blank' HREF = '../static/'>", b));
  assert(joinUrl(b,"a.js") == "https://example.test/a/static/a.js");
  assert(applyBase("<base href=//cdn.test/assets/>", b));
  assert(joinUrl(b,"style.css") == "https://cdn.test/assets/style.css");
  assert(parseUrl("https://media.test/v/entry.m3u8?token=1",b) && playlist(b,""));
  String out;
  auto link=[](const String& u){return String("/")+u;};
  assert(rewritePlaylist("#EXTM3U\r\n#EXT-X-MAP:URI=\"init.mp4\"\r\n../tile.ts?x=1\n"
                         "#EXTINF:2,\n//cdn.test/s.m4s", b, 512, link, out));
  assert(out=="#EXTM3U\n#EXT-X-MAP:URI=\"/https://media.test/v/init.mp4\"\n"
              "/https://media.test/tile.ts?x=1\n#EXTINF:2,\n/https://cdn.test/s.m4s\n");
  assert(!rewritePlaylist("#EXTM3U\nv.ts", b, 9, link, out));
  assert(redirect(301) && redirect(307) && redirect(308) && !redirect(304));
  assert(changeToGet(302,"POST") && changeToGet(303,"PUT"));
  assert(!changeToGet(307,"POST") && !changeToGet(308,"PUT") && !changeToGet(303,"HEAD"));
  puts("PASS gateway URLs and redirects");
}
