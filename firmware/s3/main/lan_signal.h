#pragma once
#include <string>
#include <string_view>
#include <mutex>
#include <cstdint>

// The WebRTC protocols each allow one outstanding host invitation. Queue
// joiners separately, then expose only the head transaction to the host.
class LanSignal {
    using S=std::string;
    using V=std::string_view;
    struct Peer {
        S key;
        uint32_t last=0;
        int user=-1;
        bool owns(V secret,int who)const{return user==who&&key==secret;}
    };
    struct Pair {
        Peer guest;
        uint32_t id=0,submitted=0;
        S code;
        bool answered=false;
    };
    struct Room {
        Peer host;
        S name,kind;
        Pair queue[5];
    } rooms[4];
    std::mutex guard;
    uint32_t serial=0;
    void sweep(uint32_t now){
        for(auto& r:rooms){
            if(r.host.user<0)continue;
            if(now-r.host.last>45000){r=Room{};continue;}
            for(auto& p:r.queue)
                if(p.id&&(now-p.guest.last>30000||(!p.code.empty()&&now-p.submitted>35000)))p=Pair{};
        }
    }
    static bool hex(V v,size_t n){return v.size()==n&&v.find_first_not_of("0123456789abcdef")==V::npos;}
public:
    void expire(uint32_t now){std::lock_guard lock(guard);sweep(now);}
    // op|protocol|private client capability|public room|transaction|code
    S run(V input,int user,uint32_t now){
        V fields[5];
        for(auto& field:fields){
            size_t i=input.find('|');
            if(i==V::npos)return "invalid";
            field=input.substr(0,i);
            input.remove_prefix(i+1);
        }
        auto [op,kind,key,name,id]=fields;
        if(user<0||!hex(key,32)||(kind!="chat25"&&kind!="game321")||input.size()>18000)return "invalid";
        std::lock_guard lock(guard);
        sweep(now);
        Room* room=nullptr;
        Room* empty=nullptr;
        S list="rooms";
        for(auto& r:rooms){
            if(r.host.user<0){empty=&r;continue;}
            if(r.kind!=kind)continue;
            if(r.name==name)room=&r;
            if(op=="list")list+="|"+r.name;
        }
        if(op=="list")return list;
        if(!hex(name,12))return "invalid";
        if(op=="create"&&!room){
            if(!empty)return "full";
            empty->host={S(key),now,user};empty->name=name;empty->kind=kind;
            return "ok";
        }
        if(!room)return "gone";
        auto& r=*room;
        bool host=r.host.owns(key,user);
        Pair* first=nullptr;
        Pair* mine=nullptr;
        Pair* free=nullptr;
        for(auto& p:r.queue){
            if(!p.id){free=&p;continue;}
            if(!first||p.id<first->id)first=&p;
            if(p.guest.owns(key,user))mine=&p;
        }
        if(host){
            r.host.last=now;
            if(op=="leave"){r=Room{};return "ok";}
            if(op=="create")return "ok";
            if(!first)return "wait";
            auto& p=*first;
            S tag=std::to_string(p.id);
            if(op=="poll"){
                if(p.answered)return "answer|"+tag+"|"+p.code;
                return (p.code.empty()?"join|":"wait|")+tag;
            }
            if(id!=tag)return "stale";
            if(op=="done"){p=Pair{};return "ok";}
            if(op=="offer"&&!input.empty()&&p.code.empty()){
                p.code=input;p.submitted=now;return "ok";
            }
            return "invalid";
        }
        if(op=="join"&&!mine){
            if(!free)return "full";
            free->guest={S(key),now,user};
            free->id=++serial;
            return "ok";
        }
        if(!mine)return "gone";
        auto& p=*mine;
        p.guest.last=now;
        if(op=="leave"){p=Pair{};return "ok";}
        if(op=="join")return "ok";
        S tag=std::to_string(p.id);
        if(op=="poll")return p.answered||p.code.empty()?"wait":"offer|"+tag+"|"+p.code;
        if(op=="answer"&&id==tag&&!input.empty()&&!p.code.empty()&&!p.answered){
            p.code=input;p.answered=true;p.submitted=now;return "ok";
        }
        return "invalid";
    }
};
