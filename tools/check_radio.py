"""Gate the application component, excluding unused ESP-IDF library implementations."""
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def require(value, message):
    if not value:
        raise SystemExit('Radio policy: ' + message)


def verify(build):
    build = build.resolve()
    db = json.loads((build / 'compile_commands.json').read_text(encoding='utf-8'))
    units = [x for x in db if '__idf_main.dir' in x.get('output', x['command'])]
    require(units, 'no application units found')
    config = json.loads((build / 'config/sdkconfig.json').read_text(encoding='utf-8'))
    target = config['IDF_TARGET']
    require(target in ('esp32s3', 'esp32c5'), target)
    family = 'xtensa-esp32s3-elf' if target == 'esp32s3' else 'riscv32-esp-elf'
    compiler = re.search(r'^(?:"?)(.+?' + family + r'-(?:gcc|g\+\+)(?:\.exe)?)', units[0]['command'])
    require(compiler, 'cross compiler not found')
    cc = Path(compiler.group(1))
    nm = cc.with_name(family + '-nm' + cc.suffix)
    symbols = subprocess.check_output([nm, '-u', build / 'esp-idf/main/libmain.a'], text=True)
    refs = set(re.findall(r'\bU\s+(\w+)', symbols))
    files = [Path(u['file']) for u in units if Path(u['file']).suffix in ('.c', '.cpp')]
    code = '\n'.join(p.read_text(encoding='utf-8') for p in files)
    modes = re.findall(r'\besp_wifi_set_mode\s*\(\s*(\w+)\s*\)', code)
    sta = {'esp_wifi_connect', 'esp_wifi_disconnect', 'esp_netif_create_default_wifi_sta'}
    ap = {'esp_netif_create_default_wifi_ap', 'esp_wifi_ap_get_sta_list'}
    require('esp_wifi_set_mode' in refs, 'missing mode selection')
    if target == 'esp32s3':
        # S3 keeps the AP and its C5-backed NAPT, and may additionally join a
        # second Wi-Fi as the opt-in STA egress used by RoutePolicy.  This is
        # not the old AP-only build: the AP must remain present, the STA is
        # explicitly allowed, and binding policy must be compiled in.
        require(modes == ['WIFI_MODE_APSTA'] and ap <= refs, 'S3 must keep AP and expose opt-in STA')
        require(sta <= refs, 'S3 STA egress wiring incomplete')
        require(config['LWIP_IP_FORWARD'] and config['LWIP_IPV4_NAPT'] and config['LWIP_TCPIP_CORE_LOCKING'], 'S3 requires AP routing, NAT and core locking')
        require({'esp_netif_napt_enable', 'esp_netif_napt_disable', 'esp_netif_dhcps_option', 'esp_netif_set_dns_info'} <= refs, 'missing AP internet or DHCP DNS path')
        require(not config.get('LWIP_IPV4_NAPT_PORTMAP'), 'S3 inbound port mapping enabled')
        require({'C5Link.cpp', 'C5Netif.cpp', 'link_service.cpp'} <= {x.name for x in files}, 'missing SDIO')
        require('netif_set_default' in refs and 'dns_setserver' in refs, 'missing lease path')
        require('C5_SDIO_PCB=1' in units[0]['command'], 'missing C5 PCB target flag')
        names = {p.name for p in files}
        require({'CaptureDns.cpp', 'TlsSniffer.cpp', 'TlsPortal.cpp', 'WebProxy.cpp', 'RoutePolicy.cpp', 'sta_egress.cpp'} <= names,
                'capture/proxy or dual-egress implementation missing')
        route_text = next(p.read_text(encoding='utf-8') for p in files if p.name == 'RoutePolicy.cpp')
        require('SO_BINDTODEVICE' in route_text and 'staEgressBindSocket' in route_text, 'egress interface binding missing')
    else:
        require(modes == ['WIFI_MODE_STA'] and sta <= refs and not refs & ap, 'C5 must own station')
        require(config['LWIP_IP_FORWARD'] and config['LWIP_IPV4_NAPT'], 'C5 requires routing and NAT')
        require(config.get('LWIP_IPV4_NAPT_PORTMAP') and {'ip_portmap_add','ip_portmap_remove'} <= refs, 'missing C5 portal mapping')
        require('ip_napt_enable_netif' in refs and 'esp_wifi_internal_reg_rxcb' not in refs, 'invalid Wi-Fi RX ownership')
        require('tcp_relay_start' not in refs and 'port_forward_start' not in refs, 'inbound relay enabled')
    print(f'PASS {target} {modes[0]}: {len(files)} application sources and libmain.a')


if __name__ == '__main__':
    for path in sys.argv[1:] or ['firmware/s3/build', 'firmware/c5/build']:
        verify(Path(path))
