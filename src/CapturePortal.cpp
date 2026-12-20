#include "CapturePortal.h"
#include "CaptureLog.h"
#include "Config.h"
#include "PortalCerts.h"
#include "WebProxy.h"

namespace CapturePortal {

bool allowedHost(const String& rawHost) {
    String host(rawHost);
    host.trim();
    host.toLowerCase();
    if (host.startsWith("[")) return false;
    const int colon = host.indexOf(':');
    if (colon >= 0) {
        if (host.indexOf(':', (size_t)colon + 1) >= 0) return false;
        if (host.length() == (size_t)colon + 1) return false;
        for (size_t i = (size_t)colon + 1; i < host.length(); ++i) {
            if (host[i] < '0' || host[i] > '9') return false;
        }
        const String port = host.substring((size_t)colon + 1);
        if (port != "80" && port != "443") return false;
        host = host.substring(0, colon);
    }
    if (host.endsWith(".")) host = host.substring(0, host.length() - 1);
    return host == "www.iflytek.com";
}

bool route(const String& method, const String& path, const String& query,
           const String& body, bool secure, const String& host,
           PortalRoutes::Response& out) {
    if (!allowedHost(host)) {
        out.code = 404;
        out.reason = "Not Found";
        out.contentType = "text/plain; charset=utf-8";
        out.body = "Not found";
        return true;
    }
    const bool get = method == "GET";
    const bool post = method == "POST";
    if (!get && !post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.contentType = "application/json";
        out.extraHeader = "Allow: GET, POST\r\n";
        out.body = R"({"ok":false,"message":"method not allowed"})";
        return true;
    }

    if (get && path == "/ca.crt") {
        out.contentType = "application/x-x509-ca-cert";
        out.extraHeader =
            "Content-Disposition: attachment; filename=\"esp32-capture-ca.crt\"\r\n"
            "Cache-Control: no-store\r\n";
        out.body = PORTAL_CA_PEM;
        return true;
    }

    if (get && (path == "/" || path == "/web" || path == "/web/" || path == "/web/r")) {
        const String typed = PortalRoutes::formValue(query, "u");
        if (typed.length() > 0) {
            out.code = 303;
            out.reason = "See Other";
            out.contentType = "text/plain";
            out.body = "";
            out.extraHeader = String("Location: ") +
                WebProxy::canonical(typed, PortalRoutes::formValue(query, "text") == "1",
                                    PortalRoutes::formValue(query, "full") == "1") +
                "\r\nCache-Control: no-store\r\n";
            return true;
        }
        out.contentType = "text/html; charset=utf-8";
        out.extraHeader = "Cache-Control: no-store\r\n";
        out.body = WebProxy::page(secure, host);
        return true;
    }

    if (WebProxy::matches(path)) {
        WebProxy::handle(method, path, query, body, secure, out, host);
        return true;
    }

    out.code = 404;
    out.reason = "Not Found";
    out.contentType = "text/plain; charset=utf-8";
    out.body = "Not found";
    return true;
}

bool localRoute(const String& method, const String& path, const String& query,
                const String& body, bool secure, PortalRoutes::Response& out) {
    const bool get = method == "GET";
    const bool post = method == "POST";
    if (!get && !post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.contentType = "application/json";
        out.extraHeader = "Allow: GET, POST\r\n";
        out.body = R"({"ok":false,"message":"method not allowed"})";
        return true;
    }
    if (get && (path == "/web" || path == "/web/" || path == "/web/r")) {
        const String typed = PortalRoutes::formValue(query, "u");
        if (typed.length() > 0) {
            out.code = 303;
            out.reason = "See Other";
            out.contentType = "text/plain";
            out.body = "";
            out.extraHeader = String("Location: ") +
                WebProxy::canonical(typed, PortalRoutes::formValue(query, "text") == "1",
                                    PortalRoutes::formValue(query, "full") == "1") +
                "\r\nCache-Control: no-store\r\n";
            return true;
        }
        out.contentType = "text/html; charset=utf-8";
        out.extraHeader = "Cache-Control: no-store\r\n";
        out.body = WebProxy::page(secure, String());
        return true;
    }
    if (WebProxy::matches(path)) {
        WebProxy::handle(method, path, query, body, secure, out, String());
        return true;
    }
    out.code = 404;
    out.reason = "Not Found";
    out.contentType = "text/plain; charset=utf-8";
    out.body = "Not found";
    return true;
}

}  // namespace CapturePortal
