#!/usr/bin/env python3
"""
Servidor de prueba local para testear monitor_historial.html y monitor.html
- Sirve archivos desde ./data/
- Actúa como proxy hacia el ESP32 en ESP32_HOST para las rutas de la API
- Permite abrir http://localhost:8080/monitor_historial.html directamente

Uso:
    python3 test_server.py
    python3 test_server.py --host 192.168.1.118 --port 8080
"""

import http.server
import urllib.request
import urllib.error
import urllib.parse
import os
import argparse
import sys

# ── Configuración ─────────────────────────────────────────────────────────────
DEFAULT_ESP32_HOST = "http://192.168.1.118"
DEFAULT_PORT = 8044
DATA_DIR = os.path.join(os.path.dirname(__file__), "data")

# Rutas que se redirigen al ESP32 (proxy)
PROXY_PATHS = [
    "/temp_log.txt",
    "/status",
    "/set_valores",
    "/get_log",
    "/clear_log",
    "/get_graph_data",
    "/set_calibration",
    "/raw_temp",
    "/set_backup_server",
    "/Borrar_file",
    "/load_file",
    "/OTA",
    "/force_ventilador",
    "/auto_mode",
    "/controlajax",
]

CONTENT_TYPES = {
    ".html": "text/html; charset=utf-8",
    ".css": "text/css",
    ".js": "application/javascript",
    ".json": "application/json",
    ".txt": "text/plain; charset=utf-8",
    ".png": "image/png",
    ".svg": "image/svg+xml",
    ".ico": "image/x-icon",
    ".woff": "font/woff",
    ".woff2": "font/woff2",
}


class ProxyHandler(http.server.BaseHTTPRequestHandler):
    esp32_host = DEFAULT_ESP32_HOST

    def log_message(self, format, *args):
        # Color output
        method = self.command if hasattr(self, "command") else "?"
        print(f"  \033[36m{self.address_string()}\033[0m  {format % args}")

    def send_cors_headers(self):
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "*")

    def do_OPTIONS(self):
        self.send_response(200)
        self.send_cors_headers()
        self.end_headers()

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path

        # Ruta raíz → monitor_historial.html
        if path == "/" or path == "":
            path = "/monitor_historial.html"

        # ¿Es una ruta de API / proxy?
        is_proxy = any(path.startswith(p) for p in PROXY_PATHS)

        if is_proxy:
            self._proxy_request(self.path)
        else:
            self._serve_file(path)

    def _proxy_request(self, path):
        target_url = self.esp32_host + path
        print(f"  \033[33m→ PROXY\033[0m  {target_url}")
        try:
            req = urllib.request.Request(target_url, headers={"User-Agent": "TestProxy/1.0"})
            with urllib.request.urlopen(req, timeout=10) as resp:
                data = resp.read()
                content_type = resp.headers.get("Content-Type", "text/plain")
                self.send_response(resp.status)
                self.send_header("Content-Type", content_type)
                self.send_header("Content-Length", str(len(data)))
                self.send_cors_headers()
                self.end_headers()
                self.wfile.write(data)
        except urllib.error.HTTPError as e:
            body = e.read()
            self.send_response(e.code)
            self.send_header("Content-Type", "text/plain")
            self.send_cors_headers()
            self.end_headers()
            self.wfile.write(body)
        except Exception as e:
            msg = f"Error de proxy: {e}".encode()
            self.send_response(502)
            self.send_header("Content-Type", "text/plain")
            self.send_cors_headers()
            self.end_headers()
            self.wfile.write(msg)

    def _serve_file(self, path):
        # Quitar leading slash y limpiar
        rel_path = path.lstrip("/")
        file_path = os.path.join(DATA_DIR, rel_path)
        file_path = os.path.normpath(file_path)

        # Seguridad: no salir del directorio data/
        if not file_path.startswith(os.path.normpath(DATA_DIR)):
            self.send_error(403, "Forbidden")
            return

        if not os.path.isfile(file_path):
            # Intentar con index.html del mismo directorio
            index = os.path.join(DATA_DIR, "index.html")
            if os.path.isfile(index):
                file_path = index
            else:
                print(f"  \033[31m✗ 404\033[0m  {file_path}")
                self.send_error(404, f"File not found: {rel_path}")
                return

        ext = os.path.splitext(file_path)[1].lower()
        content_type = CONTENT_TYPES.get(ext, "application/octet-stream")

        try:
            with open(file_path, "rb") as f:
                data = f.read()
            print(f"  \033[32m✓ Sirve\033[0m  {os.path.relpath(file_path, DATA_DIR)}")
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            self.send_cors_headers()
            self.end_headers()
            self.wfile.write(data)
        except Exception as e:
            self.send_error(500, str(e))


def main():
    parser = argparse.ArgumentParser(description="Servidor de prueba para htmls del ESP32")
    parser.add_argument("--host", default=DEFAULT_ESP32_HOST, help=f"Host del ESP32 (default: {DEFAULT_ESP32_HOST})")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help=f"Puerto local (default: {DEFAULT_PORT})")
    args = parser.parse_args()

    ProxyHandler.esp32_host = args.host.rstrip("/")

    if not os.path.isdir(DATA_DIR):
        print(f"\033[31m✗ No se encontró el directorio data/: {DATA_DIR}\033[0m")
        sys.exit(1)

    print(f"\033[1m\033[32m═══════════════════════════════════════════\033[0m")
    print(f"\033[1m  🖥  Servidor de prueba ACNXD\033[0m")
    print(f"\033[32m═══════════════════════════════════════════\033[0m")
    print(f"  📁 Sirviendo archivos desde:  {DATA_DIR}")
    print(f"  🔗 Proxy API hacia:            {ProxyHandler.esp32_host}")
    print(f"  🌐 Abre en el navegador:")
    print(f"     http://localhost:{args.port}/monitor_historial.html")
    print(f"     http://localhost:{args.port}/monitor.html")
    print(f"     http://localhost:{args.port}/index.html")
    print(f"\033[32m═══════════════════════════════════════════\033[0m")
    print(f"  Ctrl+C para detener\n")

    server = http.server.HTTPServer(("0.0.0.0", args.port), ProxyHandler)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n\033[33m  Servidor detenido.\033[0m")


if __name__ == "__main__":
    main()
