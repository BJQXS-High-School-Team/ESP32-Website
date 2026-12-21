#include "lan_signal.h"
#include <cassert>
#include <iostream>
int main(){
    LanSignal broker;
    unsigned now=100;
    auto send=[&](int user,char secret,std::string op,std::string suffix="|",std::string kind="game321"){
        return broker.run(op+"|"+kind+"|"+std::string(32,secret)+"|123456abcdef|"+suffix,user,now);
    };
    assert(send(-1,'a',"create")=="invalid");
    assert(send(1,'a',"create")=="ok");
    assert(send(2,'a',"poll")=="gone");
    assert(send(1,'b',"list","|","chat25")=="rooms");
    for(char key='b';key<='f';key++)assert(send(1,key,"join")=="ok");
    assert(send(1,'0',"join")=="full");
    assert(send(1,'a',"poll")=="join|1");
    assert(send(1,'a',"offer","1|"+std::string(18001,'X'))=="invalid");
    assert(send(1,'a',"offer","1|first")=="ok");
    assert(send(1,'b',"poll")=="offer|1|first");
    assert(send(1,'c',"poll")=="wait");
    assert(send(1,'c',"answer","1|wrong")=="invalid");
    assert(send(1,'b',"answer","1|right")=="ok");
    assert(send(1,'a',"poll")=="answer|1|right");
    assert(send(1,'a',"done","1|")=="ok");
    assert(send(1,'a',"poll")=="join|2");
    assert(send(1,'a',"offer","1|wrong")=="stale");
    now+=31000;
    assert(send(1,'a',"poll")=="wait");
    now+=46000;
    broker.expire(now);
    assert(send(1,'a',"poll")=="gone");
    std::cout<<"PASS identity, protocol, queue cap, stale transactions, isolation, expiry\n";
}
