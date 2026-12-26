#!/usr/bin/env python3
"""Named API keys, limits and usage over HTTP.

Usage: access_http_test.py <snapllm binary> [model.gguf]

Starts its own servers with a temporary home folder. Without a model only the
access rules are checked; with a small chat model also the token accounting.
"""

import csv
import io
import json
import os
import pathlib
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

ADMIN = "a" * 40
failures = 0


def check(condition, name, detail=""):
    global failures
    if not condition:
        failures += 1
        print(f"FAIL {name} {str(detail)[:400]}")


class Server:
    def __init__(self, binary, home, workspace, admin_key):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        env = {**os.environ, "HOME": str(home), "XDG_CONFIG_HOME": str(home / "config"),
               "APPDATA": str(home / "config"), "LOCALAPPDATA": str(home / "config"),
               "USERPROFILE": str(home), "SNAPLLM_RESTARTED": "1"}
        for name in ("SNAPLLM_API_KEY", "SNAPLLM_API_KEY_FILE", "SNAPLLM_WORKSPACE_ROOT",
                     "SNAPLLM_CONFIG_PATH"):
            env.pop(name, None)
        if admin_key:
            env["SNAPLLM_API_KEY"] = admin_key
        self.log = open(home / "server.log", "ab")
        self.process = subprocess.Popen(
            [binary, "--server", "--port", str(self.port), "--workspace-root", str(workspace)],
            env=env, stdout=self.log, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                if self.call("GET", "/health")[0] == 200:
                    return
            except OSError:
                time.sleep(0.2)
        raise RuntimeError("The server did not start; see " + str(home / "server.log"))

    def call(self, method, path, body=None, key=None, header="Authorization"):
        headers = {"Content-Type": "application/json"}
        if key:
            headers[header] = "Bearer " + key if header == "Authorization" else key
        data = None if body is None else json.dumps(body).encode()
        request = urllib.request.Request(
            f"http://127.0.0.1:{self.port}{path}", data=data, method=method, headers=headers)
        try:
            with urllib.request.urlopen(request, timeout=120) as reply:
                status, text, sent = reply.status, reply.read().decode(), reply.headers
        except urllib.error.HTTPError as error:
            status, text, sent = error.code, error.read().decode(), error.headers
        try:
            return status, json.loads(text), sent
        except ValueError:
            return status, text, sent

    def stop(self):
        self.process.terminate()
        self.process.wait(20)
        self.log.close()


def check_access(server):
    call = server.call
    check(call("GET", "/api/v1/keys")[0] == 401, "no key")
    check(call("GET", "/api/v1/keys", key="b" * 40)[0] == 401, "wrong key")
    status, made, headers = call("POST", "/api/v1/keys", {
        "name": "Ana", "allowed_models": ["only-this"], "requests_per_minute": 3}, ADMIN)
    check(status == 201 and made["api_key"].startswith("snapllm_"), "create", made)
    check(headers.get("Cache-Control") == "no-store", "secret is not cached", headers)
    secret, key_id = made["api_key"], made["key"]["id"]

    for body in ({}, {"name": ""}, {"name": "ana"}, {"name": 5}, [], {"name": "x", "tokens_per_day": -1},
                 {"name": "x", "tokens_per_day": 1.5}, {"name": "x", "allowed_models": "m"},
                 {"name": "x", "allowed_models": [""]}, {"name": "x", "enabled": "no"}):
        check(call("POST", "/api/v1/keys", body, ADMIN)[0] == 400, "bad settings", body)

    status, listed, _ = call("GET", "/api/v1/keys", key=ADMIN)
    check(status == 200 and [k["name"] for k in listed["keys"]] == ["Ana"], "list", listed)
    check(secret not in json.dumps(listed) and "hash" not in json.dumps(listed), "list has no secret")

    for path in ("/v1/models", "/api/v1/models", "/api/v1/usage"):
        check(call("GET", path, key=secret)[0] == 200, "user may read " + path)
    check(call("GET", "/v1/models", key=secret, header="X-API-Key")[0] == 200, "X-API-Key")
    for method, path in (("GET", "/api/v1/keys"), ("POST", "/api/v1/keys"), ("DELETE", "/api/v1/keys/" + key_id),
                         ("POST", "/api/v1/keys/" + key_id), ("GET", "/api/v1/config"), ("POST", "/api/v1/config"),
                         ("POST", "/api/v1/auth/key"), ("POST", "/api/v1/server/restart"),
                         ("POST", "/api/v1/models/load"), ("POST", "/api/v1/models/unload"),
                         ("DELETE", "/api/v1/models/x"), ("GET", "/api/v1/contexts"),
                         ("POST", "/api/v1/contexts/ingest"), ("POST", "/api/v1/contexts/x/query"),
                         ("GET", "/api/v1/server/metrics"), ("POST", "/v1/chat/completions/")):
        status, reply, _ = call(method, path, {} if method == "POST" else None, secret)
        check(status == 403, f"user may not {method} {path}", (status, reply))

    ask = {"model": "other", "messages": [{"role": "user", "content": "hi"}]}
    status, reply, _ = call("POST", "/v1/chat/completions", ask, secret)
    check(status == 403 and reply["error"]["type"] == "permission_error", "model not allowed", reply)
    check(call("POST", "/api/v1/generate", {"model": "other", "prompt": "x"}, secret)[0] == 403, "generate")
    check(call("POST", "/v1/messages", {**ask, "max_tokens": 5}, secret)[0] == 403, "messages")
    status, reply, headers = call("POST", "/v1/chat/completions", ask, secret)
    check(status == 429 and 1 <= int(headers.get("Retry-After", 0)) <= 60, "requests per minute", reply)

    status, reply, _ = call("POST", "/api/v1/keys/" + key_id, {"requests_per_minute": 0}, ADMIN)
    check(status == 200 and reply["key"]["allowed_models"] == ["only-this"], "change keeps the rest", reply)
    check(call("POST", "/v1/chat/completions", ask, secret)[0] == 403, "limit removed")
    check(call("POST", "/api/v1/keys/key_none", {}, ADMIN)[0] == 404, "change unknown key")

    call("POST", "/api/v1/keys/" + key_id, {"enabled": False}, ADMIN)
    check(call("GET", "/v1/models", key=secret)[0] == 401, "disabled key")
    call("POST", "/api/v1/keys/" + key_id, {"enabled": True}, ADMIN)
    check(call("GET", "/v1/models", key=secret)[0] == 200, "enabled again")
    check(call("DELETE", "/api/v1/keys/" + key_id, key=ADMIN)[0] == 200, "delete")
    check(call("GET", "/v1/models", key=secret)[0] == 401, "deleted key")
    check(call("DELETE", "/api/v1/keys/" + key_id, key=ADMIN)[0] == 404, "delete twice")

    for query in ("from=yesterday", "from=2026-13-01", "from=2026-02-02&to=2026-02-01", "format=xml",
                  "days=0", "days=x", "days=401"):
        check(call("GET", "/api/v1/usage?" + query, key=ADMIN)[0] == 400, "bad usage query", query)
    return secret


def check_accounting(server, model):
    call = server.call
    status, reply, _ = call("POST", "/api/v1/models/load",
                            {"model_id": "small", "file_path": str(model)}, ADMIN)
    check(status in (200, 201), "load", reply)
    _, made, _ = call("POST", "/api/v1/keys", {"name": "Ben", "allowed_models": ["small"]}, ADMIN)
    ben, ben_id = made["api_key"], made["key"]["id"]
    _, made, _ = call("POST", "/api/v1/keys", {"name": "Cy", "allowed_models": ["absent"]}, ADMIN)
    cy = made["api_key"]
    check([m["id"] for m in call("GET", "/v1/models", key=ben)[1]["data"]] == ["small"], "sees its model")
    check(call("GET", "/v1/models", key=cy)[1]["data"] == [], "does not see other models")
    extended = call("GET", "/api/v1/models", key=cy)[1]
    check(extended["models"] == [] and extended["current_model"] is None, "extended list", extended)

    messages = [{"role": "user", "content": "Say hello."}]
    status, reply, _ = call("POST", "/v1/chat/completions", {"messages": messages, "stream": False}, cy)
    check(status == 422 and "may use" in reply["error"]["message"], "routing keeps to allowed models", reply)

    asked = 0
    wanted = {"input_tokens": 0, "output_tokens": 0, "cached_tokens": 0}

    def expect(tokens_in, tokens_out, cached=0, requests=1):
        nonlocal asked
        asked += requests
        wanted["input_tokens"] += tokens_in
        wanted["output_tokens"] += tokens_out
        wanted["cached_tokens"] += cached

    for _ in range(2):  # The second one finds the conversation still loaded
        status, reply, _ = call("POST", "/v1/chat/completions",
                                {"messages": messages, "stream": False, "max_tokens": 6}, ben)
        check(status == 200, "chat", reply)
        used = reply["usage"]
        expect(used["prompt_tokens"], used["completion_tokens"], used["context_tokens"])
    _, reply, _ = call("POST", "/v1/chat/completions",
                       {"model": "small", "messages": messages, "stream": True, "max_tokens": 6}, ben)
    used = json.loads([line for line in reply.split("\n") if '"usage"' in line][-1][6:])["usage"]
    expect(used["prompt_tokens"], used["completion_tokens"], used["context_tokens"])
    status, reply, _ = call("POST", "/v1/messages",
                            {"model": "small", "messages": messages, "max_tokens": 6}, ben, "X-API-Key")
    check(status == 200, "messages", reply)

    def own():
        time.sleep(0.2)
        return call("GET", "/api/v1/usage", key=ben)[1]

    report = own()
    first = report["total"]
    expect(reply["usage"]["input_tokens"], reply["usage"]["output_tokens"],
           first["cached_tokens"] - wanted["cached_tokens"])
    check(first["requests"] == asked and all(first[k] == v for k, v in wanted.items()),
          "usage matches the replies", (first, asked, wanted))
    check(first["cached_tokens"] > 0, "cached tokens", first)
    check(report["today"]["total_tokens"] == first["total_tokens"], "today", report)

    call("POST", "/api/v1/generate", {"prompt": "Hi", "max_tokens": 5}, ben)
    second = own()["total"]
    check(second["requests"] == asked + 1 and second["input_tokens"] > first["input_tokens"] and
          0 < second["output_tokens"] - first["output_tokens"] <= 5, "generate is counted", second)
    call("POST", "/api/v1/generate/batch", {"prompts": ["Hi", "Hello"], "max_tokens": 5}, ben)
    third = own()["total"]
    check(third["requests"] == asked + 3 and third["input_tokens"] > second["input_tokens"],
          "batch is counted", third)

    call("POST", "/api/v1/keys/" + ben_id, {"tokens_per_day": 5}, ADMIN)
    status, reply, headers = call("POST", "/v1/messages", {"messages": messages, "max_tokens": 5}, ben)
    check(status == 429 and 0 < int(headers["Retry-After"]) <= 90000, "tokens per day", (status, reply))
    call("POST", "/api/v1/keys/" + ben_id, {"tokens_per_day": 0, "tokens_per_month": 5}, ADMIN)
    check(call("POST", "/v1/messages", {"messages": messages, "max_tokens": 5}, ben)[0] == 429, "tokens per month")
    check(own()["total"] == third, "refused requests are not usage")

    call("POST", "/v1/chat/completions", {"messages": messages, "stream": False, "max_tokens": 5}, ADMIN)
    everyone = call("GET", "/api/v1/usage", key=ADMIN)[1]
    check({row["key_name"] for row in everyone["rows"]} == {"Admin", "Ben"}, "all keys", everyone)
    check(call("GET", "/api/v1/usage?key_id=admin", key=ben)[0] == 403, "only its own usage")
    status, text, headers = call("GET", "/api/v1/usage?format=csv", key=ADMIN)
    table = list(csv.DictReader(io.StringIO(text)))
    check(status == 200 and "attachment" in headers["Content-Disposition"] and len(table) == 2, "csv", text)
    call("DELETE", "/api/v1/keys/" + ben_id, key=ADMIN)
    after = call("GET", "/api/v1/usage", key=ADMIN)[1]
    check("Ben (deleted)" in {row["key_name"] for row in after["rows"]}, "deleted key keeps its usage", after)
    time.sleep(4)  # Usage is written a few seconds after a change
    return after["rows"], cy


def main():
    binary = os.path.abspath(sys.argv[1])
    model = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else None
    home = pathlib.Path(tempfile.mkdtemp(prefix="snapllm-access-"))
    workspace = home / "workspace"
    (workspace / "models").mkdir(parents=True)
    try:
        server = Server(binary, home, workspace, ADMIN)
        try:
            check_access(server)
            if model:
                local = workspace / "models" / "small.gguf"
                shutil.copyfile(model, local)
                rows, working_key = check_accounting(server, local)
        finally:
            server.stop()
        stored = b"".join(p.read_bytes() for p in home.rglob("*.json"))
        check(b"snapllm_" not in stored and b"Say hello" not in stored, "no secrets or prompts on disk")
        if os.name != "nt":
            for name in ("keys.json", "usage.json"):
                for path in home.rglob(name):
                    check(path.stat().st_mode & 0o077 == 0, "private file", path)
        if model:
            server = Server(binary, home, workspace, ADMIN)
            try:
                check(server.call("GET", "/api/v1/usage", key=ADMIN)[1]["rows"] == rows, "usage after restart")
                check(server.call("GET", "/v1/models", key=working_key)[0] == 200, "key after restart")
            finally:
                server.stop()

        # Without an admin key any program on this computer has full access,
        # whatever key it sends, but a named key keeps its limits.
        server = Server(binary, home, workspace, None)
        try:
            check(server.call("GET", "/api/v1/keys")[0] == 200, "local without key")
            check(server.call("GET", "/api/v1/keys", key="sk-anything")[0] == 200, "local with made-up key")
            check(server.call("GET", "/api/v1/keys")[1]["key_required"] is False, "key not required")
            _, made, _ = server.call("POST", "/api/v1/keys", {"name": "Dee"})
            check(server.call("GET", "/api/v1/config", key=made["api_key"])[0] == 403, "named key locally")
            server.call("DELETE", "/api/v1/keys/" + made["key"]["id"])
            check(server.call("GET", "/v1/models", key=made["api_key"])[0] == 401, "deleted key locally")
        finally:
            server.stop()
    finally:
        if failures:
            print("Server log:", home / "server.log")
        else:
            shutil.rmtree(home, ignore_errors=True)
    print(f"{failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
