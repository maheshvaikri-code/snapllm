#!/usr/bin/env python3
"""Checks that a build for the downloads can use https:// on any computer.

Usage: check_https_build.py <snapllm binary>. Needs the internet.
"""

import json
import os
import pathlib
import re
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

KEY = "check-only-0123456789abcdef0123456789abcdef"
SITE = "https://huggingface.co"         # The builds load their test model from there as well


def fail(problem):
    sys.exit("This build is not fit for the downloads: " + problem)


def ask_site(binary, home):
    """What SnapLLM says about a cloud provider at SITE, which answers but is none."""
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    home.mkdir()
    env = {**os.environ, "HOME": str(home), "USERPROFILE": str(home), "SNAPLLM_API_KEY": KEY,
           "SNAPLLM_CONFIG_PATH": str(home / "config.json")}
    with open(home / "server.log", "wb") as log:
        server = subprocess.Popen([binary, "--server", "--port", str(port), "--workspace-root", str(home / "workspace")],
                                  env=env, stdout=log, stderr=log)
    try:
        def call(path, body=None):
            request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", None if body is None else json.dumps(body).encode(),
                                             {"Authorization": "Bearer " + KEY, "Content-Type": "application/json"})
            with urllib.request.urlopen(request, timeout=30) as reply:
                return json.load(reply)

        def wait_for(look):
            deadline = time.time() + 30
            while time.time() < deadline:
                try:
                    found = look()
                    if found:
                        return found
                except OSError:
                    pass
                time.sleep(0.2)
            fail("no answer in time; see its output:\n" + (home / "server.log").read_text(errors="replace")[-3000:])

        wait_for(lambda: call("/health"))
        call("/api/v1/config", {"cloud_providers": True})
        call("/api/v1/servers", {"name": "site", "url": SITE, "api_key": "none", "cloud": True, "cloud_models": []})
        return wait_for(lambda: call("/api/v1/servers")["servers"][0].get("error"))
    finally:
        server.kill()
        server.wait()


def main():
    binary = str(pathlib.Path(sys.argv[1]).resolve())
    needs = re.search(rb"lib(ssl|crypto)[-.\w]*\.(so|dll|dylib)[.\d]*", pathlib.Path(binary).read_bytes(), re.IGNORECASE)
    if needs:
        fail("it needs " + needs.group().decode())
    with tempfile.TemporaryDirectory() as folder:
        done = subprocess.run([binary, "--server", "--workspace-root", folder, "--tls-cert", "missing", "--tls-key", "missing"],
                              timeout=60, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if done.returncode == 0 or b"cannot be read" not in done.stdout:
            fail("it has no https://: " + done.stdout.decode(errors="replace")[-500:])
        said = ask_site(binary, pathlib.Path(folder) / "home")
        if not re.search(r"list of models|answered with status|refused the API key", said):  # What it says after an answer
            fail(f"it cannot connect to {SITE}: {said}")
        print(f"{SITE} answered: {said}")
    print("https:// works, and no other library is needed")


main()
