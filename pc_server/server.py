# OTA PC 端 HTTP 服务器（局域网）
# 用法：在本目录打开命令行运行  python server.py
# 网页控制台：浏览器打开 http://<本机IP>:8080/
import http.server
import socketserver
import json
import os

PORT = 8080


class Handler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def do_GET(self):
        if self.path == "/api/list":
            files = []
            for name in sorted(os.listdir(".")):
                if name.endswith(".bin"):
                    files.append({"name": name, "size": os.path.getsize(name)})
            body = json.dumps(files).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        super().do_GET()


if __name__ == "__main__":
    with socketserver.ThreadingTCPServer(("", PORT), Handler) as httpd:
        print(f"OTA server running on port {PORT}")
        print(f"网页控制台: http://localhost:{PORT}/")
        print("固件接口:  http://<本机IP>:8080/api/list")
        httpd.serve_forever()
