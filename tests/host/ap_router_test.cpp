#include "ap_router.h"
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>

static int checks;
#define CHECK(v) do { ++checks; if (!(v)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#v); std::exit(1); } } while(0)
static std::vector<std::string> calls;
static uint32_t dns[2];
static int failDns=-1;
static bool failEnable,failDisable;
static esp_netif_t ap{1};
static uint32_t ip(const char* value){return inet_addr(value);}
esp_err_t esp_netif_get_ip_info(esp_netif_t* n,esp_netif_ip_info_t* p){CHECK(n==&ap);p->ip.addr=ip("192.168.4.1");p->netmask.addr=ip("255.255.255.0");return ESP_OK;}
esp_err_t esp_netif_dhcps_get_status(esp_netif_t*,esp_netif_dhcp_status_t* s){*s=ESP_NETIF_DHCP_STARTED;return ESP_OK;}
esp_err_t esp_netif_dhcps_stop(esp_netif_t*){calls.emplace_back("stop");return ESP_OK;}
esp_err_t esp_netif_dhcps_start(esp_netif_t*){calls.emplace_back("start");return ESP_OK;}
esp_err_t esp_netif_dhcps_option(esp_netif_t*,int op,int option,void* value,uint32_t size){
    CHECK(op==ESP_NETIF_OP_SET);
    if(option==ESP_NETIF_IP_ADDRESS_LEASE_TIME){CHECK(size==4);CHECK(*(uint32_t*)value==2);calls.emplace_back("lease");}
    else {CHECK(size==1);CHECK(*(uint8_t*)value==1);calls.emplace_back(option==ESP_NETIF_DOMAIN_NAME_SERVER?"dns-option":"router-option");}
    return ESP_OK;
}
esp_err_t esp_netif_set_dns_info(esp_netif_t*,esp_netif_dns_type_t type,esp_netif_dns_info_t* d){
    calls.emplace_back(type==ESP_NETIF_DNS_MAIN?"dns0":"dns1");
    CHECK(d->ip.type==ESP_IPADDR_TYPE_V4);
    if(type==failDns)return ESP_FAIL;
    dns[type]=d->ip.u_addr.ip4.addr;return ESP_OK;
}
esp_err_t esp_netif_napt_enable(esp_netif_t*){calls.emplace_back("enable");return failEnable?ESP_FAIL:ESP_OK;}
esp_err_t esp_netif_napt_disable(esp_netif_t*){calls.emplace_back("disable");return failDisable?ESP_FAIL:ESP_OK;}

static const std::vector<std::string> kStart{"stop","lease","router-option","dns-option","dns0","dns1","start"};

