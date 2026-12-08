"""Serve the local MyPlacer dashboard and launch the existing run.sh workflow."""

import argparse
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import threading
import time
from urllib.parse import unquote, urlsplit

WEB = Path(__file__).resolve().parent
ROOT = WEB.parent
METHODS = {"cluster", "random", "quadratic"}
RUN_NAME = re.compile(r"run-[1-9][0-9]*")
ARTIFACTS = {
    "before": ("images/before-legalize.bmp", "image/bmp"),
    "final": ("images/final.bmp", "image/bmp"),
    "gds": ("gds/final.gds", "application/octet-stream"),
    "pl": ("placement/final.pl", "text/plain; charset=utf-8"),
    "report": ("reports/final.json", "application/json"),
    "iterations": ("logs/global-iterations.csv", "text/csv; charset=utf-8"),
    "log": ("logs/run.log", "text/plain; charset=utf-8"),
    "build": ("logs/build.log", "text/plain; charset=utf-8"),
}
STATIC = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/app.js": ("app.js", "text/javascript; charset=utf-8"),
    "/gds.js": ("gds.js", "text/javascript; charset=utf-8"),
    "/style.css": ("style.css", "text/css; charset=utf-8"),
}
STAGES = (
    "正在构建 Release 版", "读取 Bookshelf 算例", "执行初始布局",
    "执行全局布局", "执行合法化与复查", "导出布局、图像和报告",
)
lock = threading.Lock()
job = None


def valid_case(name):
    return isinstance(name, str) and bool(name) and name not in {".", ".."} and not any(
        char in "/\\:" or not char.isprintable() for char in name
    )


def contained(path, root):
    return path.resolve().is_relative_to(root.resolve())


def cases():
    data = ROOT / "test_data"
    if not data.is_dir():
        return []
    return sorted(path.name for path in data.iterdir()
                  if valid_case(path.name) and path.is_dir() and contained(path, data) and (
                      (path / (path.name + ".aux")).is_file()
                      or len([p for p in path.glob("*.aux") if p.is_file()]) == 1))


def run_directory(case, run):
    if valid_case(case) and RUN_NAME.fullmatch(run):
        path = ROOT / "res" / case / run
        if path.is_dir() and contained(path, ROOT / "res"):
            return path
    return None


def read_report(directory):
    if directory is None:
        return None
    path = directory / ARTIFACTS["report"][0]
    if not contained(path, directory):
        return None
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else None
    except (OSError, ValueError):
        return None


def saved_runs():
    root = ROOT / "res"
    if not root.is_dir():
        return []
    results = []
    for case in root.iterdir():
        if not case.is_dir() or not contained(case, root):
            continue
        for path in case.iterdir():
            if run_directory(case.name, path.name) is None:
                continue
            report = read_report(path)
            if report is not None:
                results.append({
                    "case": case.name, "run": path.name,
                    "method": report.get("initial_method"),
                    "mtime": (path / ARTIFACTS["report"][0]).stat().st_mtime,
                })
    return sorted(results, key=lambda item: item["mtime"], reverse=True)


def run_layout(current):
    error = None
    try:
        with subprocess.Popen(
            ["bash", str(ROOT / "run.sh"), current["case"], current["method"]],
            cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, encoding="utf-8", errors="replace",
        ) as proc:
            for line in proc.stdout:
                line = line.rstrip()
                with lock:
                    current["messages"] = (current["messages"] + [line])[-12:]
                    for index, stage in enumerate(STAGES):
                        if line.removeprefix("[进度] ").startswith(stage):
                            current["stage"] = index
                            current["detail"] = line.removeprefix("[进度] ")
                            break
                    if line.startswith("结果目录 "):
                        path = Path(line.removeprefix("结果目录 "))
                        directory = run_directory(current["case"], path.name)
                        if directory and directory.resolve() == path.resolve():
                            current["run"] = path.name
                    if "完整日志见 " in line:
                        path = Path(line.split("完整日志见 ", 1)[1])
                        if path.name in {"run.log", "build.log"}:
                            directory = run_directory(current["case"], path.parent.parent.name)
                            if directory and (ROOT / path).resolve().parent.parent == directory.resolve():
                                current["run"] = directory.name
                                current["error_log"] = "build" if path.name == "build.log" else "log"
                    if line.startswith("ERROR:"):
                        error = line
            code = proc.wait()
        if code:
            error = error or f"布局脚本退出，状态码 {code}。"
        elif not current["run"] or read_report(run_directory(current["case"], current["run"])) is None:
            error = "脚本已结束，结果报告缺失或无法读取。"
    except (OSError, ValueError) as exc:
        error = str(exc)
    finally:
        with lock:
            current["state"] = "failed" if error else "done"
            current["error"] = error
            current["elapsed"] = time.monotonic() - current["started"]


