#pragma once
#include <cstdint>
#include <string_view>
#include <string>
namespace policy {
using std::string_view;
inline std::string session(string_view cookies) {
    std::string token;
    while(!cookies.empty()) {
        auto end=cookies.find(';');
        auto part=cookies.substr(0,end);
        part.remove_prefix(std::min(part.size(),part.find_first_not_of(" \t")));
        if(part.starts_with("sid=")) {
            part.remove_prefix(4);
            if(!token.empty() || part.size()!=32 || part.find_first_not_of("0123456789abcdefABCDEF")!=part.npos) return {};
            token.assign(part);
        }
        if(end==cookies.npos) break;
        cookies.remove_prefix(end+1);
    }
    return token;
}
// Host order. C5 DNAT preserves the peer address. Never use Host alone
// to authorize an upstream socket; reject stale leases and routed WAN traffic.
inline bool lanPeer(uint32_t local,uint32_t peer,uint32_t lease,uint32_t mask) {
    auto privateIp=[](uint32_t a){
        return (a>>24)==10 || (a>>20)==0xac1 || (a>>16)==0xc0a8;
    };
    const uint32_t hosts=~mask;
    return local==0x0a070002 && privateIp(lease) && privateIp(peer) &&
           hosts>=3 && hosts<=0xffffff && !(hosts & (hosts+1)) &&
           (peer&mask)==(lease&mask) && peer!=lease && (peer&hosts) &&
           (peer&hosts)!=hosts && (peer>>2)!=(0x0a070000>>2);
}
inline bool control(string_view p) {
    return p=="/api/c5/connect" || p=="/api/c5/reconnect" || p=="/api/c5/disconnect" ||
           p=="/api/c5/scan" || p=="/api/c5/probe" || p=="/api/ap" || p=="/api/aikey" ||
           p=="/api/credentials" || p=="/api/net/sta" || p=="/api/net/routes" || p=="/api/net/bench" ||
           p=="/api/net/domain" ||
           p=="/api/wifi" || p=="/api/wifi/forget" || p=="/api/scan" ||
           p=="/api/agent/stop" || p=="/api/agent/pause" || p=="/api/agent/approve";
}
inline bool guest(string_view p) {
    return p=="/login" || p=="/api/login" || p=="/api/setup" || p=="/api/session" ||
           p=="/ui.css" || p=="/ui.js" || p=="/shell.js" || p=="/ca.crt";
}
inline bool member(string_view p) {
    return p=="/api/lan" || p=="/api/html" || p=="/api/sessions" || p=="/api/sessions/turns" || p=="/api/events" || p=="/api/monitor" || p=="/monitor/" || p=="/ai/" ||
           p=="/agent" || p=="/agent/" || p=="/api/agent" || p=="/api/agent/state" || p=="/api/agent/reset" ||
           p=="/api/agent/stop" || p=="/api/agent/pause" || p=="/api/agent/approve" ||
           p=="/qr.js" || p=="/favicon.ico" || p=="/temml-0.14.1.js" || p=="/music" || p=="/music/" || p=="/music/local" || p=="/music/local/" ||
           p=="/api/music/status" || p=="/api/music/search" || p=="/api/music/recommendations" ||
           p=="/api/music/playlists" || p=="/api/music/playlist" || p=="/api/music/song" ||
           p=="/api/music/cache" || p=="/api/music/file" ||
           p=="/" || p=="/dashboard" || p=="/index.html" || p=="/ai" || p=="/api/ai" ||
           p=="/chat" || p=="/chat/" || p=="/chat.html" || p=="/api/chat" || p=="/api/logout" ||
           p=="/monitor" || p=="/api/status" || p=="/api/echo" || p=="/p" || p=="/play" || p.starts_with("/play/") ||
           p=="/studio" || p=="/apps" || p=="/api/apps" || p=="/api/apps/errors" ||
           p=="/api/workspace" || p.starts_with("/api/workspace/") ||
           p.starts_with("/api/duel/") || p=="/openui.js" || p=="/copilot.js" || p.starts_with("/p/") ||
           p.starts_with("/a/") || p=="/api/appdata" || p=="/web" || p.starts_with("/web/") ||
           p=="/__ifly/web" || p.starts_with("/__ifly/web/") || p=="/__ifly/go" ||
           p=="/ca.crt" || p.starts_with("/https://") || p.starts_with("/http://") ||
           p.starts_with("/raw/") || p.starts_with("/text/") || p.starts_with("/fresh/");
}
}
