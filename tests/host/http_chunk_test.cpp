#include "http_chunk_core.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <random>
static int checks;
static int decode(const std::string& wire,size_t step,std::string& out,bool inplace=false){
    http_chunk_t state;http_chunk_init(&state);int result=0;
    for(size_t at=0;at<wire.size();){
        std::string input=wire.substr(at,step);at+=input.size();
        size_t pos=0,output=0;
        while(pos<input.size()){
            size_t used,n;const uint8_t* data;
            result=http_chunk_read(&state,(const uint8_t*)input.data()+pos,input.size()-pos,&used,&data,&n);
            assert(used<=input.size()-pos);pos+=used;
            if(n){
                if(inplace){memmove(input.data()+output,data,n);output+=n;}
                else out.append((const char*)data,n);
            }
            if(result<0 || result==2)break;
            assert(used>0);
        }
        if(inplace)out.append(input.data(),output);
        if(result<0 || result==2)break;
    }
    ++checks;return result;
}
int main(){
    const std::string body="data: {\"t\":\"text\",\"d\":\"你好😀\"}\n\n";
    for(size_t size=1;size<=body.size();++size){
        std::string wire;
        for(size_t p=0;p<body.size();p+=size){
            auto part=body.substr(p,size);char head[48];
            snprintf(head,sizeof head,"%zx;ext=value\r\n",part.size());
            wire+=head+part+"\r\n";
        }
        wire+="0\r\nX-Trailer: ok\r\n\r\n";
        for(size_t step=1;step<=wire.size();++step){
            std::string out;assert(decode(wire,step,out)==2 && out==body);
            out.clear();assert(decode(wire,step,out,true)==2 && out==body);
        }
    }
    for(auto bad:{"z\r\n","-1\r\n","\r\n","1\nx","1\r\nx!","0\r\n\n","100000000000000000000000000000000\r\n"}){
        std::string out;assert(decode(bad,1,out)==-1);
    }
    for(auto shortRead:{"1\r","1\r\n","1\r\nx","1\r\nx\r","0\r\n","0\r\n\r"}){
        std::string out;assert(decode(shortRead,1,out)!=2);
    }
    std::string out;
    assert(decode(std::string(1025,'f'),1,out)==-1);
    std::mt19937 rng(42);
    for(int i=0;i<2000;++i){
        std::string input;for(unsigned j=0,n=rng()%200;j<n;++j)input+=char(rng());
        out.clear();decode(input,1+rng()%17,out,true);
    }
    printf("PASS http_chunk (%d cases, all HTTP/TLS split positions and in-place decode)\n",checks);
}
