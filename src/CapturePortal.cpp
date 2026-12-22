#include "CapturePortal.h"
#include "CaptureLog.h"
#include "Config.h"
#include "WebProxy.h"

namespace CapturePortal {

bool isGatewayPath(const String& path) {
    return path == "/__ifly/web" || path == "/__ifly/go" ||
           path.startsWith("/__ifly/web/") ||
           path == "/web/gateway" || path == "/web/gateway/";
}

bool localRoute(const String& method, const String& path, const String& query,
                const String& body, bool secure, PortalRoutes::Response& out,
                const String& host, const String& client, const WebProxy::ClientInfo& info) {
    const bool get = method == "GET";
    const bool write = method == "POST" || method == "PUT" || method == "PATCH" ||
                       method == "DELETE" || method == "HEAD";
    if (!get && !write) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.contentType = "application/json";
        out.extraHeader = "Allow: GET, HEAD, POST, PUT, PATCH, DELETE\r\n";
        out.body = R"({"ok":false,"message":"method not allowed"})";
        return true;
    }
    if (isGatewayPath(path)) {
        WebProxy::handleGateway(method, path, query, body, secure, out, host, client, info);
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
        out.body = WebProxy::page(secure, host);
        return true;
    }
    if (WebProxy::matches(path)) {
        WebProxy::handle(method, path, query, body, secure, out, host, client, info);
        return true;
    }
    out.code = 404;
    out.reason = "Not Found";
    out.contentType = "text/plain; charset=utf-8";
    out.body = "Not found";
    return true;
}

}  // namespace CapturePortal
