#include <ctime>
#pragma once
#include <string>
#include <type_traits>
#include <cstring>
#include <strings.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstdint>
#define F(x) x
#define PROGMEM
class __FlashStringHelper;
constexpr int HEX=16;
// Small strings stay inline. Larger buffers follow IDF's malloc/PSRAM threshold.
class String {
    std::string s;
public:
    String() = default;
    String(const char* p):s(p?p:""){}
    String(const char* p,size_t n):s(p,n){}
    String(std::string p):s(std::move(p)){}
    explicit String(char c):s(1,c){}
    template<class T, std::enable_if_t<std::is_integral_v<T>,int> = 0>
    explicit String(T x,int base=10){
        if(base==10) s=std::to_string(x);
        else {char b[32];snprintf(b,sizeof b,"%llx",(unsigned long long)x);s=b;}
    }
    explicit String(double x,int digits=2){char b[64]; snprintf(b,sizeof b,"%.*f",digits,x);s=b;}
    bool reserve(size_t n){s.reserve(n);return s.capacity()>=n;}
    void resize(size_t n){s.resize(n);}
    char* data(){return s.data();}
    const char* c_str()const{return s.c_str();}
    bool isEmpty()const{return s.empty();}
    size_t length()const{return s.size();}
    void clear(){s.clear();}
    char operator[](size_t i)const{return i<s.size()?s[i]:0;}
    char& operator[](size_t i){return s[i];}
    char charAt(size_t i)const{return (*this)[i];}
    void setCharAt(size_t i,char c){if(i<s.size())s[i]=c;}
    String substring(size_t a,size_t b=std::string::npos)const{
        if(b<a) std::swap(a,b);
        return a<s.size()?String(s.substr(a,b-a)):String();
    }
    void remove(size_t a,size_t n=std::string::npos){if(a<s.size())s.erase(a,n);}
    int indexOf(char c,size_t a=0)const{return int(s.find(c,a));}
    int indexOf(const String& p,size_t a=0)const{return int(s.find(p.s,a));}
    int lastIndexOf(char c,size_t a=std::string::npos)const{return int(s.rfind(c,a));}
    int lastIndexOf(const String& p,size_t a=std::string::npos)const{return int(s.rfind(p.s,a));}
    bool startsWith(const String& p,size_t a=0)const{return a<=s.size() && s.compare(a,p.length(),p.s)==0;}
    bool endsWith(const String& p)const{return s.size()>=p.length() && startsWith(p,s.size()-p.length());}
    bool equalsIgnoreCase(const String& p)const{return strcasecmp(c_str(),p.c_str())==0;}
    bool equals(const String& p)const{return s==p.s;}
    void trim(){auto a=s.find_first_not_of(" \r\n\t");if(a==s.npos){s.clear();return;}s.erase(s.find_last_not_of(" \r\n\t")+1);s.erase(0,a);}
    void toLowerCase(){for(char& c:s)c=tolower((unsigned char)c);}
    void toUpperCase(){for(char& c:s)c=toupper((unsigned char)c);}
    void replace(char a,char b){std::replace(s.begin(),s.end(),a,b);}
    void replace(const String& a,const String& b){
        if(a.isEmpty())return;
        for(size_t pos=0;(pos=s.find(a.s,pos))!=s.npos;pos+=b.length())s.replace(pos,a.length(),b.s);
    }
    long toInt()const{return strtol(c_str(),nullptr,10);}
    double toDouble()const{return strtod(c_str(),nullptr);}
    void toCharArray(char* out,size_t cap)const{if(cap){size_t n=s.copy(out,cap-1);out[n]=0;}}
    bool concat(const char* p,size_t n){s.append(p,n);return true;}
    bool concat(const String& p){s+=p.s;return true;}
    String& operator+=(const char* p){if(p)s+=p;return *this;}
    String& operator+=(char c){s+=c;return *this;}
    String& operator+=(const String& p){s+=p.s;return *this;}
    template<class T> requires std::is_arithmetic_v<T> String& operator+=(T n){return *this+=String(n);}
    template<class T> friend String operator+(String a,const T& b){a+=b;return a;}
    friend String operator+(const char* a,const String& b){String x(a);x+=b;return x;}
    friend bool operator==(const String& a,const String& b){return a.s==b.s;}
    friend bool operator<(const String& a,const String& b){return a.s<b.s;}
};
#ifndef NATIVE_TEXT_HOST_TEST
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
inline uint32_t micros(){return uint32_t(esp_timer_get_time());}
inline uint32_t millis(){return uint32_t(esp_timer_get_time()/1000);}
inline void delay(uint32_t ms){vTaskDelay(pdMS_TO_TICKS(ms));}
inline void* ps_malloc(size_t n){return heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);}
inline void* ps_calloc(size_t n,size_t size){return heap_caps_calloc(n,size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);}
inline bool psramFound(){return heap_caps_get_total_size(MALLOC_CAP_SPIRAM)>0;}
#endif
