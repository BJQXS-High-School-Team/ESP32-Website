# esp32.zuoqirun.top - live server audit (READ-ONLY)

Audit date: 2026-12-06 (Asia/Shanghai). Host: `ser8-home` / 192.168.1.60, Ubuntu, root.
Every command below was read-only. No service was restarted, no file on the server was written.

## 1. nginx vhost esp32.zuoqirun.top.conf (full contents) + unit file

```
===== VHOST: esp32.zuoqirun.top.conf =====
     1	server
     2	{
     3	    listen 80;
     4	    listen [::]:80;
     5	    server_name esp32.zuoqirun.top;
     6	
     7	    root /www/wwwroot/esp32;
     8	    index index.html;
     9	    charset utf-8;
    10	
    11	    #CERT-APPLY-CHECK--START
    12	    # 用于SSL证书申请时的文件验证相关配置 -- 请勿删除
    13	    include /www/server/panel/vhost/nginx/well-known/esp32.zuoqirun.top.conf;
    14	    #CERT-APPLY-CHECK--END
    15	    include /www/server/panel/vhost/nginx/extension/esp32.zuoqirun.top/*.conf;
    16	
    17	    access_log  /www/wwwlogs/esp32.zuoqirun.top.log;
    18	    error_log   /www/wwwlogs/esp32.zuoqirun.top.error.log;
    19	
    20	    client_max_body_size 8m;
    21	
    22	    # ---- OTA：固件上传（最大 8 MB）单独放开 body 限制 ----
    23	    location = /api/fw {
    24	        proxy_pass http://127.0.0.1:8093/api/fw;
    25	        proxy_http_version 1.1;
    26	        proxy_set_header Host $host;
    27	        proxy_set_header X-Real-IP $remote_addr;
    28	        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
    29	        proxy_set_header X-Forwarded-Proto $scheme;
    30	        proxy_connect_timeout 10s;
    31	        proxy_read_timeout 120s;
    32	        proxy_send_timeout 120s;
    33	        # 注意：不要开 proxy_request_buffering off —— 经 EdgeOne 上传时请求体会被
    34	        # 转成 chunked/慢速流，后端按 Content-Length 读会读不满而提前 400、客户端挂死。
    35	        # 让 nginx 先完整收完再转发（带正确的 Content-Length）。
    36	        proxy_request_buffering on;
    37	        proxy_buffering off;
    38	        client_max_body_size 9m;
    39	        add_header Cache-Control "no-store" always;
    40	    }
    41	
    42	    # ---- OTA：app 镜像发布（上限 3 MB，nginx 放宽到 4m）----
    43	    location = /api/fw/publish {
    44	        proxy_pass http://127.0.0.1:8093/api/fw/publish;
    45	        proxy_http_version 1.1;
    46	        proxy_set_header Host $host;
    47	        proxy_set_header X-Real-IP $remote_addr;
    48	        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
    49	        proxy_set_header X-Forwarded-Proto $scheme;
    50	        proxy_connect_timeout 10s;
    51	        proxy_read_timeout 180s;
    52	        proxy_send_timeout 180s;
    53	        proxy_request_buffering on;
    54	        client_max_body_size 4m;
    55	        add_header Cache-Control "no-store" always;
    56	    }
    57	
    58	    # ---- 板子 API：/api/ 与 /healthz 全部反代到 127.0.0.1:8093 ----
    59	    location ^~ /api/ {
    60	        proxy_pass http://127.0.0.1:8093;
    61	        proxy_http_version 1.1;
    62	        proxy_set_header Host $host;
    63	        proxy_set_header X-Real-IP $remote_addr;
    64	        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
    65	        proxy_set_header X-Forwarded-Proto $scheme;
    66	        proxy_connect_timeout 10s;
    67	        proxy_read_timeout 30s;
    68	        proxy_send_timeout 30s;
    69	        proxy_buffering off;
    70	        client_max_body_size 1m;
    71	        add_header Cache-Control "no-store" always;
    72	    }
    73	
    74	    location = /healthz {
    75	        proxy_pass http://127.0.0.1:8093/healthz;
    76	        proxy_http_version 1.1;
    77	        proxy_set_header Host $host;
    78	        proxy_set_header X-Real-IP $remote_addr;
    79	        access_log off;
    80	        add_header Cache-Control "no-store" always;
    81	    }
    82	
    83	    # 首页不缓存，改版立刻生效
    84	    location = /index.html {
    85	        add_header Cache-Control "public, max-age=0, must-revalidate" always;
    86	        try_files $uri =404;
    87	    }
    88	
    89	    # ---- 公开网页：/p/<name> 直接读 /opt/esp32-pages/pages/<name>.html（不需要 key）----
    90	    # 说明：alias + 正则；alias 不吃 try_files 的回落，文件不存在时 nginx 自己回 404，
    91	    # 所以这里绝不能把未知路径落到 index.html。
    92	    # /p/<name>.html —— 带后缀原样映射
    93	    location ~ "^/p/([a-z0-9._-]{1,24}\.html)$" {
    94	        alias /opt/esp32-pages/pages/$1;
    95	        default_type text/html;
    96	        charset utf-8;
    97	        add_header Cache-Control "no-cache" always;
    98	        add_header X-Content-Type-Options "nosniff" always;
    99	    }
   100	
   101	    # /p/<name> —— 补 .html 后映射
   102	    location ~ "^/p/([a-z0-9._-]{1,24})$" {
   103	        alias /opt/esp32-pages/pages/$1.html;
   104	        default_type text/html;
   105	        charset utf-8;
   106	        add_header Cache-Control "no-cache" always;
   107	        add_header X-Content-Type-Options "nosniff" always;
   108	    }
   109	
   110	    # /p/ —— 目录列表
   111	    location = /p/ {
   112	        alias /opt/esp32-pages/pages/;
   113	        autoindex on;
   114	        autoindex_exact_size off;
   115	        autoindex_localtime on;
   116	        default_type text/html;
   117	        charset utf-8;
   118	        add_header Cache-Control "no-cache" always;
   119	    }
   120	
   121	    # /p/ 下其余名字（大写、路径穿越、非法字符）：真 404，不回落首页
   122	    location /p/ {
   123	        return 404;
   124	    }
   125	
   126	    # ---- OTA 固件公开下载：/fw/<env>/<version>.bin（不需要 key）----
   127	    location ^~ /fw/ {
   128	        alias /opt/esp32-fw/;
   129	        autoindex on;
   130	        autoindex_exact_size off;
   131	        autoindex_localtime on;
   132	        default_type application/octet-stream;
   133	        gzip off;                 # 固件必须是原始字节 + Content-Length，板子不吃 chunked/gzip
   134	        add_header Accept-Ranges bytes always;
   135	        add_header Cache-Control "public, max-age=300" always;
   136	        add_header X-Content-Type-Options "nosniff" always;
   137	    }
   138	
   139	    location / {
   140	        try_files $uri $uri/ /index.html;
   141	        add_header Cache-Control "public, max-age=0, must-revalidate" always;
   142	    }
   143	
   144	    # 隐藏文件
   145	    location ~* (\.user\.ini|\.htaccess|\.htpasswd|\.env.*|\.DS_Store|\.gitignore|\.gitattributes|README\.md|composer\.(json|lock)|package(-lock)?\.json|\.\w+~|\.swp|\.bak(up)?|\.old|\.tmp|\.log)$
   146	    {
   147	        return 404;
   148	    }
   149	    location ~ /\.(?!well-known) { deny all; }
   150	}
===== UNIT: esp32-pages.service =====
# /etc/systemd/system/esp32-pages.service
[Unit]
Description=ESP32 page relay + search backend (127.0.0.1:8093)
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=zuoqirun
Group=zuoqirun
WorkingDirectory=/opt/esp32-pages
ExecStart=/usr/bin/python3 /opt/esp32-pages/app.py
Restart=always
RestartSec=2
Environment=PYTHONUNBUFFERED=1
NoNewPrivileges=true
PrivateTmp=true

[Install]
WantedBy=multi-user.target
===== UNIT STATUS =====
FragmentPath=/etc/systemd/system/esp32-pages.service
Restart=always
MainPID=4189893
ExecStart={ path=/usr/bin/python3 ; argv[]=/usr/bin/python3 /opt/esp32-pages/app.py ; ignore_errors=no ; start_time=[n/a] ; stop_time=[n/a] ; pid=0 ; code=(null) ; status=0/0 }
Environment=PYTHONUNBUFFERED=1
WorkingDirectory=/opt/esp32-pages
User=zuoqirun
Group=zuoqirun
===== PROCESS TREE for 8093 =====
pid=4189893
    PID    PPID USER         ELAPSED CMD
4189893       1 zuoqirun  2-14:01:01 /usr/bin/python3 /opt/esp32-pages/app.py
--- cwd ---
lrwxrwxrwx 1 zuoqirun zuoqirun 0 Dec  6 19:30 /proc/4189893/cwd -> /opt/esp32-pages
--- exe ---
lrwxrwxrwx 1 zuoqirun zuoqirun 0 Dec  4 06:05 /proc/4189893/exe -> /usr/bin/python3.14
--- cmdline ---
/usr/bin/python3 /opt/esp32-pages/app.py 
--- environ (filtered) ---
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/snap/bin
HOME=/home/zuoqirun
===== ALL VHOST server_name / proxy_pass / root =====
ssh : bash: line 24: syntax error: unexpected end of file from `for' command on line 20
所在位置 行:29 字符: 33
+ ... .sh" -Raw | ssh -o StrictHostKeyChecking=accept-new -o PreferredAuthe ...
+                 ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
    + CategoryInfo          : NotSpecified: (bash: line 24: ...mand on line 20:String) [], RemoteException
    + FullyQualifiedErrorId : NativeCommandError
