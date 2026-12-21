#include "UserService.h"
#include "DesktopPage.h"
#include "UiKit.h"
#include "UiRuntime.h"
#include "AiPage.h"
#include "StudioPage.h"
#include "AppsPage.h"
#include "PlayPage.h"
#include <fstream>
int UserService::currentUser(){return 0;}
auth_role_t UserService::role(int){return AUTH_ROLE_ADMIN;}
void save(std::string name,String s){std::ofstream("/tmp/www/"+name)<<s.c_str();}
int main(){
save("index.html",DesktopPage::html(true));save("ui.css",UiKit::css());save("shell.js",UiKit::script());save("ui.js",UiRuntime::script());
save("ai",AiPage::html("192.168.4.1","ESP"));save("studio",StudioPage::html(""));save("apps",AppsPage::html(""));
save("play",PlayPage::hub(*BuiltinGames::find("arcade")));
for(size_t i=0;i<BuiltinGames::count();++i){auto& g=BuiltinGames::at(i);save(g.name,PlayPage::frame(g));save(std::string(g.name)+".raw",g.html);}
}
