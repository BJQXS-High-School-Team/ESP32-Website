mkdir -p /tmp/www
g++ -DNATIVE_TEXT_HOST_TEST -std=c++20 -Itests/workspace -Iinclude -Iprotocol tests/workspace/site.cpp src/{DesktopPage,UiKit,UiRuntime,AiPage,StudioPage,AppsPage,PlayPage,BuiltinGames}.cpp -o /tmp/ws-render && /tmp/ws-render
