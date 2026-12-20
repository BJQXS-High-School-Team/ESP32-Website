#include "http_range_core.h"
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <string>
int main(){
    size_t from,to;int count=0;
    auto valid=[&](const char* h,size_t expectedFrom,size_t expectedTo,int code=1){
        assert(http_range_parse(h,100,&from,&to)==code);assert(from==expectedFrom && to==expectedTo);++count;
    };
    valid(nullptr,0,99,0);valid("",0,99,0);valid("bytes=0-",0,99);
    valid("bytes=0-0",0,0);valid("bytes=90-1000",90,99);
    valid("bytes=-1",99,99);valid("bytes=-1000",0,99);valid("bytes=99-",99,99);
    for(auto bad:{"bytes=","bytes=-","bytes=-0","bytes=100-","bytes=8-7","bytes=0-1,2-3","bytes=+1-2","bytes=0-2x","bytes=1--2","bytes= 1-2","Bytes=0-1","bytes=9999999999999999999999999-"}){
        assert(http_range_parse(bad,100,&from,&to)==-1);++count;
    }
    assert(http_range_parse("bytes=0-",0,&from,&to)==-1);++count;
    for(size_t i=0;i<100;++i)for(size_t j=i;j<100;++j){
        auto header="bytes="+std::to_string(i)+"-"+std::to_string(j);
        valid(header.c_str(),i,j);
    }
    printf("PASS http_range (%d cases)\n",count);
}
