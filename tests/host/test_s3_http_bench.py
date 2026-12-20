"""Local protocol tests; no target board or external network is used."""
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("bench", ROOT / "tools/s3_http_bench.py")
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)

class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *_): pass
    def do_GET(self):
        data = b"protected" if self.path == "/query?id=7" and self.headers.get("Cookie") == "sid=test-secret" else b"public"
        self.send_response(200)
        self.send_header("Content-Length", str(20 if self.path == "/drip" else len(data)))
        self.end_headers()
        try:
            if self.path == "/drip":
                for _ in range(20):
                    self.wfile.write(b"x"); self.wfile.flush(); time.sleep(0.04)
            else:
                self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError): pass
    def do_POST(self):
        data = self.rfile.read(int(self.headers.get("Content-Length", "0")))
        self.send_response(200 if self.path == "/api/echo" else 404)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

class BenchTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        cls.server.daemon_threads = True
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()
        cls.url = "http://127.0.0.1:%d" % cls.server.server_port
    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown(); cls.server.server_close(); cls.thread.join()
    def test_query_cookie_and_connection_reuse(self):
        client = bench.Client(self.url + "/query?id=7", 2,
            hashlib.sha256(b"protected").hexdigest(), strategy="keepalive",
            headers={"Cookie": "sid=test-secret"})
        try:
            rows = [client.request(), client.request()]
            self.assertEqual([r["error"] for r in rows], [None, None])
            self.assertEqual([r["connection"] for r in rows], ["new", "reuse"])
            self.assertEqual(bench.summary(rows)["success"], 2)
        finally: client.close()
    def test_binary_echo(self):
        data = bytes(range(256)) * 256
        client = bench.Client(self.url + "/api/echo", 2, hashlib.sha256(data).hexdigest(), method="POST", body=data)
        row = client.request()
        self.assertIsNone(row["error"])
        self.assertEqual(row["bytes"], 65536)
    def test_wrong_content_is_failure(self):
        self.assertEqual(bench.request(self.url + "/", 2, "wrong")["error"], "wrong_content")
    def test_drip_cannot_defeat_deadline(self):
        start = time.perf_counter()
        row = bench.request(self.url + "/drip", 0.16, idle_timeout=0.1)
        self.assertEqual(row["error"], "deadline")
        self.assertLess(time.perf_counter() - start, 0.6)
    def test_https_keeps_verification(self):
        context = bench.ssl.create_default_context()
        client = bench.Client("https://127.0.0.1/path", 2, ssl_context=context)
        with patch.object(bench.http.client, "HTTPSConnection") as constructor:
            client._new_connection(1)
            self.assertIs(constructor.call_args.kwargs["context"], context)
            self.assertTrue(context.check_hostname)
            self.assertEqual(context.verify_mode, bench.ssl.CERT_REQUIRED)
    def test_cli_cookie_never_saved(self):
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / "result.jsonl"
            result = subprocess.run([sys.executable, str(ROOT / "tools/s3_http_bench.py"),
                self.url + "/api/echo", "--echo-bytes", "1024", "--connection", "keepalive",
                "--count", "4", "--clients", "2", "--rounds", "1", "--output", str(target)],
                env={**os.environ, "ESP_BENCH_COOKIE": "sid=test-secret"}, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            text = target.read_text()
            self.assertNotIn("test-secret", text + result.stdout + result.stderr)
            records = [json.loads(line) for line in text.splitlines()]
            self.assertTrue(records[0]["authenticated"])
            self.assertEqual(records[-1]["success"], 4)
            self.assertGreater(records[-1]["body_mbps"], 0)

if __name__ == "__main__": unittest.main()
