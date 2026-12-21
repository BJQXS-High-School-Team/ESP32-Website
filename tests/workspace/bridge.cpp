#include "lan_signal.h"
static LanSignal server;
extern "C" const char* run(const char* query,int user,unsigned now){
    static thread_local std::string result;
    result=server.run(query,user,now);
    return result.c_str();
}