int main(){
    updateApRouter(ip("192.168.1.10"),0,0);CHECK(calls.empty());CHECK(!apRouterEnabled());
    CHECK(startApRouter(nullptr)==ESP_ERR_INVALID_STATE);
    CHECK(startApRouter(&ap)==ESP_OK);
    CHECK(calls==kStart);
    // DNS interception is the default: DHCP must send clients to the S3 so the
    // local resolver sees the query, not to a public resolver learned upstream.
    CHECK(dns[0]==ip("192.168.4.1") && dns[1]==ip("192.168.4.1"));
    CHECK(startApRouter(&ap)==ESP_ERR_INVALID_STATE);
    calls.clear();updateApRouter(0,0,0);CHECK(calls.empty());

    const uint32_t first=ip("192.168.1.10"),second=ip("192.168.1.11");
    updateApRouter(first,ip("192.168.1.1"),ip("9.9.9.9"));
    CHECK(apRouterEnabled());CHECK((calls==std::vector<std::string>{"enable"}));
    CHECK(dns[0]==ip("192.168.4.1") && dns[1]==ip("192.168.4.1"));
    calls.clear();for(int i=0;i<1000;++i)updateApRouter(first,ip("192.168.1.1"),ip("9.9.9.9"));CHECK(calls.empty());
    updateApRouter(first,ip("9.9.9.9"),ip("1.0.0.1"));CHECK(calls.empty()); // upstream resolver changes do not override intercept
    calls.clear();updateApRouter(second,ip("9.9.9.9"),ip("1.0.0.1"));
    CHECK((calls==std::vector<std::string>{"disable","enable"}));
    CHECK(dns[0]==ip("192.168.4.1") && dns[1]==ip("192.168.4.1"));

    // Turning interception off restores the old routable/fallback resolver table.
    calls.clear();setApDnsIntercept(false);
    CHECK((calls==std::vector<std::string>{"dns0","dns1"}));
    CHECK(dns[0]==ip("1.1.1.1") && dns[1]==ip("8.8.8.8"));
    calls.clear();updateApRouter(second,ip("192.168.1.1"),ip("9.9.9.9"));
    CHECK((calls==std::vector<std::string>{"dns0","dns1"}));
    CHECK(dns[0]==ip("192.168.1.1") && dns[1]==ip("9.9.9.9"));
    calls.clear();for(int i=0;i<1000;++i)updateApRouter(second,ip("192.168.1.1"),ip("9.9.9.9"));CHECK(calls.empty());
    updateApRouter(second,ip("9.9.9.9"),ip("1.0.0.1"));CHECK((calls==std::vector<std::string>{"dns0","dns1"}));

    // A failed DNS write must be retried rather than recorded as success.
    calls.clear();failDns=ESP_NETIF_DNS_BACKUP;updateApRouter(second,ip("4.2.2.3"),ip("4.2.2.4"));
    CHECK((calls==std::vector<std::string>{"dns0","dns1"}));
    failDns=-1;calls.clear();updateApRouter(second,ip("4.2.2.3"),ip("4.2.2.4"));CHECK(calls.size()==2);CHECK(dns[1]==ip("4.2.2.4"));

    // Keep legacy DNS filtering when intercept is disabled.
    for(auto bad:{"0.0.0.0","127.0.0.1","224.0.0.1","255.255.255.255","169.254.1.1","192.168.4.1","192.168.4.254","10.7.0.1","10.7.0.2"}){
        updateApRouter(second,ip(bad),0);CHECK(dns[0]==ip("1.1.1.1"));CHECK(dns[1]==ip("8.8.8.8"));
    }
    updateApRouter(second,0,ip("9.9.9.9"));CHECK(dns[0]==ip("9.9.9.9") && dns[1]==ip("8.8.8.8"));
    updateApRouter(second,ip("8.8.8.8"),ip("8.8.8.8"));CHECK(dns[0]==ip("8.8.8.8") && dns[1]==ip("1.1.1.1"));

    // Disconnect withdraws NAPT; a failed disable is retried. DNS stays at the
    // last advertised value until the operator switches interception on again.
    calls.clear();failDisable=true;updateApRouter(0,0,0);CHECK(apRouterEnabled());CHECK(calls.size()==1);
    failDisable=false;calls.clear();updateApRouter(0,0,0);CHECK(!apRouterEnabled());CHECK((calls==std::vector<std::string>{"disable"}));
    CHECK(dns[0]==ip("8.8.8.8") && dns[1]==ip("1.1.1.1"));
    calls.clear();setApDnsIntercept(true);CHECK((calls==std::vector<std::string>{"dns0","dns1"}));
    CHECK(dns[0]==ip("192.168.4.1") && dns[1]==ip("192.168.4.1"));
    calls.clear();updateApRouter(0,0,0);CHECK(calls.empty());

    failEnable=true;updateApRouter(second,0,0);CHECK(!apRouterEnabled());failEnable=false;
    calls.clear();updateApRouter(second,0,0);CHECK(apRouterEnabled());CHECK((calls==std::vector<std::string>{"enable"}));
    std::printf("ap_router: %d checks passed\n",checks);
}
