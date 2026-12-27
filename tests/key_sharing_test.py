"""The server gives its admin key only to the web UI of the Compose file.

Usage: python3 tests/key_sharing_test.py <snapllm binary>
"""

import json
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

CHOSEN_KEY = "chosen-key-" + "k" * 32
DOCKER = {"SNAPLLM_NETWORK_GUARD": "loopback-port-publish"}
COMPOSE = {**DOCKER, "SNAPLLM_SHARE_LOCAL_KEY": "1"}
PROXY = {"SNAPLLM_NETWORK_GUARD": "reverse-proxy", "SNAPLLM_SHARE_LOCAL_KEY": "1"}


def get(port, path, headers=None):
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", headers=headers or {})
    try:
        with urllib.request.urlopen(request, timeout=10) as reply:
            return reply.status, reply.read().decode()
    except urllib.error.HTTPError as error:
        return error.code, error.read().decode()


def run(binary, folder, settings, checks):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    key_file = folder / "api_key"
    env = {name: value for name, value in os.environ.items() if not name.startswith("SNAPLLM_")}
    env.update({"HOME": str(folder), "XDG_CONFIG_HOME": str(folder / "config"),
                "APPDATA": str(folder / "config"), "LOCALAPPDATA": str(folder / "config"),
                "USERPROFILE": str(folder), "SNAPLLM_API_KEY_FILE": str(key_file), **settings})
    with open(folder / "server.log", "wb") as log:
        process = subprocess.Popen(
            [binary, "--server", "--host", "0.0.0.0", "--port", str(port),
             "--workspace-root", str(folder / "workspace")],
            env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            for _ in range(100):
                try:
                    if get(port, "/health")[0] == 200:
                        break
                except OSError:
                    pass
                time.sleep(0.2)
            else:
                raise RuntimeError("The server did not start:\n" + (folder / "server.log").read_text(errors="replace"))
            return checks(port, key_file)
        finally:
            process.terminate()
            try:
                process.wait(20)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


def main():
    binary = os.path.abspath(sys.argv[1])
    path = "/api/v1/auth/bootstrap"
    failures = []

    def check(passed, name):
        print("PASS" if passed else "FAIL", name)
        if not passed:
            failures.append(name)

    def refused(name):
        def checks(port, _):
            for host in ("localhost", "127.0.0.1", "[::1]:6930"):
                status, text = get(port, path, {"Host": host})
                check(status == 403 and "api_key" not in text, f"{name}: no key for Host {host}")
        return checks

    def compose(port, key_file):
        status, text = get(port, path)
        key = key_file.read_text().strip()
        check(status == 200 and json.loads(text)["api_key"] == key, "Compose: the web UI gets the generated key")
        for headers in ({"Host": "snapllm.example.com"}, {"X-Forwarded-For": "203.0.113.5"},
                        {"X-Real-IP": "203.0.113.5"}, {"Forwarded": "for=203.0.113.5"}, {"Via": "1.1 proxy"}):
            status, text = get(port, path, headers)
            check(status == 403 and key not in text, f"Compose: no key for {headers}")
        check(get(port, "/api/v1/models")[0] == 401, "Compose: other requests need the key")
        check(get(port, "/api/v1/models", {"Authorization": "Bearer " + key})[0] == 200, "Compose: the key works")

    cases = ((DOCKER, refused("image alone")), (PROXY, refused("behind a proxy")),
             ({**COMPOSE, "SNAPLLM_API_KEY": CHOSEN_KEY}, refused("chosen key")), (COMPOSE, compose))
    with tempfile.TemporaryDirectory() as home:
        for number, (settings, checks) in enumerate(cases):
            folder = pathlib.Path(home) / str(number)
            folder.mkdir()
            run(binary, folder, settings, checks)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
