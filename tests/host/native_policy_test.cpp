#include "policy.h"
#include <cassert>
#include <cstdio>
int main(){
    const std::string token(32,'a');
    assert(policy::session("foo=x; sid="+token+"; bar=y")==token);
    assert(policy::session("sid="+token+"; sid="+token).empty());
    assert(policy::session("sid=bad").empty());
    assert(policy::session("sid="+std::string(32,'g')).empty());
    assert(policy::guest("/api/setup"));
    assert(!policy::guest("/api/music/file"));
    assert(policy::member("/api/music/file"));
    assert(policy::member("/agent"));
    assert(policy::member("/api/agent"));
    assert(policy::member("/api/agent/state"));
    assert(policy::member("/api/agent/approve"));
    assert(policy::member("/music/local"));
    assert(!policy::member("/api/music/cookie"));
    assert(!policy::member("/api/music/login"));
    assert(!policy::member("/api/users"));
    assert(!policy::member("/api/ota"));
    constexpr uint32_t s3=0x0a070002, c5=0xc0a80141, pc=0xc0a80132, mask=0xffffff00;
    assert(policy::lanPeer(s3,pc,c5,mask));
    assert(!policy::lanPeer(s3,pc,c5,0));
    assert(!policy::lanPeer(s3,pc,c5,0xff00ff00));
    assert(!policy::lanPeer(s3,0xc0a80212,c5,mask));
    assert(!policy::lanPeer(s3,0xc0a801ff,c5,mask));
    assert(!policy::lanPeer(s3,0x08080808,c5,mask));
    assert(!policy::lanPeer(s3,pc,0,mask));
    assert(!policy::lanPeer(c5,pc,c5,mask));
    assert(policy::control("/api/net/sta") && policy::control("/api/wifi"));
    assert(policy::control("/api/agent/approve") && policy::control("/api/c5/connect"));
    assert(!policy::control("/api/agent") && !policy::control("/api/net/probe"));
    assert(policy::control("/api/net/bench"));
    puts("PASS native_policy (24 cases)");
}