```

## 2. Ports & running systemd units

```
===== SSHD PUBKEY SETTINGS =====
/etc/ssh/sshd_config:PubkeyAuthentication no
/etc/ssh/sshd_config:PasswordAuthentication yes
/etc/ssh/sshd_config:PermitRootLogin yes
/etc/ssh/sshd_config.d/50-cloud-init.conf:PasswordAuthentication yes
===== VHOST DIR LISTING =====
total 196
drw-------  6 root root 4096 Dec  5 21:08 .
drw------- 14 root root 4096 Sep 24 00:30 ..
-rw-------  1 root root  119 Sep 24 00:30 0.default.conf
-rw-------  1 root root  287 Sep 25 22:12 0.fastcgi_cache.conf
-rw-------  1 root root 2051 Sep 23 06:53 0.site_total_log_format.conf
-rw-------  1 root root   77 Sep 23 06:42 0.websocket.conf
-rw-------  1 root root  990 Nov 15 12:39 18.zuoqirun.top.conf
-rw-------  1 root root 2590 Sep 24 22:51 192.168.1.60.conf
-rw-------  1 root root 3242 Sep 24 23:16 bt.zuoqirun.top.conf
-rw-------  1 root root 1571 Sep 25 06:58 dsh-web.conf
-rw-------  1 root root 1474 Sep 25 06:58 dsh-web.conf.bak-before-acl
-rw-------  1 root root 1474 Sep 12 17:53 dsh-web.conf.bak-cookie-stale
-rw-------  1 root root 1798 Nov 28 14:55 dsh.zuoqirun.top.conf
-rw-------  1 root root 1543 Sep 25 06:57 dsh.zuoqirun.top.conf.bak-before-ssl-acl
-rw-------  1 root root 1466 Sep 12 17:53 dsh.zuoqirun.top.conf.bak-cookie-stale
-rw-------  1 root root 5555 Dec  2 23:13 esp32.zuoqirun.top.conf
drw------- 26 root root 4096 Dec  5 21:08 extension
-rw-------  1 root root 3448 Nov 28 14:55 folia.zuoqirun.top.conf
-rw-------  1 root root 2938 Oct 17 18:30 folia.zuoqirun.top.conf.bak-20261018-084530
-rw-------  1 root root 2940 Oct 18 08:45 folia.zuoqirun.top.conf.bak-20261018-084725
-rw-------  1 root root 2940 Oct 18 08:47 folia.zuoqirun.top.conf.bak-auth-on
-rw-------  1 root root 1344 Nov 28 14:55 go-fast.zuoqirun.top.conf
-rw-------  1 root root  843 Nov  7 17:41 go.zuoqirun.top.conf
drw-------  2 root root 4096 Nov 27 10:03 includes
-rw-------  1 root root 2466 Nov 26 18:57 lean.zuoqirun.top.conf
-rw-------  1 root root 3647 Sep 25 07:00 mcsm.zuoqirun.top.conf
-rw-------  1 root root 2669 Nov  7 19:21 mon.zuoqirun.top.conf
-rw-------  1 root root 2212 Sep 24 00:14 node_Navi_Link.conf
-rw-------  1 root root 2987 Oct 25 17:25 node_litematic_viewer.conf
-rw-------  1 root root 2199 Sep 24 00:14 node_ota_sync.conf
-rw-------  1 root root 2247 Sep 24 00:14 node_update_lyrics.conf
-rw-------  1 root root 2350 Sep 24 00:14 node_update_server_amap_companion.conf
-rw-------  1 root root 2310 Sep 24 00:14 node_update_server_wrongbook.conf
-rw-------  1 root root 2942 Nov 22 14:13 node_zhuiju_search.conf
-rw-------  1 root root 1835 Sep 25 22:13 phpfpm_status.conf
-rw-------  1 root root 2390 Sep 25 23:45 python_qxs_radio.conf
-rw-------  1 root root  751 Sep 26 00:06 python_qxs_radio_ipv6.conf
-rw-------  1 root root 5870 Sep 23 22:42 qxs-radio.blackmi.top.conf.retired
-rw-------  1 root root  396 Nov 15 17:04 review.zuoqirun.top.conf
-rw-------  1 root root 3210 Dec  5 21:07 scope.zuoqirun.top.conf
-rw-------  1 root root 1993 Sep 30 12:52 stats.zuoqirun.top.conf
drw-------  2 root root 4096 Sep 23 06:53 tcp
-rw-------  1 root root  169 Sep 23 06:53 waf2monitor_data.conf
-rw-------  1 root root  734 Nov 15 12:40 weizening.zuoqirun.top.conf
drw-------  2 root root 4096 Dec  5 21:06 well-known
-rw-------  1 root root  868 Nov  7 17:41 xiangqi.zuoqirun.top.conf
-rw-------  1 root root 1263 Nov 28 14:55 xq-fast.zuoqirun.top.conf
===== GREP esp32 in vhosts =====
/www/server/panel/vhost/nginx/esp32.zuoqirun.top.conf
===== SS -LNTP =====
State  Recv-Q Send-Q Local Address:Port  Peer Address:PortProcess                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      4096       127.0.0.1:7102       0.0.0.0:*    users:(("natfrp-service",pid=6666,fd=7))                                                                                                                                                                                                                                                                                                                                                                                                                                                           
LISTEN 0      511        127.0.0.1:6379       0.0.0.0:*    users:(("redis-server",pid=4190046,fd=8))                                                                                                                                                                                                                                                                                                                                                                                                                                                          
LISTEN 0      5          127.0.0.1:8099       0.0.0.0:*    users:(("python3",pid=2350716,fd=3))                                                                                                                                                                                                                                                                                                                                                                                                                                                               
LISTEN 0      511        127.0.0.1:8092       0.0.0.0:*    users:(("node",pid=4190492,fd=21))                                                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      5          127.0.0.1:8093       0.0.0.0:*    users:(("python3",pid=4189893,fd=3))                                                                                                                                                                                                                                                                                                                                                                                                                                                               
LISTEN 0      5          127.0.0.1:8090       0.0.0.0:*    users:(("python3",pid=4189905,fd=3))                                                                                                                                                                                                                                                                                                                                                                                                                                                               
LISTEN 0      5          127.0.0.1:8091       0.0.0.0:*    users:(("python3",pid=4189997,fd=3))                                                                                                                                                                                                                                                                                                                                                                                                                                                               
LISTEN 0      2048       127.0.0.1:8000       0.0.0.0:*    users:(("gunicorn",pid=10403,fd=7),("gunicorn",pid=10402,fd=7),("gunicorn",pid=10374,fd=7))                                                                                                                                                                                                                                                                                                                                                                                                        
LISTEN 0      4096       127.0.0.1:7891       0.0.0.0:*    users:(("docker-proxy",pid=8530,fd=4))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      5       192.168.1.60:40679      0.0.0.0:*    users:(("python3",pid=2350716,fd=478),("bash",pid=2350714,fd=478))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      5         172.21.0.1:51843      0.0.0.0:*    users:(("python3",pid=1477169,fd=331))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      5         172.23.0.1:52365      0.0.0.0:*    users:(("python3",pid=2350716,fd=470),("bash",pid=2350714,fd=470))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      5       192.168.1.60:38625      0.0.0.0:*    users:(("python3",pid=1477169,fd=335))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      511        127.0.0.1:5180       0.0.0.0:*    users:(("MainThread",pid=11116,fd=21))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      5         172.21.0.1:53783      0.0.0.0:*    users:(("python3",pid=2350716,fd=474),("bash",pid=2350714,fd=474))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      511        127.0.0.1:18787      0.0.0.0:*    users:(("node-MainThread",pid=3862515,fd=31))                                                                                                                                                                                                                                                                                                                                                                                                                                                      
LISTEN 0      511          0.0.0.0:8788       0.0.0.0:*    users:(("MainThread",pid=10908,fd=21))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      511          0.0.0.0:8790       0.0.0.0:*    users:(("node-MainThread",pid=2674876,fd=21))                                                                                                                                                                                                                                                                                                                                                                                                                                                      
LISTEN 0      511          0.0.0.0:8798       0.0.0.0:*    users:(("MainThread",pid=10513,fd=21))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      5         172.23.0.1:54281      0.0.0.0:*    users:(("python3",pid=1477169,fd=324))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      4096       127.0.0.1:19999      0.0.0.0:*    users:(("docker-proxy",pid=8568,fd=4))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      511        127.0.0.1:3081       0.0.0.0:*    users:(("node-MainThread",pid=364218,fd=29))                                                                                                                                                                                                                                                                                                                                                                                                                                                       
LISTEN 0      5            0.0.0.0:9877       0.0.0.0:*    users:(("ddns",pid=2431026,fd=3))                                                                                                                                                                                                                                                                                                                                                                                                                                                                  
LISTEN 0      5            0.0.0.0:9876       0.0.0.0:*    users:(("ddns",pid=3282083,fd=3))                                                                                                                                                                                                                                                                                                                                                                                                                                                                  
LISTEN 0      4096       127.0.0.1:33533      0.0.0.0:*    users:(("containerd",pid=6739,fd=10))                                                                                                                                                                                                                                                                                                                                                                                                                                                              
LISTEN 0      4096       127.0.0.1:18080      0.0.0.0:*    users:(("docker-proxy",pid=8542,fd=4))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      5         172.24.0.1:44435      0.0.0.0:*    users:(("python3",pid=2350716,fd=476),("bash",pid=2350714,fd=476))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      5         172.19.0.1:49491      0.0.0.0:*    users:(("python3",pid=2350716,fd=472),("bash",pid=2350714,fd=472))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      4096      127.0.0.54:53         0.0.0.0:*    users:(("systemd-resolve",pid=4189973,fd=20))                                                                                                                                                                                                                                                                                                                                                                                                                                                      
LISTEN 0      4096       127.0.0.1:13000      0.0.0.0:*    users:(("docker-proxy",pid=8553,fd=4))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      5            0.0.0.0:8130       0.0.0.0:*    users:(("python3",pid=1477169,fd=3))                                                                                                                                                                                                                                                                                                                                                                                                                                                               
LISTEN 0      5         172.20.0.1:55269      0.0.0.0:*    users:(("python3",pid=1477169,fd=319))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      5         172.20.0.1:51343      0.0.0.0:*    users:(("python3",pid=2350716,fd=468),("bash",pid=2350714,fd=468))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      511          0.0.0.0:443        0.0.0.0:*    users:(("nginx",pid=3287784,fd=58),("nginx",pid=3287783,fd=58),("nginx",pid=3287782,fd=58),("nginx",pid=3287781,fd=58),("nginx",pid=3287780,fd=58),("nginx",pid=3287779,fd=58),("nginx",pid=3287778,fd=58),("nginx",pid=3287777,fd=58),("nginx",pid=3287776,fd=58),("nginx",pid=3287775,fd=58),("nginx",pid=3287774,fd=58),("nginx",pid=3287773,fd=58),("nginx",pid=3287772,fd=58),("nginx",pid=3287771,fd=58),("nginx",pid=3287770,fd=58),("nginx",pid=3287769,fd=58),("nginx",pid=1076149,fd=58))
LISTEN 0      5          127.0.0.1:43679      0.0.0.0:*    users:(("python3",pid=1477169,fd=318))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      9            0.0.0.0:21         0.0.0.0:*    users:(("pure-ftpd",pid=4189954,fd=4))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      4096         0.0.0.0:22         0.0.0.0:*    users:(("sshd",pid=4189966,fd=3),("systemd",pid=1,fd=451))                                                                                                                                                                                                                                                                                                                                                                                                                                         
LISTEN 0      511          0.0.0.0:80         0.0.0.0:*    users:(("nginx",pid=3287784,fd=56),("nginx",pid=3287783,fd=56),("nginx",pid=3287782,fd=56),("nginx",pid=3287781,fd=56),("nginx",pid=3287780,fd=56),("nginx",pid=3287779,fd=56),("nginx",pid=3287778,fd=56),("nginx",pid=3287777,fd=56),("nginx",pid=3287776,fd=56),("nginx",pid=3287775,fd=56),("nginx",pid=3287774,fd=56),("nginx",pid=3287773,fd=56),("nginx",pid=3287772,fd=56),("nginx",pid=3287771,fd=56),("nginx",pid=3287770,fd=56),("nginx",pid=3287769,fd=56),("nginx",pid=1076149,fd=56))
LISTEN 0      511          0.0.0.0:888        0.0.0.0:*    users:(("nginx",pid=3287784,fd=55),("nginx",pid=3287783,fd=55),("nginx",pid=3287782,fd=55),("nginx",pid=3287781,fd=55),("nginx",pid=3287780,fd=55),("nginx",pid=3287779,fd=55),("nginx",pid=3287778,fd=55),("nginx",pid=3287777,fd=55),("nginx",pid=3287776,fd=55),("nginx",pid=3287775,fd=55),("nginx",pid=3287774,fd=55),("nginx",pid=3287773,fd=55),("nginx",pid=3287772,fd=55),("nginx",pid=3287771,fd=55),("nginx",pid=3287770,fd=55),("nginx",pid=3287769,fd=55),("nginx",pid=1076149,fd=55))
LISTEN 0      5         172.22.0.1:54621      0.0.0.0:*    users:(("python3",pid=1477169,fd=310))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      511        127.0.0.1:8791       0.0.0.0:*    users:(("node",pid=1049466,fd=21))                                                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      511        127.0.0.1:8787       0.0.0.0:*    users:(("node-MainThread",pid=6106,fd=21))                                                                                                                                                                                                                                                                                                                                                                                                                                                         
LISTEN 0      511          0.0.0.0:3000       0.0.0.0:*    users:(("MainThread",pid=1608014,fd=21))                                                                                                                                                                                                                                                                                                                                                                                                                                                           
LISTEN 0      5         172.19.0.1:56411      0.0.0.0:*    users:(("python3",pid=1477169,fd=329))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      4096   127.0.0.53%lo:53         0.0.0.0:*    users:(("systemd-resolve",pid=4189973,fd=18))                                                                                                                                                                                                                                                                                                                                                                                                                                                      
LISTEN 0      5         172.22.0.1:38637      0.0.0.0:*    users:(("python3",pid=2350716,fd=466),("bash",pid=2350714,fd=466))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      5         172.24.0.1:46909      0.0.0.0:*    users:(("python3",pid=1477169,fd=333))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      511          0.0.0.0:3080       0.0.0.0:*    users:(("nginx",pid=3287784,fd=61),("nginx",pid=3287783,fd=61),("nginx",pid=3287782,fd=61),("nginx",pid=3287781,fd=61),("nginx",pid=3287780,fd=61),("nginx",pid=3287779,fd=61),("nginx",pid=3287778,fd=61),("nginx",pid=3287777,fd=61),("nginx",pid=3287776,fd=61),("nginx",pid=3287775,fd=61),("nginx",pid=3287774,fd=61),("nginx",pid=3287773,fd=61),("nginx",pid=3287772,fd=61),("nginx",pid=3287771,fd=61),("nginx",pid=3287770,fd=61),("nginx",pid=3287769,fd=61),("nginx",pid=1076149,fd=61))
LISTEN 0      5          127.0.0.1:42369      0.0.0.0:*    users:(("python3",pid=2350716,fd=471),("bash",pid=2350714,fd=471))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      511        127.0.0.1:9230       0.0.0.0:*    users:(("node-MainThread",pid=364218,fd=46))                                                                                                                                                                                                                                                                                                                                                                                                                                                       
LISTEN 0      5              [::1]:38693         [::]:*    users:(("python3",pid=1477169,fd=337))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      4096               *:25565            *:*    users:(("java",pid=4191201,fd=465))                                                                                                                                                                                                                                                                                                                                                                                                                                                                
LISTEN 0      4096               *:5900             *:*    users:(("systemd",pid=1,fd=447))                                                                                                                                                                                                                                                                                                                                                                                                                                                                   
LISTEN 0      511                *:23333            *:*    users:(("node",pid=3004502,fd=20))                                                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      5              [::1]:46971         [::]:*    users:(("python3",pid=2350716,fd=467),("bash",pid=2350714,fd=467))                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      511                *:24444            *:*    users:(("node",pid=4190156,fd=18))                                                                                                                                                                                                                                                                                                                                                                                                                                                                 
LISTEN 0      70                 *:33060            *:*    users:(("mysqld",pid=3005661,fd=20))                                                                                                                                                                                                                                                                                                                                                                                                                                                               
LISTEN 0      100                *:16820            *:*    users:(("BT-Panel",pid=3319116,fd=6))                                                                                                                                                                                                                                                                                                                                                                                                                                                              
LISTEN 0      511             [::]:443           [::]:*    users:(("nginx",pid=3287784,fd=59),("nginx",pid=3287783,fd=59),("nginx",pid=3287782,fd=59),("nginx",pid=3287781,fd=59),("nginx",pid=3287780,fd=59),("nginx",pid=3287779,fd=59),("nginx",pid=3287778,fd=59),("nginx",pid=3287777,fd=59),("nginx",pid=3287776,fd=59),("nginx",pid=3287775,fd=59),("nginx",pid=3287774,fd=59),("nginx",pid=3287773,fd=59),("nginx",pid=3287772,fd=59),("nginx",pid=3287771,fd=59),("nginx",pid=3287770,fd=59),("nginx",pid=3287769,fd=59),("nginx",pid=1076149,fd=59))
LISTEN 0      9               [::]:21            [::]:*    users:(("pure-ftpd",pid=4189954,fd=5))                                                                                                                                                                                                                                                                                                                                                                                                                                                             
LISTEN 0      4096            [::]:22            [::]:*    users:(("sshd",pid=4189966,fd=4),("systemd",pid=1,fd=452))                                                                                                                                                                                                                                                                                                                                                                                                                                         
LISTEN 0      511             [::]:80            [::]:*    users:(("nginx",pid=3287784,fd=57),("nginx",pid=3287783,fd=57),("nginx",pid=3287782,fd=57),("nginx",pid=3287781,fd=57),("nginx",pid=3287780,fd=57),("nginx",pid=3287779,fd=57),("nginx",pid=3287778,fd=57),("nginx",pid=3287777,fd=57),("nginx",pid=3287776,fd=57),("nginx",pid=3287775,fd=57),("nginx",pid=3287774,fd=57),("nginx",pid=3287773,fd=57),("nginx",pid=3287772,fd=57),("nginx",pid=3287771,fd=57),("nginx",pid=3287770,fd=57),("nginx",pid=3287769,fd=57),("nginx",pid=1076149,fd=57))
LISTEN 0      511             [::]:3080          [::]:*    users:(("nginx",pid=3287784,fd=60),("nginx",pid=3287783,fd=60),("nginx",pid=3287782,fd=60),("nginx",pid=3287781,fd=60),("nginx",pid=3287780,fd=60),("nginx",pid=3287779,fd=60),("nginx",pid=3287778,fd=60),("nginx",pid=3287777,fd=60),("nginx",pid=3287776,fd=60),("nginx",pid=3287775,fd=60),("nginx",pid=3287774,fd=60),("nginx",pid=3287773,fd=60),("nginx",pid=3287772,fd=60),("nginx",pid=3287771,fd=60),("nginx",pid=3287770,fd=60),("nginx",pid=3287769,fd=60),("nginx",pid=1076149,fd=60))
LISTEN 0      500                *:3306             *:*    users:(("mysqld",pid=3005661,fd=23))                                                                                                                                                                                                                                                                                                                                                                                                                                                               
===== RUNNING SERVICES =====
  accounts-daemon.service     loaded active running Accounts Service
  avahi-daemon.service        loaded active running Avahi mDNS/DNS-SD Stack
  bolt.service                loaded active running Thunderbolt system service
  BT-FirewallServices.service loaded active running Firewall and System Event Listener Service
  bt.service                  loaded active running LSB: starts bt
  chrony.service              loaded active running chrony, an NTP client/server
  colord.service              loaded active running Manage, Install and Generate Color Profiles
  containerd.service          loaded active running containerd container runtime
  cron.service                loaded active running Regular background program processing daemon
  dbus.service                loaded active running D-Bus System Message Bus
  ddns-teo.service            loaded active running DDNS EdgeOne intl (acceleration domain origin)
  ddns.service                loaded active running DDNS Cloudflare (zuoqirun.top / blackmi.top)
  docker.service              loaded active running Docker Application Container Engine
  esp32-pages.service         loaded active running ESP32 page relay + search backend (127.0.0.1:8093)
  fail2ban.service            loaded active running Fail2Ban Service
  fwupd.service               loaded active running Firmware update daemon
  getty@tty1.service          loaded active running Getty on tty1
  katago-web.service          loaded active running KataGo Web (Go AI web UI)
  learn-lean.service          loaded active running Learn Lean 4 API (Lean judge + static fallback)
  lightdm.service             loaded active running Light Display Manager
  mcsm-daemon.service         loaded active running MCSManager-Daemon
  mcsm-web.service            loaded active running MCSManager-Web
  ModemManager.service        loaded active running Modem Manager
  multipathd.service          loaded active running Device-Mapper Multipath Device Controller
  mysqld.service              loaded active running LSB: start and stop MySQL
  natfrp.service              loaded active running SakuraFrp Launcher
  networkd-dispatcher.service loaded active running Dispatcher daemon for systemd-networkd
  nginx.service               loaded active running LSB: starts the nginx web server
  ops-aide-realtime.service   loaded active running 网站防篡改实时监控 (inotify 文件变更)
  pm2-root.service            loaded active running PM2 process manager
  pm2-zuoqirun.service        loaded active running PM2 process manager
  polkit.service              loaded active running Authorization Manager
  pure-ftpd.service           loaded active running LSB: starts pureftpd server
  redis.service               loaded active running Redis Server
  rsyslog.service             loaded active running System Logging Service
  rtkit-daemon.service        loaded active running RealtimeKit Scheduling Policy Service
  site_total.service          loaded active running Site Total Service
  snapd.service               loaded active running Snap Daemon
  ssh.service                 loaded active running OpenBSD Secure Shell server
  systemd-journald.service    loaded active running Journal Service
  systemd-logind.service      loaded active running User Login Management
  systemd-networkd.service    loaded active running Network Management
  systemd-resolved.service    loaded active running Network Name Resolution
  systemd-udevd.service       loaded active running Rule-based Manager for Device Events and Files
  udisks2.service             loaded active running Disk Manager
  unattended-upgrades.service loaded active running Unattended Upgrades Shutdown
  upower.service              loaded active running Daemon for power management
  user@0.service              loaded active running User Manager for UID 0
  user@1000.service           loaded active running User Manager for UID 1000
  wrongbook.service           loaded active running Wrongbook release-sync update server (127.0.0.1:8791)
  xiangqi-web.service         loaded active running Xiangqi web (Pikafish)
  zhuiju.service              loaded active running Zhuiju Aggregator (追剧聚合搜索)
