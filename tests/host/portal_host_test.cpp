// Host tests for portal Host/Origin classification shared by the native HTTP
// listeners and the legacy TLS portal. No sockets or ESP-IDF are needed.
#include <stdio.h>

#include "PortalHost.h"

static int failures = 0;
static void expect(bool cond, const char* what) {
    if (!cond) { printf("FAIL %s\n", what); ++failures; }
}

int main() {
    using PortalHost::Kind;
    using PortalHost::classify;
    using PortalHost::sameOrigin;
    const String ap("192.168.4.1");
    const String lease("192.168.1.65");

    // The captured hostname is a portal alias on both actual transports.
    expect(classify("www.iflytek.com", ap, false) == Kind::Alias, "plain alias");
    expect(classify("WWW.iFlytek.COM:80", ap, false) == Kind::Alias, "case and HTTP port");
    expect(classify("www.iflytek.com.", ap, false) == Kind::Alias, "trailing root dot");
    expect(classify("www.iflytek.com", ap, true) == Kind::Alias, "TLS alias");
    expect(classify("www.iflytek.com:443", ap, true) == Kind::Alias, "explicit HTTPS port");
    expect(classify("www.iflytek.com:443", ap, false) == Kind::Invalid, "HTTPS port on plain socket");
    expect(classify("www.iflytek.com:80", ap, true) == Kind::Invalid, "HTTP port on TLS socket");
    expect(classify("www.iflytek.com:8080", ap, false) == Kind::Invalid, "other port rejected");
    expect(classify("www.iflytek.com:0", ap, false) == Kind::Invalid, "zero port rejected");
    expect(classify("www.iflytek.com:99999", ap, false) == Kind::Invalid, "overflow port rejected");
    expect(classify("www.iflytek.com.evil.test", ap, false) == Kind::Invalid, "suffix spoof rejected");
    expect(classify("login.iflytek.com", ap, false) == Kind::Invalid, "only the www alias is captured");
    expect(classify("user@www.iflytek.com", ap, false) == Kind::Invalid, "userinfo rejected");
    expect(classify("www.iflytek.com/path", ap, false) == Kind::Invalid, "path in Host rejected");
    expect(classify("[::1]", ap, false) == Kind::Invalid, "IPv6 literal rejected");
    expect(classify("", ap, false) == Kind::Invalid, "empty Host rejected");
    expect(classify("www..iflytek.com", ap, false) == Kind::Invalid, "empty label rejected");

    // All addresses in the AP /24 are names for the same portal, as are the
    // literal address on which the request arrived and a C5 LAN lease.
    expect(classify("192.168.4.1", ap, false) == Kind::Local, "AP address");
    expect(classify("192.168.4.1:80", ap, false) == Kind::Local, "AP explicit port");
    expect(classify("192.168.4.45", ap, false) == Kind::Local, "AP subnet address");
    expect(classify("192.168.4.45", String(), true) == Kind::Local, "TLS listener subnet alias");
    expect(classify("192.168.4.0", ap, false) == Kind::Invalid, "network address rejected");
    expect(classify("192.168.4.255", ap, false) == Kind::Invalid, "broadcast address rejected");
    expect(classify("192.168.5.45", ap, false) == Kind::Invalid, "other subnet rejected");
    expect(classify("192.168.1.65", lease, false) == Kind::Local, "C5 lease on its own socket");
    expect(classify("192.168.1.66", lease, false) == Kind::Invalid, "unrelated lease rejected");
    expect(classify("192.168.1.65", ap, false) == Kind::Invalid, "lease is not a global alias");
    expect(classify("example.test", ap, false) == Kind::Invalid, "unrelated DNS name rejected");

    // Origin must name the accepted Host and match the real transport.
    expect(sameOrigin("http://www.iflytek.com", "www.iflytek.com", false), "plain origin");
    expect(sameOrigin("http://WWW.IFLYTEK.COM:80", "www.iflytek.com", false), "origin default port and case");
    expect(sameOrigin("http://www.iflytek.com", "www.iflytek.com:80", false), "Host explicit port");
    expect(sameOrigin("http://www.iflytek.com", "www.iflytek.com.", false), "trailing Host dot normalized");
    expect(sameOrigin("https://www.iflytek.com", "www.iflytek.com", true), "secure origin");
    expect(sameOrigin("https://www.iflytek.com:443", "www.iflytek.com:443", true), "explicit secure origin");
    expect(!sameOrigin("https://www.iflytek.com", "www.iflytek.com", false), "https Origin on plain socket");
    expect(!sameOrigin("http://www.iflytek.com", "www.iflytek.com", true), "http Origin on TLS socket");
    expect(!sameOrigin("http://www.iflytek.com:443", "www.iflytek.com", false), "wrong explicit port");
    expect(!sameOrigin("http://www.iflytek.com.evil.test", "www.iflytek.com", false), "origin suffix spoof");
    expect(!sameOrigin("http://www.iflytek.com/path", "www.iflytek.com", false), "origin path rejected");
    expect(!sameOrigin("http://user@www.iflytek.com", "www.iflytek.com", false), "origin userinfo rejected");
    expect(!sameOrigin("null", "www.iflytek.com", false), "opaque Origin rejected for normal writes");
    expect(sameOrigin("http://192.168.4.45", "192.168.4.45:80", false), "subnet address origin");
    expect(!sameOrigin("http://192.168.4.46", "192.168.4.45", false), "origin must equal Host");
    expect(!sameOrigin("", "www.iflytek.com", false), "empty Origin rejected");

    if (failures == 0) printf("PASS portal_host: alias/local host and origin checks\n");
    return failures == 0 ? 0 : 1;
}
