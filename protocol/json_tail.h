#pragma once
#include <stddef.h>
#include <stdbool.h>

// Comma-separated complete JSON objects, without an enclosing array.
// Return the oldest object boundary whose remaining bytes fit budget. Braces
// inside escaped strings and nested values are never treated as boundaries.
// Malformed/truncated input and an oversized newest object yield an empty tail.
static inline size_t json_object_tail_start(const char* text,size_t len,size_t budget) {
    if(!text)return len;
    const size_t floor=len>budget?len-budget:0;
    size_t first=len,depth=0;
    bool quoted=false,escape=false;
    for(size_t i=0;i<len;++i){
        const char c=text[i];
        if(quoted){
            if(escape)escape=false;
            else if(c=='\\')escape=true;
            else if(c=='"')quoted=false;
        }else if(c=='"')quoted=true;
        else if(c=='{'){
            if(depth==0 && i>=floor && first==len)first=i;
            ++depth;
        }else if(c=='}'){
            if(!depth)return len;
            --depth;
        }
    }
    return (quoted || depth)?len:first;
}