class Dashboard(BaseHTTPRequestHandler):
    def setup(self):
        super().setup()
        self.connection.settimeout(20)

    def json(self, data, code=200):
        body = json.dumps(data, ensure_ascii=False, allow_nan=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def file(self, path, mime, attachment=False):
        try:
            with path.open("rb") as file:
                self.send_response(200)
                self.send_header("Content-Type", mime)
                self.send_header("Content-Length", str(os.fstat(file.fileno()).st_size))
                self.send_header("Cache-Control", "no-store")
                self.send_header("X-Content-Type-Options", "nosniff")
                if attachment:
                    self.send_header("Content-Disposition", f'attachment; filename="{path.name}"')
                self.end_headers()
                shutil.copyfileobj(file, self.wfile)
        except FileNotFoundError:
            self.json({"error": "文件不存在。"}, 404)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def local_request(self):
        host = self.headers.get("Host", "")
        port = self.server.server_port
        return host in {f"localhost:{port}", f"127.0.0.1:{port}"} and self.headers.get(
            "Origin", f"http://{host}"
        ) == f"http://{host}"

    def do_GET(self):
        if not self.local_request():
            return self.json({"error": "请通过本机 localhost 访问。"}, 403)
        url = urlsplit(self.path)
        if url.path in STATIC:
            filename, mime = STATIC[url.path]
            return self.file(WEB / filename, mime)
        if url.path == "/api/cases":
            return self.json(cases())
        if url.path == "/api/runs":
            return self.json(saved_runs())
        if url.path == "/api/job":
            with lock:
                data = dict(job) if job else None
            if data and data["state"] == "running":
                data["elapsed"] = time.monotonic() - data["started"]
            return self.json(data)
        parts = [unquote(part) for part in url.path.strip("/").split("/")]
        if len(parts) == 5 and parts[:2] == ["api", "runs"]:
            directory = run_directory(parts[2], parts[3])
            artifact = ARTIFACTS.get(parts[4])
            if directory and artifact:
                relative_path, mime = artifact
                path = directory / relative_path
                if path.is_file() and contained(path, directory):
                    return self.file(path, mime, url.query == "download")
        return self.json({"error": "资源不存在。"}, 404)

    def do_POST(self):
        global job
        if not self.local_request():
            return self.json({"error": "请通过本机 localhost 访问。"}, 403)
        if self.path != "/api/job":
            return self.json({"error": "接口不存在。"}, 404)
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if self.headers.get_content_type() != "application/json" or not (0 < length <= 4096):
                raise ValueError
            payload = json.loads(self.rfile.read(length))
            case, method = payload["case"], payload["method"]
        except (ValueError, KeyError, TypeError):
            return self.json({"error": "无效的布局参数。"}, 400)
        if not valid_case(case) or case not in cases() or not isinstance(method, str) or method not in METHODS:
            return self.json({"error": "请选择 test_data 中的有效算例和初始化方法。"}, 400)
        with lock:
            if job and job["state"] == "running":
                return self.json({"error": "当前有一个布局任务正在运行。"}, 409)
            job = {
                "case": case, "method": method, "run": None, "state": "running",
                "stage": 0, "detail": "正在准备构建", "messages": [], "elapsed": 0,
                "started": time.monotonic(), "started_at": datetime.now(timezone.utc).isoformat(),
            }
            data = dict(job)
            threading.Thread(target=run_layout, args=(job,), daemon=True).start()
        return self.json(data, 202)

    def log_message(self, _format, *_args):
        pass


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    with ThreadingHTTPServer(("127.0.0.1", args.port), Dashboard) as server:
        print(f"MyPlacer 网页已启动：http://localhost:{server.server_port}", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
