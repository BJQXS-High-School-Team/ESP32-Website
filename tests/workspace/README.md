# Host and browser checks

Use a disposable Linux test environment. From the repository root, place the compatibility client under ../Blackmi-os/client. The host renderer stubs the admin identity, SDK config and escaping for constant fixture values only. The HTTP server binds loopback only and supplies synthetic board responses.

```sh
python tools/gen_builtin_games.py
python tests/workspace/store_test.py
g++ -std=c++20 -Ifirmware/s3/main tests/workspace/pairing_test.cpp -o /tmp/room-test
/tmp/room-test
g++ -std=c++20 -fPIC -shared -Ifirmware/s3/main tests/workspace/bridge.cpp -o /tmp/lan.so
bash tests/workspace/render.sh
python tests/workspace/serve.py
```

For reproduction, use an isolated legacy browser without personal data, restrict tests to loopback, and stop the fixture server after use. The Chromium 80 tests use puppeteer-core 2.1.1 and the decompressed Linux executable from chrome-aws-lambda 2.1.1. The separate rtc.py experiment uses installed modern Chromium with Playwright and can fail on environments with no ICE candidates. The older before80.js uses /tmp/www-before rendered with the baseline sources instead of /tmp/www.

```sh
mkdir -p /tmp/ws-shots
cd /tmp
npm install puppeteer-core@2.1.1 chrome-aws-lambda@2.1.1
node -e 'require("fs").writeFileSync("c80",require("zlib").brotliDecompressSync(require("fs").readFileSync("node_modules/chrome-aws-lambda/bin/chromium.br")),{mode:0o755})'
cd -
export NODE_PATH=/tmp/node_modules
node tests/workspace/ui80.js /tmp/ws-shots
node tests/workspace/library80.js
node tests/workspace/stream80.js
node tests/workspace/blackmi80.js /tmp/ws-shots
for n in 2 4 6; do
  node tests/workspace/rtc80.js chat25 "$n"
  node tests/workspace/rtc80.js game321 "$n"
done
```

Tests permit local WebRTC loopback and disable local address hiding for the test process. They do not establish Wi-Fi reachability. No WebRTC descriptions are written to logs.
