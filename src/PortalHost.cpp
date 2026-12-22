#include "PortalHost.h"

#include <cstdio>
#include <cstdint>
#include <string>
#include <utility>

namespace PortalHost {
namespace {

struct Parsed {
    bool ok = false;
    std::string name;
    uint16_t port = 0;  // zero means the Host carried no explicit port
};

bool digits(const std::string& text, uint16_t& value) {
    if (text.empty() || text.size() > 5) return false;
    uint32_t n = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + static_cast<uint32_t>(c - '0');
        if (n > 65535) return false;
    }
    if (n == 0) return false;
    value = static_cast<uint16_t>(n);
    return true;
}

Parsed parse(const String& raw) {
    std::string host(raw.c_str());
    const auto first = host.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = host.find_last_not_of(" \t\r\n");
    host = host.substr(first, last - first + 1);
    for (char& c : host) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (host.empty() || host.size() > 255 || host.find('[') != std::string::npos) return {};

    Parsed out;
    const auto colon = host.find(':');
    if (colon != std::string::npos) {
        if (host.find(':', colon + 1) != std::string::npos) return {};
        if (!digits(host.substr(colon + 1), out.port)) return {};
        host.resize(colon);
    }
    if (host.empty()) return {};
    if (host.back() == '.') host.pop_back();
    if (host.empty() || host.back() == '.') return {};
    for (const char c : host) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.'))
            return {};
    }
    out.name = std::move(host);
    out.ok = true;
    return out;
}

bool apSubnetAddress(const std::string& host) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    char tail = 0;
    if (std::sscanf(host.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4) return false;
    // sscanf accepts signs and ignores overflow in unsigned; validate the exact
    // four dot-separated fields again before trusting the first three octets.
    unsigned got[4] = {0, 0, 0, 0};
    bool atStart = true;
    size_t index = 0;
    for (const char ch : host) {
        if (ch == '.') {
            if (atStart || index == 4) return false;
            atStart = true;
            ++index;
        } else {
            if (ch < '0' || ch > '9' || index >= 4) return false;
            got[index] = got[index] * 10 + static_cast<unsigned>(ch - '0');
            if (got[index] > 255) return false;
            atStart = false;
        }
    }
    if (atStart || index != 3) return false;
    return got[0] == 192 && got[1] == 168 && got[2] == 4 && got[3] != 0 && got[3] != 255;
}

uint16_t effectivePort(const Parsed& parsed, bool tls) {
    return parsed.port ? parsed.port : static_cast<uint16_t>(tls ? 443 : 80);
}

}  // namespace

Kind classify(const String& rawHost, const String& localAddress, bool tls) {
    const Parsed host = parse(rawHost);
    if (!host.ok || (host.port && host.port != (tls ? 443 : 80))) return Kind::Invalid;
    if (host.name == "www.iflytek.com") return Kind::Alias;
    const Parsed local = parse(localAddress);
    if ((local.ok && host.name == local.name) || apSubnetAddress(host.name)) return Kind::Local;
    return Kind::Invalid;
}

bool sameOrigin(const String& rawOrigin, const String& rawHost, bool tls) {
    const Parsed host = parse(rawHost);
    if (!host.ok || (host.port && host.port != (tls ? 443 : 80))) return false;
    std::string origin(rawOrigin.c_str());
    const auto first = origin.find_first_not_of(" \t");
    if (first == std::string::npos) return false;
    const auto last = origin.find_last_not_of(" \t");
    origin = origin.substr(first, last - first + 1);
    const std::string expected = tls ? "https://" : "http://";
    if (origin.size() <= expected.size()) return false;
    for (size_t i = 0; i < expected.size(); ++i) {
        char c = origin[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != expected[i]) return false;
    }
    const std::string authority = origin.substr(expected.size());
    if (authority.find_first_of("/?#@") != std::string::npos) return false;
    const Parsed from = parse(String(authority));
    if (!from.ok || from.name != host.name) return false;
    return effectivePort(from, tls) == effectivePort(host, tls) &&
           (!from.port || from.port == (tls ? 443 : 80));
}

}  // namespace PortalHost
