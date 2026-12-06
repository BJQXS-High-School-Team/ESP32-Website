"""Render a published app in headless Chrome and read what its script concluded.

`--virtual-time-budget` is what lets the async fetch settle before the DOM is
dumped; without it the page is captured while the promise is still pending.
"""
import subprocess, sys, re

IP = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'
URL = sys.argv[2] if len(sys.argv) > 2 else 'http://%s/a/probe/' % IP
CHROME = r'C:\Program Files\Google\Chrome\Application\chrome.exe'

out = subprocess.run(
    [CHROME, '--headless=new', '--disable-gpu', '--no-sandbox',
     '--virtual-time-budget=4000', '--dump-dom', URL],
    capture_output=True, timeout=90)

dom = out.stdout.decode('utf-8', 'replace')
m = re.search(r'<p id="out">([^<]*)</p>', dom)
print('verdict:', m.group(1) if m else '(no #out element)')
print('dom bytes:', len(dom))