===== ENABLED NON-STOCK SERVICES =====
accounts-daemon.service                enabled enabled
apparmor.service                       enabled enabled
apport.service                         enabled enabled
avahi-daemon.service                   enabled enabled
blk-availability.service               enabled enabled
BT-FirewallServices.service            enabled enabled
chrony.service                         enabled enabled
cloud-config.service                   enabled enabled
cloud-final.service                    enabled enabled
cloud-init-local.service               enabled enabled
cloud-init-main.service                enabled enabled
cloud-init-network.service             enabled enabled
console-setup.service                  enabled enabled
containerd.service                     enabled enabled
cron.service                           enabled enabled
ddns-teo.service                       enabled enabled
ddns.service                           enabled enabled
dmesg.service                          enabled enabled
docker.service                         enabled enabled
e2scrub_reap.service                   enabled enabled
esp32-pages.service                    enabled enabled
fail2ban.service                       enabled enabled
finalrd.service                        enabled enabled
getty@.service                         enabled enabled
gpu-manager.service                    enabled enabled
grub-initrd-fallback.service           enabled enabled
grub2-common.service                   enabled enabled
katago-web.service                     enabled enabled
kdump-tools.service                    enabled enabled
keyboard-setup.service                 enabled enabled
learn-lean.service                     enabled enabled
lightdm.service                        enabled enabled
lm-sensors.service                     enabled enabled
lvm2-monitor.service                   enabled enabled
mcsm-daemon.service                    enabled enabled
mcsm-web.service                       enabled enabled
ModemManager.service                   enabled enabled
multipathd.service                     enabled enabled
natfrp.service                         enabled enabled
netplan-configure.service              enabled enabled
networkd-dispatcher.service            enabled enabled
open-iscsi.service                     enabled enabled
open-vm-tools.service                  enabled enabled
ops-aide-realtime.service              enabled enabled
pm2-root.service                       enabled enabled
pm2-zuoqirun.service                   enabled enabled
postfix-mta-sts-resolver.service       enabled enabled
redis.service                          enabled enabled
rsyslog.service                        enabled enabled
secureboot-db.service                  enabled enabled
setvtrgb.service                       enabled enabled
site_total.service                     enabled enabled
snap.lxd.activate.service              enabled enabled
snapd.apparmor.service                 enabled enabled
snapd.autoimport.service               enabled enabled
snapd.core-fixup.service               enabled enabled
snapd.recovery-chooser-trigger.service enabled enabled
snapd.seeded.service                   enabled enabled
snapd.service                          enabled enabled
snapd.system-shutdown.service          enabled enabled
sshd-keygen.service                    enabled enabled
sysstat.service                        enabled enabled
systemd-networkd-wait-online.service   enabled enabled
systemd-networkd.service               enabled enabled
systemd-pstore.service                 enabled enabled
systemd-resolved.service               enabled enabled
thermald.service                       enabled enabled
ua-reboot-cmds.service                 enabled enabled
ubuntu-advantage.service               enabled enabled
udisks2.service                        enabled enabled
ufw.service                            enabled enabled
unattended-upgrades.service            enabled enabled
vgauth.service                         enabled enabled
wrongbook.service                      enabled enabled
xiangqi-web.service                    enabled enabled
zhuiju.service                         enabled enabled
```

## 3. Code tree, routes, auth, storage (/opt/esp32-pages/app.py)

```
===== TREE /opt/esp32-pages =====
total 52
drwxr-xr-x  4 zuoqirun zuoqirun  4096 Dec  3 00:51 .
drwxr-xr-x 14 root     root      4096 Dec  2 22:48 ..
drwxr-xr-x  2 root     root      4096 Dec  3 00:51 __pycache__
-rw-r--r--  1 zuoqirun zuoqirun 36205 Dec  3 00:51 app.py
lrwxrwxrwx  1 root     root        13 Dec  2 23:13 fw -> /opt/esp32-fw
drwxr-xr-x  2 zuoqirun zuoqirun  4096 Dec  6 13:41 pages
--- du ---
36K	/opt/esp32-pages/app.py
0	/opt/esp32-pages/fw
796K	/opt/esp32-pages/pages
60K	/opt/esp32-pages/__pycache__
--- pages dir ---
total 800
drwxr-xr-x 2 zuoqirun zuoqirun  4096 Dec  6 13:41 .
drwxr-xr-x 4 zuoqirun zuoqirun  4096 Dec  3 00:51 ..
-rw-r--r-- 1 zuoqirun zuoqirun  2409 Dec  2 00:12 agent-card.html
-rw-r--r-- 1 zuoqirun zuoqirun 21327 Dec  5 00:10 arcade.html
-rw-r--r-- 1 zuoqirun zuoqirun 25812 Dec  2 15:48 blackmi-os.html
-rw-r--r-- 1 zuoqirun zuoqirun 44158 Dec  5 00:10 block-fall.html
-rw-r--r-- 1 zuoqirun zuoqirun 38770 Dec  5 00:10 crypt-run.html
-rw-r--r-- 1 zuoqirun zuoqirun    29 Dec  2 00:20 demo-board.html
-rw-r--r-- 1 zuoqirun zuoqirun   491 Dec  6 13:27 demo-skill.html
-rw-r--r-- 1 zuoqirun zuoqirun 46590 Dec  5 00:10 duel-c4.html
-rw-r--r-- 1 zuoqirun zuoqirun 47236 Dec  5 00:10 duel-memory.html
-rw-r--r-- 1 zuoqirun zuoqirun 42912 Dec  5 00:10 duel-pool.html
-rw-r--r-- 1 zuoqirun zuoqirun 47991 Dec  5 00:10 duel-tug.html
-rw-r--r-- 1 zuoqirun zuoqirun 40656 Dec  3 11:46 football-career.html
-rw-r--r-- 1 zuoqirun zuoqirun 31438 Dec  5 00:10 gravity-well.html
-rw-r--r-- 1 zuoqirun zuoqirun  1036 Dec  2 00:23 hello.html
-rw-r--r-- 1 zuoqirun zuoqirun 23083 Dec  3 18:18 idle-blitz.html
-rw-r--r-- 1 zuoqirun zuoqirun 24002 Dec  3 13:31 idle-craze.html
-rw-r--r-- 1 zuoqirun zuoqirun 16522 Dec  2 09:19 idle-td.html
-rw-r--r-- 1 zuoqirun zuoqirun 34534 Dec  5 00:10 lantern-run.html
-rw-r--r-- 1 zuoqirun zuoqirun 26643 Dec  3 17:07 nba-career.html
-rw-r--r-- 1 zuoqirun zuoqirun 33158 Dec  5 00:10 neon-break.html
-rw-r--r-- 1 zuoqirun zuoqirun 38478 Dec  5 00:10 neon-drift.html
-rw-r--r-- 1 zuoqirun zuoqirun 48426 Dec  5 00:10 orbital-siege.html
-rw-r--r-- 1 zuoqirun zuoqirun   964 Dec  6 13:39 persist-test.html
-rw-r--r-- 1 zuoqirun zuoqirun   732 Dec  6 13:41 persist-two.html
-rw-r--r-- 1 zuoqirun zuoqirun 42098 Dec  5 00:10 pipe-works.html
-rw-r--r-- 1 zuoqirun zuoqirun  6065 Dec  2 00:23 probe6k.html
-rw-r--r-- 1 zuoqirun zuoqirun 31366 Dec  5 00:10 pulse-grid.html
--- pages count ---
28
--- fw dir ---
total 24
drwxr-xr-x  4 zuoqirun zuoqirun 4096 Dec  3 01:03 .
drwxr-xr-x 14 root     root     4096 Dec  2 22:48 ..
-rw-r--r--  1 zuoqirun zuoqirun  603 Dec  3 01:03 latest.json
drwxr-xr-x  2 zuoqirun zuoqirun 4096 Dec  3 01:03 n16r8
drwxr-xr-x  2 zuoqirun zuoqirun 4096 Dec  3 01:02 napt
-rw-r--r--  1 zuoqirun zuoqirun 1355 Dec  3 00:57 results.jsonl
===== app.py LINE COUNT / IMPORTS =====
901 /opt/esp32-pages/app.py
#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
esp32-pages —— ESP32 页面中继 + 搜索后端
只有标准库，Python3 即可运行。
监听 127.0.0.1:8093，数据目录 /opt/esp32-pages/pages
"""
import html as html_mod
import hashlib
import json
import os
import re
import threading
import time
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

BOARD_KEY = "df431ad733ee1af0c49eb9367f98149f"
HOST = "127.0.0.1"
PORT = 8093
BASE = "/opt/esp32-pages"
PAGES_DIR = os.path.join(BASE, "pages")
MAX_BODY = 512 * 1024            # 512 KB
NAME_RE = re.compile(r"^[a-z0-9._-]{1,24}$")

# ---- OTA 固件仓库 ----
FW_DIR = "/opt/esp32-fw"
FW_LATEST = os.path.join(FW_DIR, "latest.json")
FW_RESULTS = os.path.join(FW_DIR, "results.jsonl")
FW_MAX = 8 * 1024 * 1024         # 单次上传上限 8 MB（老接口 /api/fw）
FW_PUBLISH_MAX = 3 * 1024 * 1024  # app 镜像上限 3 MB（/api/fw/publish，板子槽 3 MB）
FW_PUBLIC_BASE = "https://esp32.zuoqirun.top/fw"   # 公网免 key 下载前缀
ENV_RE = re.compile(r"^[a-z0-9._-]{1,24}$")
VER_RE = re.compile(r"^[A-Za-z0-9._-]{1,40}$")
_fw_lock = threading.Lock()
UA = ("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
      "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36")
SEARCH_TTL = 600                 # 10 分钟内存缓存
SEARCH_TIMEOUT = 6               # 6 秒超时
===== GREP ROUTES =====
31:FW_MAX = 8 * 1024 * 1024         # 单次上传上限 8 MB（老接口 /api/fw）
32:FW_PUBLISH_MAX = 3 * 1024 * 1024  # app 镜像上限 3 MB（/api/fw/publish，板子槽 3 MB）
51:def _drain(fp, n, limit=32 * 1024 * 1024):
64:def _clean(text, limit=320):
71:def _http_get(url, extra_headers=None):
91:def _ddg(q, n):
104:        if link.startswith("//"):
107:        if not t or not link.startswith("http"):
116:def _bing(q, n):
128:        if not title or not link.startswith("http"):
140:def _deepseek(q, n):
158:def search_web(q, n):
175:    def work(fn):
222:def _duel_room(room):
236:def _duel_players(r):
241:def _duel_state(r):
252:def _duel_sides(r):
264:def _duel_payload(r, since=None):
273:def _duel_side_key(payload):
295:    def _send(self, code, body, ctype="application/json; charset=utf-8", extra=None):
310:    def _json(self, code, obj):
313:    def _authed(self):
321:    def _path_only(self):
324:    def _read_body(self, limit):
375:    def log_message(self, fmt, *args):
380:    def do_GET(self):
383:        if path == "/healthz":
386:        if path == "/api/public/pages":
389:        if path.startswith("/api/duel/"):
390:            return self._duel_get(path[len("/api/duel/"):], parts.query)
393:        if path == "/api/pages":
395:        if path.startswith("/api/pages/"):
396:            return self._get_page(path[len("/api/pages/"):])
397:        if path == "/api/search":
399:        if path == "/api/fw/latest":
401:        if path == "/api/fw/list":
405:    do_HEAD = do_GET
408:    def do_POST(self):
412:        if path.startswith("/api/duel/"):
413:            return self._duel_post(path[len("/api/duel/"):], parts.query)
416:        if path == "/api/fw":
418:        if path == "/api/fw/publish":
420:        if path == "/api/fw/latest":
422:        if path == "/api/fw/result":
426:    def do_PUT(self):
430:        if not path.startswith("/api/pages/"):
432:        name = path[len("/api/pages/"):]
459:    def do_DELETE(self):
463:        if not path.startswith("/api/pages/"):
465:        name = path[len("/api/pages/"):]
475:    def _list_pages(self):
496:    def _get_page(self, name):
515:    def _search(self, query):
532:    def _fw_upload(self, query):
553:    def _fw_publish(self):
574:    def _fw_promote(self):
575:        """POST /api/fw/latest  {"env":"napt","version":"..."} —— 把已有版本切成 latest。"""
613:    def _fw_write(env, version, data, note):
637:    # ---- 多人对局房间：/api/duel/{join,state,blob}，公开、不需要 key ----
639:    def _duel_room_name(query):
645:    def _duel_since(query):
652:    def _duel_get(self, action, query):
671:    def _duel_post(self, action, query):
775:    def _fw_store_latest(env, meta):
792:    def _fw_latest(self, query):
817:    def _fw_list(self, query):
864:    def _fw_result(self):
892:def main():
===== GREP AUTH / KEY =====
19:BOARD_KEY = "df431ad733ee1af0c49eb9367f98149f"
146:        "Authorization": "Bearer " + DEEPSEEK_KEY,
314:        if self.headers.get("X-Board-Key", "") == BOARD_KEY:
===== GREP RATELIMIT / LOGGING =====
51:def _drain(fp, n, limit=32 * 1024 * 1024):
53:    left = min(int(n or 0), limit)
64:def _clean(text, limit=320):
68:    return text[:limit]
99:    for i, (href, title) in enumerate(blocks):
324:    def _read_body(self, limit):
347:                if len(out) + size > limit:
362:        if length > limit:
377:        print("%s - %s" % (self.address_string(), fmt % args), flush=True)
896:    print("esp32-pages listening on %s:%d, pages=%s" % (HOST, PORT, PAGES_DIR), flush=True)
===== GREP STORAGE PATHS =====
22:BASE = "/opt/esp32-pages"
23:PAGES_DIR = os.path.join(BASE, "pages")
29:FW_LATEST = os.path.join(FW_DIR, "latest.json")
30:FW_RESULTS = os.path.join(FW_DIR, "results.jsonl")
33:FW_PUBLIC_BASE = "https://esp32.zuoqirun.top/fw"   # 公网免 key 下载前缀
81:    with urllib.request.urlopen(req, timeout=SEARCH_TIMEOUT) as resp:
150:    with urllib.request.urlopen(req, timeout=SEARCH_TIMEOUT) as resp:
449:        os.makedirs(PAGES_DIR, exist_ok=True)
450:        target = os.path.join(PAGES_DIR, name + ".html")
452:        with open(tmp, "wb") as fh:
468:        target = os.path.join(PAGES_DIR, name + ".html")
478:            names = os.listdir(PAGES_DIR)
487:            full = os.path.join(PAGES_DIR, fn)
499:        target = os.path.join(PAGES_DIR, name + ".html")
502:        with open(target, "rb") as fh:
591:        target = os.path.join(FW_DIR, env, version + ".bin")
596:        with open(target, "rb") as fh:
605:            "url": "%s/%s/%s.bin" % (FW_PUBLIC_BASE, env, urllib.parse.quote(version)),
616:        env_dir = os.path.join(FW_DIR, env)
618:        target = os.path.join(env_dir, version + ".bin")
620:        with open(tmp, "wb") as fh:
630:            "url": "%s/%s/%s.bin" % (FW_PUBLIC_BASE, env, urllib.parse.quote(version)),
778:                with open(FW_LATEST, "r", encoding="utf-8") as fh:
786:            with open(tmp, "w", encoding="utf-8") as fh:
798:            with open(FW_LATEST, "r", encoding="utf-8") as fh:
825:            with open(FW_LATEST, "r", encoding="utf-8") as fh:
833:        env_dir = os.path.join(FW_DIR, env)
843:            full = os.path.join(env_dir, fn)
852:                    with open(full, "rb") as fh:
885:            with open(FW_RESULTS, "a", encoding="utf-8") as fh:
893:    os.makedirs(PAGES_DIR, exist_ok=True)
896:    print("esp32-pages listening on %s:%d, pages=%s" % (HOST, PORT, PAGES_DIR), flush=True)
===== any config/env files =====
```

## 4. Toolchain, capacity, site DB, certbot

```
===== TOOLCHAIN =====
sqlite3: bash: line 2: sqlite3: command not found
python3: Python 3.14.4
python3 sqlite3 module: 3.46.1
node: v22.22.1
npm: 9.2.0
gcc: gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0
go: bash: line 8: go: command not found
git: git version 2.53.0
--- better-sqlite3 ---
better-sqlite3 MISSING: MODULE_NOT_FOUND
===== CAPACITY =====
Filesystem                         Size  Used Avail Use% Mounted on
/dev/mapper/ubuntu--vg-ubuntu--lv  885G  235G  606G  28% /
---
Filesystem                         Size  Used Avail Use% Mounted on
/dev/mapper/ubuntu--vg-ubuntu--lv  885G  235G  606G  28% /
---
               total        used        free      shared  buff/cache   available
Mem:            18Gi       8.5Gi       862Mi       392Mi        10Gi        10Gi
Swap:          8.0Gi       5.6Gi       2.4Gi
nproc: 16
cpu:  AMD Ryzen 7 8845HS w/ Radeon 780M Graphics
===== PORTS 8090-8099 =====
LISTEN 0 5 127.0.0.1:8099 0.0.0.0:* users:(("python3",pid=2350716,fd=3)) 
LISTEN 0 511 127.0.0.1:8092 0.0.0.0:* users:(("node",pid=4190492,fd=21)) 
LISTEN 0 5 127.0.0.1:8093 0.0.0.0:* users:(("python3",pid=4189893,fd=3)) 
LISTEN 0 5 127.0.0.1:8090 0.0.0.0:* users:(("python3",pid=4189905,fd=3)) 
LISTEN 0 5 127.0.0.1:8091 0.0.0.0:* users:(("python3",pid=4189997,fd=3)) 
===== BT PANEL site.db =====
-rw------- 1 root root 49152 Dec  5 21:08 /www/server/panel/data/db/site.db
bash: line 27: sqlite3: command not found
--- sites ---
bash: line 29: sqlite3: command not found
===== CERTBOT =====
/usr/bin/certbot
  Certificate Name: bt.zuoqirun.top
    Domains: bt.zuoqirun.top 18.zuoqirun.top
    Expiry Date: 2027-03-06 01:21:31+00:00 (VALID: 89 days)
  Certificate Name: dsh.zuoqirun.top
    Domains: dsh.zuoqirun.top
    Expiry Date: 2027-02-22 00:37:34+00:00 (VALID: 77 days)
  Certificate Name: folia.zuoqirun.top
    Domains: folia.zuoqirun.top
    Expiry Date: 2027-01-15 09:55:14+00:00 (VALID: 39 days)
  Certificate Name: go-fast.zuoqirun.top
    Domains: go-fast.zuoqirun.top xq-fast.zuoqirun.top
    Expiry Date: 2027-02-13 12:16:05+00:00 (VALID: 69 days)
  Certificate Name: scope.zuoqirun.top
    Domains: scope.zuoqirun.top
    Expiry Date: 2027-03-05 12:06:59+00:00 (VALID: 89 days)
--- renewal confs ---
ssh : bash: line 35: 1
所在位置 行:41 字符: 33
+ ... .sh" -Raw | ssh -o StrictHostKeyChecking=accept-new -o PreferredAuthe ...
+                 ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
    + CategoryInfo          : NotSpecified: (bash: line 35: 1:String) [], RemoteException
    + FullyQualifiedErrorId : NativeCommandError
 
: ambiguous redirect
```

## 5. BT cert store, extension dir, sites table, database files

```
===== RENEWAL DIR =====
blackmi-wildcard.conf.disabled-manual-dns
bt.zuoqirun.top.conf
dsh.zuoqirun.top.conf
folia.zuoqirun.top.conf
go-fast.zuoqirun.top.conf
scope.zuoqirun.top.conf
===== BT CERT STORE =====
total 16
drw-------  4 root root 4096 Sep 24 23:16 .
drw------- 14 root root 4096 Sep 24 00:30 ..
drw-------  2 root root 4096 Nov 24 09:06 bt.zuoqirun.top
drw-------  2 root root 4096 Sep 23 23:55 qxs_radio
--- esp32 cert dir ---
ls: cannot access '/www/server/panel/vhost/cert/esp32.zuoqirun.top/': No such file or directory
===== EXTENSION DIR esp32 =====
total 12
drw-------  2 root root 4096 Dec  1 23:00 .
drw------- 26 root root 4096 Dec  5 21:08 ..
-rw-------  1 root root   88 Dec  1 23:00 site_total.conf
--- contents ---
access_log syslog:server=unix:/tmp/site_total.sock,nohostname,tag=24__access site_total;===== WELL-KNOWN SNIPPET =====
===== BT SITES (python sqlite) =====
tables: ['binding', 'sqlite_sequence', 'sites', 'domain', 'site_types', 'app_package', 'app_package_upload']

id | name | path | status
1 | ota_sync | /www/wwwroot/ota_sync | 1
2 | update_lyrics | /www/wwwroot/update_lyrics | 1
3 | update_server_wrongbook | /www/wwwroot/update_server_wrongbook | 1
4 | Navi_Link | /www/wwwroot/Navi-Link | 1
5 | update_server_amap_companion | /www/wwwroot/update_server_amap_companion | 1
6 | qxs_radio | /srv/qxs-radio/app | 1
9 | 192.168.1.60 | /www/wwwroot/panel_ssl_site | 1
10 | bt.zuoqirun.top | /www/wwwroot/panel_ssl_site | 1
11 | mcsm.zuoqirun.top | /www/wwwroot/mcsm.zuoqirun.top | 1
12 | litematic_viewer | /www/wwwroot/litematic.zuoqirun.top/app | 1
14 | go.zuoqirun.top | /www/wwwroot/go | 1
15 | xiangqi.zuoqirun.top | /www/wwwroot/xiangqi | 1
16 | weizening.zuoqirun.top | /www/wwwroot/birthday18 | 0
17 | 18.zuoqirun.top | /www/wwwroot/birthday18 | 0
18 | dsh.zuoqirun.top | /www/wwwroot/dsh | 1
19 | folia.zuoqirun.top | /www/wwwroot/folia.zuoqirun.top | 1
20 | mon.zuoqirun.top | /www/wwwroot/mon.zuoqirun.top | 1
21 | review.zuoqirun.top | /www/wwwroot/review | 1
22 | zhuiju_search | /www/wwwroot/zhuiju_search | 1
23 | lean.zuoqirun.top | /www/wwwroot/lean | 1
24 | esp32.zuoqirun.top | /www/wwwroot/esp32 | 1
27 | scope.zuoqirun.top | /www/wwwroot/oscillofun | 1
===== DATABASE FILES =====
/www/wwwroot/folia.zuoqirun.top/data/sync/folia-sync.db
/opt/katago-web/data/app.db
/opt/ops/aide/aide.db
/home/zuoqirun/.config/google-chrome/first_party_sets.db
/home/zuoqirun/.config/mihomo-party/traffic-usage.db
```

## 6. Auth block excerpt, X-Board-Key hits, .user.ini, vhost summary

```
===== AUTH BLOCK (app.py 290-330) =====
class Handler(BaseHTTPRequestHandler):
    server_version = "esp32-pages/1.0"
    protocol_version = "HTTP/1.1"

    # ---- 工具 ----
    def _send(self, code, body, ctype="application/json; charset=utf-8", extra=None):
        if isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        if extra:
            for k, v in extra.items():
                self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _json(self, code, obj):
        self._send(code, json.dumps(obj, ensure_ascii=False))

    def _authed(self):
        if self.headers.get("X-Board-Key", "") == BOARD_KEY:
            return True
        # 401 时请求体可能还没读完，直接关连接，避免 keep-alive 里残留 body 把下一个请求解析坏
        self.close_connection = True
        self._json(401, {"ok": False, "error": "unauthorized"})
        return False

    def _path_only(self):
        return urllib.parse.urlsplit(self.path)

    def _read_body(self, limit):
        """读请求体 → (data, err)，err ∈ {None, "too_large", "short", "bad_chunk"}。

        同时支持 Content-Length 与 Transfer-Encoding: chunked：走 EdgeOne 时
        请求体可能被转成 chunked 或慢速流，只认 Content-Length 会读不满/读空。
        """
        te = (self.headers.get("Transfer-Encoding") or "").lower()
===== PAGE WRITE (app.py 426-475) =====
    def do_PUT(self):
        path = self._path_only().path
        if not self._authed():
            return
        if not path.startswith("/api/pages/"):
            return self._json(404, {"ok": False, "error": "not found"})
        name = path[len("/api/pages/"):]
        body, err = self._read_body(MAX_BODY)
        if err == "too_large":
            return self._json(413, {"ok": False,
                                    "error": "body > 512KB (max 524288 bytes)"})
        if err:
            return self._json(400, {"ok": False, "error": "bad body: " + err})
        if not NAME_RE.match(name):
            return self._json(400, {"ok": False, "error": "bad name"})
        if not body:
            return self._json(400, {"ok": False, "error": "empty body"})

        try:
            body.decode("utf-8")
        except UnicodeDecodeError:
            return self._json(400, {"ok": False, "error": "body not utf-8"})

        os.makedirs(PAGES_DIR, exist_ok=True)
        target = os.path.join(PAGES_DIR, name + ".html")
        tmp = target + ".tmp-%d" % os.getpid()
        with open(tmp, "wb") as fh:
            fh.write(body)
            fh.flush()
            os.fsync(fh.fileno())
        os.replace(tmp, target)
        return self._json(200, {"ok": True, "name": name, "bytes": len(body)})

    def do_DELETE(self):
        path = self._path_only().path
        if not self._authed():
            return
        if not path.startswith("/api/pages/"):
            return self._json(404, {"ok": False, "error": "not found"})
        name = path[len("/api/pages/"):]
        if not NAME_RE.match(name):
            return self._json(400, {"ok": False, "error": "bad name"})
        target = os.path.join(PAGES_DIR, name + ".html")
        if not os.path.isfile(target):
            return self._json(404, {"ok": False, "error": "no such page"})
        os.unlink(target)
        return self._json(200, {"ok": True})

    # ---- 具体实现 ----
    def _list_pages(self):
===== PAGE LIST/GET (app.py 475-515) =====
    def _list_pages(self):
        items = []
        try:
            names = os.listdir(PAGES_DIR)
        except FileNotFoundError:
            names = []
        for fn in names:
            if not fn.endswith(".html"):
                continue
            name = fn[:-5]
            if not NAME_RE.match(name):
                continue
            full = os.path.join(PAGES_DIR, fn)
            try:
                st = os.stat(full)
            except OSError:
                continue
            items.append({"name": name, "bytes": st.st_size, "updated": int(st.st_mtime)})
        items.sort(key=lambda x: x["updated"], reverse=True)
        return self._json(200, {"pages": items})

    def _get_page(self, name):
        if not NAME_RE.match(name):
            return self._json(400, {"ok": False, "error": "bad name"})
        target = os.path.join(PAGES_DIR, name + ".html")
        if not os.path.isfile(target):
            return self._json(404, {"ok": False, "error": "no such page"})
        with open(target, "rb") as fh:
            data = fh.read()
        # 页面内容来自板子：放进 sandbox 里跑（保留脚本/表单/同源，避免把板子页当特权同源页）
        return self._send(200, data, "text/html; charset=utf-8", extra={
            "Content-Security-Policy": (
                "sandbox allow-scripts allow-popups allow-forms allow-modals "
                "allow-downloads allow-same-origin; default-src * data: blob: "
                "'unsafe-inline' 'unsafe-eval'"
            ),
            "X-Content-Type-Options": "nosniff",
            "Referrer-Policy": "no-referrer",
        })

    def _search(self, query):
===== grep X-Board-Key EVERYWHERE =====
/www/wwwroot/esp32/index.html
/opt/esp32-pages/app.py
/opt/esp32-pages/__pycache__/app.cpython-314.pyc
/opt/esp32-fw/n16r8/20261203-8bf9290-n16r8.bin
/opt/esp32-fw/n16r8/20261202-d41d993-n16r8.bin
/opt/esp32-fw/n16r8/20261202-n16r8-app.bin
/opt/esp32-fw/n16r8/20261203-e3218e6-n16r8.bin
/opt/esp32-fw/napt/20261203-d41d993-napt.bin
/opt/esp32-fw/napt/20261202-napt-app.bin
/opt/esp32-fw/napt/20261203-8bf9290-napt.bin
/opt/esp32-fw/napt/20261203-956d1a0-napt.bin
/opt/esp32-fw/napt/20261203-e3218e6-napt.bin
/opt/esp32-fw/napt/20261202-6bb334c-napt.bin
/opt/esp32-fw/napt/20261202-d41d993-napt.bin
===== USER.INI FILES =====
/www/wwwroot/dsh/.user.ini
/www/wwwroot/lean/.user.ini
/www/wwwroot/tmp-check/.user.ini
/www/wwwroot/esp32/.user.ini
/www/wwwroot/birthday18/.user.ini
/www/wwwroot/panel_ssl_site/.user.ini
/www/wwwroot/mon.zuoqirun.top/.user.ini
/www/wwwroot/go/.user.ini
/www/wwwroot/oscillofun/.user.ini
/www/wwwroot/xiangqi/.user.ini
/www/wwwroot/folia.zuoqirun.top/.user.ini
/www/wwwroot/review/.user.ini
===== GLOBAL 301 / http2https in nginx.conf =====
/www/server/panel/vhost/nginx/dsh.zuoqirun.top.conf:26:    location / { return 301 https://$host$request_uri; }
/www/server/panel/vhost/nginx/folia.zuoqirun.top.conf:31:    location / { return 301 https://$host$request_uri; }
/www/server/panel/vhost/nginx/go-fast.zuoqirun.top.conf:11:    location / { return 301 https://$host$request_uri; }
/www/server/panel/vhost/nginx/mon.zuoqirun.top.conf:20:        return 301 https://$host$request_uri;
/www/server/panel/vhost/nginx/scope.zuoqirun.top.conf:21:        return 301 https://$host$request_uri;
/www/server/panel/vhost/nginx/stats.zuoqirun.top.conf:20:        return 301 https://$host$request_uri;
/www/server/panel/vhost/nginx/xq-fast.zuoqirun.top.conf:10:    location / { return 301 https://$host$request_uri; }
===== VHOST SUMMARY: server_name + root + proxy_pass =====
ssh : head: parse error: 0
所在位置 行:26 字符: 33
+ ... .sh" -Raw | ssh -o StrictHostKeyChecking=accept-new -o PreferredAuthe ...
+                 ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
    + CategoryInfo          : NotSpecified: (head: parse error: 0:String) [], RemoteException
    + FullyQualifiedErrorId : NativeCommandError
```

## 7. Live endpoint checks, logs, vhost/root/proxy_pass table

```
===== VHOST SUMMARY: server_name + root + proxy_pass =====
xq-fast.zuoqirun.top.conf:8:    server_name xq-fast.zuoqirun.top;
xq-fast.zuoqirun.top.conf:17:    server_name xq-fast.zuoqirun.top;
xq-fast.zuoqirun.top.conf:25:        proxy_pass http://127.0.0.1:8091;
node_update_server_amap_companion.conf:5:   server_name amap-companion.zuoqirun.top;
node_update_server_amap_companion.conf:37:        root  /www/wwwroot/update_server_amap_companion;
node_update_server_amap_companion.conf:52:        proxy_pass http://127.0.0.1:8788;
node_update_server_wrongbook.conf:5:   server_name wrongbook.zuoqirun.top;
node_update_server_wrongbook.conf:37:        root  /www/wwwroot/update_server_wrongbook;
node_update_server_wrongbook.conf:52:        proxy_pass http://127.0.0.1:8791;
mon.zuoqirun.top.conf:10:    server_name mon.zuoqirun.top;
mon.zuoqirun.top.conf:14:        root /www/wwwroot/mon.zuoqirun.top;
mon.zuoqirun.top.conf:28:    server_name mon.zuoqirun.top;
mon.zuoqirun.top.conf:54:        proxy_pass http://127.0.0.1:19999;
node_ota_sync.conf:5:   server_name ota.zuoqirun.top;
node_ota_sync.conf:37:        root  /www/wwwroot/ota_sync;
node_ota_sync.conf:52:        proxy_pass http://127.0.0.1:8798;
lean.zuoqirun.top.conf:5:    server_name lean.zuoqirun.top;
lean.zuoqirun.top.conf:7:    root /www/wwwroot/lean;
lean.zuoqirun.top.conf:24:        proxy_pass http://127.0.0.1:8092;
bt.zuoqirun.top.conf:8:    server_name bt.zuoqirun.top;
bt.zuoqirun.top.conf:10:    root /www/wwwroot/panel_ssl_site;
dsh-web.conf:4:    server_name _;
dsh-web.conf:11:        proxy_pass http://127.0.0.1:3081;
python_qxs_radio.conf:6:    server_name bjqxs-radio.blackmi.top qxs-radio.blackmi.top ipv6-qxs-radio.blackmi.top *.blackmi.top;
python_qxs_radio.conf:8:    root /srv/qxs-radio/app;
python_qxs_radio.conf:50:        root /www/wwwroot/java_node_ssl;
stats.zuoqirun.top.conf:10:    server_name stats.zuoqirun.top;
stats.zuoqirun.top.conf:14:        root /www/wwwroot/stats.zuoqirun.top;
stats.zuoqirun.top.conf:28:    server_name stats.zuoqirun.top;
stats.zuoqirun.top.conf:45:        proxy_pass http://127.0.0.1:7891;
192.168.1.60.conf:5:    server_name 192.168.1.60;
192.168.1.60.conf:7:    root /www/wwwroot/panel_ssl_site;
xiangqi.zuoqirun.top.conf:5:    server_name xiangqi.zuoqirun.top;
xiangqi.zuoqirun.top.conf:18:        proxy_pass http://127.0.0.1:8091;
go-fast.zuoqirun.top.conf:9:    server_name go-fast.zuoqirun.top;
go-fast.zuoqirun.top.conf:18:    server_name go-fast.zuoqirun.top;
go-fast.zuoqirun.top.conf:26:        proxy_pass http://127.0.0.1:8090;
includes/dsh-proxy.conf:5:        proxy_pass http://127.0.0.1:3081;
esp32.zuoqirun.top.conf:5:    server_name esp32.zuoqirun.top;
esp32.zuoqirun.top.conf:7:    root /www/wwwroot/esp32;
esp32.zuoqirun.top.conf:24:        proxy_pass http://127.0.0.1:8093/api/fw;
esp32.zuoqirun.top.conf:44:        proxy_pass http://127.0.0.1:8093/api/fw/publish;
esp32.zuoqirun.top.conf:60:        proxy_pass http://127.0.0.1:8093;
esp32.zuoqirun.top.conf:75:        proxy_pass http://127.0.0.1:8093/healthz;
node_update_lyrics.conf:5:   server_name lyrics-companion.zuoqirun.top;
node_update_lyrics.conf:37:        root  /www/wwwroot/update_lyrics;
node_update_lyrics.conf:52:        proxy_pass http://127.0.0.1:8790;
phpfpm_status.conf:3:	server_name 127.0.0.1;
python_qxs_radio_ipv6.conf:9:    server_name bjqxs-radio.blackmi.top qxs-radio.blackmi.top ipv6-qxs-radio.blackmi.top *.blackmi.top;
0.default.conf:5:    server_name _;
0.default.conf:7:    root /www/server/nginx/html;
scope.zuoqirun.top.conf:11:    server_name scope.zuoqirun.top;
scope.zuoqirun.top.conf:15:        root /www/wwwroot/oscillofun-acme;
scope.zuoqirun.top.conf:32:    server_name scope.zuoqirun.top;
scope.zuoqirun.top.conf:42:    root /www/wwwroot/oscillofun;
scope.zuoqirun.top.conf:49:        root /www/wwwroot/oscillofun-acme;
weizening.zuoqirun.top.conf:5:    server_name weizening.zuoqirun.top;
weizening.zuoqirun.top.conf:7:    root /www/server/stop;
weizening.zuoqirun.top.conf:11:        root /www/server/stop;
dsh.zuoqirun.top.conf:16:    server_name dsh.zuoqirun.top;
dsh.zuoqirun.top.conf:20:        root /www/wwwroot/dsh-acme;
dsh.zuoqirun.top.conf:33:    server_name dsh.zuoqirun.top;
mcsm.zuoqirun.top.conf:5:    server_name mcsm.zuoqirun.top;
mcsm.zuoqirun.top.conf:7:    root /www/wwwroot/mcsm.zuoqirun.top;
mcsm.zuoqirun.top.conf:65:        proxy_pass http://localhost:23333;
review.zuoqirun.top.conf:4:    server_name review.zuoqirun.top;
review.zuoqirun.top.conf:6:    root /www/wwwroot/review;
node_Navi_Link.conf:5:   server_name navi-link.zuoqirun.top;
node_Navi_Link.conf:37:        root  /www/wwwroot/Navi-Link;
node_Navi_Link.conf:52:        proxy_pass http://127.0.0.1:3000;
go.zuoqirun.top.conf:5:    server_name go.zuoqirun.top;
go.zuoqirun.top.conf:18:        proxy_pass http://127.0.0.1:8090;
node_litematic_viewer.conf:5:    server_name litematic.zuoqirun.top;
node_litematic_viewer.conf:43:        root  /www/wwwroot/litematic.zuoqirun.top/app;
node_litematic_viewer.conf:58:        proxy_pass http://127.0.0.1:5180;
18.zuoqirun.top.conf:8:    server_name 18.zuoqirun.top;
18.zuoqirun.top.conf:10:    root /www/server/stop;
18.zuoqirun.top.conf:14:        root /www/server/stop;
node_zhuiju_search.conf:5:   server_name zhuiju.zuoqirun.top;
node_zhuiju_search.conf:43:        root  /www/wwwroot/zhuiju_search;
node_zhuiju_search.conf:58:        proxy_pass http://127.0.0.1:8787;
folia.zuoqirun.top.conf:21:    server_name folia.zuoqirun.top;
folia.zuoqirun.top.conf:25:        root /www/wwwroot/folia.zuoqirun.top;
folia.zuoqirun.top.conf:38:    server_name folia.zuoqirun.top;
folia.zuoqirun.top.conf:60:        proxy_pass http://127.0.0.1:18080;
===== GLOBAL 301 / http2https =====
/www/server/panel/vhost/nginx/dsh.zuoqirun.top.conf:26:    location / { return 301 https://$host$request_uri; }
/www/server/panel/vhost/nginx/folia.zuoqirun.top.conf:31:    location / { return 301 https://$host$request_uri; }
/www/server/panel/vhost/nginx/go-fast.zuoqirun.top.conf:11:    location / { return 301 https://$host$request_uri; }
/www/server/panel/vhost/nginx/mon.zuoqirun.top.conf:20:        return 301 https://$host$request_uri;
/www/server/panel/vhost/nginx/scope.zuoqirun.top.conf:21:        return 301 https://$host$request_uri;
/www/server/panel/vhost/nginx/stats.zuoqirun.top.conf:20:        return 301 https://$host$request_uri;
/www/server/panel/vhost/nginx/xq-fast.zuoqirun.top.conf:10:    location / { return 301 https://$host$request_uri; }
===== USER.INI =====
/www/wwwroot/dsh/.user.ini
/www/wwwroot/lean/.user.ini
/www/wwwroot/tmp-check/.user.ini
/www/wwwroot/esp32/.user.ini
/www/wwwroot/birthday18/.user.ini
/www/wwwroot/panel_ssl_site/.user.ini
/www/wwwroot/mon.zuoqirun.top/.user.ini
/www/wwwroot/go/.user.ini
/www/wwwroot/oscillofun/.user.ini
/www/wwwroot/xiangqi/.user.ini
===== LIVE ENDPOINT CHECKS (read-only GET) =====
healthz via nginx80: 200
healthz body: {"ok": true}
api/pages NO key: 401
api/pages WITH key: {"pages": [{"name": "persist-two", "bytes": 732, "updated": 1796535689}, {"name": "persist-test", "bytes": 964, "updated": 1796535579}, {"name": "demo-skill", "bytes": 491, "updated": 1796534865}, {"name": "stack-tower", "bytes": 29149, "updated": 1796400651}, {"name": "pulse-grid", "bytes": 31366, 
public/pages: {"pages": [{"name": "persist-two", "bytes": 732, "updated": 1796535689}, {"name": "persist-test", "bytes": 964, "updated": 1796535579}, {"name": "demo-skill", "bytes": 491, "updated": 1796534865}, {"n
/p/demo-skill: 200
===== LOGS =====
-rwx------ 1 www www  14380 Dec  5 23:47 /www/wwwlogs/esp32.zuoqirun.top.error.log
-rwx------ 1 www www 523846 Dec  6 20:08 /www/wwwlogs/esp32.zuoqirun.top.log
--- journald ---
Dec 06 13:41:05 ser8-home python3[4189893]: 127.0.0.1 - "GET /api/pages HTTP/1.1" 200 -
Dec 06 13:41:06 ser8-home python3[4189893]: 127.0.0.1 - "GET /api/pages HTTP/1.1" 200 -
Dec 06 13:41:29 ser8-home python3[4189893]: 127.0.0.1 - "PUT /api/pages/persist-two HTTP/1.1" 200 -
Dec 06 20:08:58 ser8-home python3[4189893]: 127.0.0.1 - "GET /healthz HTTP/1.1" 200 -
Dec 06 20:08:58 ser8-home python3[4189893]: 127.0.0.1 - "GET /healthz HTTP/1.1" 200 -
Dec 06 20:08:58 ser8-home python3[4189893]: 127.0.0.1 - "GET /api/pages HTTP/1.1" 401 -
Dec 06 20:08:58 ser8-home python3[4189893]: 127.0.0.1 - "GET /api/pages HTTP/1.1" 200 -
Dec 06 20:08:58 ser8-home python3[4189893]: 127.0.0.1 - "GET /api/public/pages HTTP/1.1" 200 -
--- logrotate for esp32 ---
ssh : bash: line 23: $'head\r': command not found
所在位置 行:29 字符: 33
+ ... .sh" -Raw | ssh -o StrictHostKeyChecking=accept-new -o PreferredAuthe ...
+                 ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
    + CategoryInfo          : NotSpecified: (bash: line 23: ...mmand not found:String) [], RemoteException
    + FullyQualifiedErrorId : NativeCommandError
```

## 8. index.html auth doc, lsattr, python env, access log

```
===== index.html X-Board-Key usage =====
92-  <p class="lead">
93-    这块板子把网页推到这里，再从任意设备打开同一个地址。服务只监听本机
94-    <code>127.0.0.1:8093</code>，对外由 nginx 反代 + EdgeOne CDN 收口。写操作和
95:    <code>/api/pages*</code> 要带 <code>X-Board-Key</code>，下面的网页和
96-    <code>/api/public/pages</code> 完全公开。
97-  </p>
98-
--
158-
159-  <h2>curl 速查</h2>
160-<pre><span class="c"># 统一的请求头（key 由板子固件保存，不写在网页里）</span>
161:K='X-Board-Key: &lt;你的 32 位十六进制 key&gt;'
162-
163-<span class="c"># 1) 健康检查</span>
164-curl -s https://<span class="k">$HOST</span>/healthz
--
198-  <h2>错误码</h2>
199-  <table>
200-    <tr><th>状态</th><th>含义</th></tr>
201:    <tr><td><code>401</code></td><td><code>X-Board-Key</code> 缺失或不匹配</td></tr>
202-    <tr><td><code>400</code></td><td>页面名不合规、请求体为空或不是 UTF-8</td></tr>
203-    <tr><td><code>404</code></td><td>页面不存在</td></tr>
204-    <tr><td><code>413</code></td><td>请求体超过 512 KB</td></tr>
===== lsattr .user.ini =====
----i---------e------- /www/wwwroot/esp32/.user.ini
open_basedir=/www/wwwroot/esp32/:/tmp/--- esp32 site root ---
total 36
drwxr-xr-x  2 www  www   4096 Dec  1 22:57 .
drwxr-xr-x 30 root root  4096 Dec  5 20:12 ..
-rw-r--r--  1 www  www      1 Dec  1 22:57 .htaccess
-rw-r--r--  1 root root    38 Dec  1 22:57 .user.ini
-rw-r--r--  1 www  www    138 Dec  1 22:57 404.html
-rw-r--r--  1 www  www  12924 Dec  2 06:40 index.html
===== PYTHON ENV =====
pip3: pip 25.1.1 from /usr/lib/python3/dist-packages/pip (python 3.14)
venv module: ok
uwsgi: gunicorn: flask: Traceback (most recent call last):
  File "<string>", line 1, in <module>
    import flask; print(flask.__version__)
    ^^^^^^^^^^^^
ModuleNotFoundError: No module named 'flask'
fastapi: Traceback (most recent call last):
  File "<string>", line 1, in <module>
    import fastapi; print(fastapi.__version__)
    ^^^^^^^^^^^^^^
ModuleNotFoundError: No module named 'fastapi'
uvicorn: Traceback (most recent call last):
  File "<string>", line 1, in <module>
    import uvicorn; print(uvicorn.__version__)
    ^^^^^^^^^^^^^^
ModuleNotFoundError: No module named 'uvicorn'
--- PEP668 ---
/usr/lib/python3.14/EXTERNALLY-MANAGED
===== LOGROTATE =====
alternatives
apport
apt
bootlog
btmp
certbot
chrony
cloud-init-base
dpkg
dracut-core
lightdm
ops-aide
ops-backup
rsyslog
sane-utils
ubuntu-pro-client
ufw
unattended-upgrades
wtmp
===== ACCESS LOG: real client IP / proxy headers =====
240d:c010:77:7::56 - - [06/Dec/2026:19:51:46 +0800] "GET /p/ HTTP/1.1" 200 664 "-" "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/156.0.0.0 Safari/537.36"
240d:c010:77:b::7e - - [06/Dec/2026:20:02:37 +0800] "GET / HTTP/1.1" 304 0 "https://www.google.com/" "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/143.0.0.0 Safari/537.36"
127.0.0.1 - - [06/Dec/2026:20:08:58 +0800] "GET /api/pages HTTP/1.1" 401 38 "-" "curl/8.18.0"
127.0.0.1 - - [06/Dec/2026:20:08:58 +0800] "GET /api/pages HTTP/1.1" 200 1757 "-" "curl/8.18.0"
127.0.0.1 - - [06/Dec/2026:20:08:58 +0800] "GET /api/public/pages HTTP/1.1" 200 1757 "-" "curl/8.18.0"
127.0.0.1 - - [06/Dec/2026:20:08:58 +0800] "GET /p/demo-skill HTTP/1.1" 200 491 "-" "curl/8.18.0"
===== journald persistent? =====
Archived and active journals take up 768M in the file system.
===== nginx workers/listen for esp32 (443?) =====
ssh : bash: line 33: 1
所在位置 行:40 字符: 33
+ ... .sh" -Raw | ssh -o StrictHostKeyChecking=accept-new -o PreferredAuthe ...
+                 ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
    + CategoryInfo          : NotSpecified: (bash: line 33: 1:String) [], RemoteException
    + FullyQualifiedErrorId : NativeCommandError
 
: ambiguous redirect
```

## 9. 443 default server, log_format, port bind test 8093-8099

```
===== 443 default_server owners =====
--- which blocks listen 443 at all (first 12) ---
/www/server/panel/vhost/nginx/18.zuoqirun.top.conf
/www/server/panel/vhost/nginx/bt.zuoqirun.top.conf
/www/server/panel/vhost/nginx/dsh.zuoqirun.top.conf
/www/server/panel/vhost/nginx/folia.zuoqirun.top.conf
/www/server/panel/vhost/nginx/go-fast.zuoqirun.top.conf
/www/server/panel/vhost/nginx/mon.zuoqirun.top.conf
/www/server/panel/vhost/nginx/python_qxs_radio.conf
/www/server/panel/vhost/nginx/scope.zuoqirun.top.conf
/www/server/panel/vhost/nginx/stats.zuoqirun.top.conf
/www/server/panel/vhost/nginx/xq-fast.zuoqirun.top.conf
===== log_format with XFF? =====
1:log_format site_total escape=json '{'
log_format site_total escape=json '{'
            '"server_addr": "$server_addr",'
            '"server_port": $server_port,'
            '"host":"$http_host",'
            '"x_forwarded_for":"$http_x_forwarded_for",'
            '"x_real_ip":"$http_x_real_ip",'
            '"x_forwarded":"$http_x_forwarded",'
            '"forwarded_for":"$http_forwarded_for",'
            '"forwarded":"$http_forwarded",'
            '"true_client_ip":"$http_true_client_ip",'
            '"client_ip":"$http_client_ip",'
            '"ali_cdn_real_ip":"$http_ali_cdn_real_ip",'
            '"cdn_src_ip":"$http_cdn_src_ip",'
            '"cdn_real_ip":"$http_cdn_real_ip",'
            '"cf_connecting_ip":"$http_cf_connecting_ip",'
            '"x_cluster_client_ip":"$http_x_cluster_client_ip",'
            '"wl_proxy_client_ip":"$http_wl_proxy_client_ip",'
            '"proxy_client_ip":"$http_proxy_client_ip",'
            '"remote_addr":"$remote_addr",'
            '"remote_port":$remote_port,'
===== X-Forwarded-For seen by backend (last 3 non-loopback) =====
--- distinct remote_addr prefixes (edge IPs) ---
127.0.0.1
240d:c010:64:7::58
240d:c010:72:1::9f
240d:c010:77:7::56
240d:c010:77:8::a8
240d:c010:77:b::7e
240d:c010:fb:3::58
240d:c010:fb:3::5b
===== PORT BIND TEST 8093-8099 (ephemeral, closes immediately) =====
ssh : bash: line 27: warning: here-document at line 16 delimited by end-of-file (wanted `PYEOF')
所在位置 行:34 字符: 33
+ ... .sh" -Raw | ssh -o StrictHostKeyChecking=accept-new -o PreferredAuthe ...
+                 ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
    + CategoryInfo          : NotSpecified: (bash: line 27: ...wanted `PYEOF'):String) [], RemoteException
    + FullyQualifiedErrorId : NativeCommandError
 
8093 IN USE Address already in use
8094 FREE
8095 FREE
8096 FREE
8097 FREE
8098 FREE
8099 IN USE Address already in use
Traceback (most recent call last):
  File "<stdin>", line 11, in <module>
NameError: name 'PYEOF' is not defined
```

## 10. Public DNS + TLS fronting for esp32.zuoqirun.top (run from Windows host)

```
PS> Resolve-DnsName esp32.zuoqirun.top
esp32.zuoqirun.top              CNAME esp32.zuoqirun.top.eo.dnse4.com
esp32.zuoqirun.top.eo.dnse4.com A     43.174.246.56
esp32.zuoqirun.top.eo.dnse4.com A     43.174.247.56
esp32.zuoqirun.top.eo.dnse4.com AAAA  240d:c010:18:3::a2
esp32.zuoqirun.top.eo.dnse4.com AAAA  240d:c010:81:2:2c00::dd

PS> curl.exe -sS -D - https://esp32.zuoqirun.top/healthz
HTTP/1.1 200 OK
Server: nginx
Content-Type: application/json; charset=utf-8
Access-Control-Allow-Origin: *
Cache-Control: no-store
Content-Length: 12
EO-LOG-UUID: 4950403204084015741
EO-Cache-Status: MISS
NEL: {"success_fraction":0.1,"report_to":"eo-nel","max_age":604800}
Report-To: {"endpoints":[{"url":"https://nel.teo-rum.com/eo-cgi/nel"},"group":"eo-nel","max_age":604800}]
```

Interpretation: the `eo.dnse4.com` CNAME plus `EO-*` headers prove **Tencent Cloud EdgeOne** terminates TLS publicly.
The origin vhost has only `listen 80; listen [::]:80;` -- no `listen 443`, no `ssl_certificate`, and no certificate exists
in `/etc/letsencrypt/renewal/` or `/www/server/panel/vhost/cert/` for this domain. EdgeOne pulls from origin over plain HTTP :80.

Consequence: `$remote_addr` in `/www/wwwlogs/esp32.zuoqirun.top.log` is the EdgeOne edge node, not the board. Every
non-loopback first column in that log is `240d:c010:*` (Tencent edge IPv6). Real client IP only travels in `X-Forwarded-For`,
and `app.py` never reads it.

## 11. Unverified / failed probes (stated for honesty)

- `grep -rln esp32 /etc/logrotate.d/` produced no match output before the command hit the CRLF glitch; treat
  "no logrotate rule for /www/wwwlogs/esp32.zuoqirun.top.log" as likely but not proven.
- `/www/server/panel/vhost/nginx/well-known/esp32.zuoqirun.top.conf` (included by the vhost) printed empty -- it exists but
  carries no visible directives.