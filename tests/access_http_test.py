#!/usr/bin/env python3
"""Named API keys, limits, usage, routes and OpenAI tool messages over HTTP.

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


def check_hardening(server):
    call = server.call
    for path, key in (("/health", None), ("/api/v1/config", ADMIN), ("/nothing", ADMIN), ("/api/v1/config", None)):
        status, _, headers = call("GET", path, key=key)
        check(headers["X-Frame-Options"] == "DENY" and headers["X-Content-Type-Options"] == "nosniff" and
              "frame-ancestors 'none'" in headers["Content-Security-Policy"], "browser headers", (path, status))
        check(headers["X-Request-Id"].startswith("req_"), "request id", (path, headers["X-Request-Id"]))
    ids = {call("GET", "/health")[2]["X-Request-Id"] for _ in range(20)}
    check(len(ids) == 20, "request ids differ", ids)

    def raw(text):
        with socket.create_connection(("127.0.0.1", server.port), timeout=10) as connection:
            connection.sendall(text.encode())
            connection.shutdown(socket.SHUT_WR)
            reply = b""
            while part := connection.recv(4096):
                reply += part
        return reply.decode(errors="replace")

    for host in ("evil.example", "127.0.0.1%2eevil.example", "%31%32%37.0.0.1"):
        check(raw(f"GET /health HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n").startswith("HTTP/1.1 400"),
              "foreign host", host)
    head = (f"POST /v1/chat/completions HTTP/1.1\r\nHost: 127.0.0.1:{server.port}\r\n"
            f"Authorization: Bearer {ADMIN}\r\nConnection: close\r\n")
    reply = raw(head + "Transfer-Encoding: chunked\r\n\r\n-2\r\nabc\r\n0\r\n\r\n")
    check(reply.startswith("HTTP/1.1 4"), "negative chunk size", reply[:200])
    part = f"--x\r\nContent-Disposition: form-data; name=\"a\"; filename*=UTF-8''{'a' * 60000}\r\n\r\nb\r\n--x--\r\n"
    raw(head + f"Content-Type: multipart/form-data; boundary=x\r\nContent-Length: {len(part)}\r\n\r\n" + part)
    check(call("GET", "/health")[0] == 200, "alive after a long file name")

    # Changes are recorded, with who made them, but never the keys themselves
    _, made, headers = call("POST", "/api/v1/keys", {"name": "Audited"}, ADMIN)
    key, key_id = made["api_key"], made["key"]["id"]
    created = headers["X-Request-Id"]
    call("POST", "/api/v1/keys", {"name": "Audited"}, ADMIN)
    call("POST", "/api/v1/routes", {"name": "x", "models": ["m"]}, key)
    call("POST", "/api/v1/config", {"runtime": {"compaction_percent": 70}}, ADMIN)
    call("DELETE", "/api/v1/keys/" + key_id, key=ADMIN)
    status, reply, _ = call("GET", "/api/v1/audit?limit=5", key=ADMIN)
    got = [(e["action"], e["target"], e["actor"], e["status"]) for e in reply["entries"]]
    check(got == [("key.delete", key_id + " Audited (deleted)", "admin", 200),
                  ("config.update", "compaction_percent", "admin", 200),
                  ("route.save", "x", key_id, 403),
                  ("key.create", "Audited", "admin", 400),
                  ("key.create", "Audited", "admin", 201)], "audit log", got)
    check(reply["entries"][4]["request_id"] == created and reply["entries"][4]["address"] == "127.0.0.1",
          "audit details", reply["entries"][4])
    check(call("GET", "/api/v1/audit")[0] == 401, "audit log needs a key")
    check(call("GET", "/api/v1/audit?limit=0", key=ADMIN)[0] == 400, "audit limit")

    # Wrong keys are slowed down, but nobody can lock out the right one
    for _ in range(30):
        check(call("GET", "/api/v1/config")[0] == 401, "no key is not a wrong key")
    statuses = [call("GET", "/api/v1/config", key="b" * 40)[0] for _ in range(25)]
    check(statuses[0] == 401 and statuses[-1] == 429 and sorted(statuses) == statuses, "many wrong keys", statuses)
    check(int(call("GET", "/api/v1/config", key="b" * 40)[2]["Retry-After"]) in range(1, 61), "retry after")
    check(call("GET", "/api/v1/config", key=ADMIN)[0] == 200, "the right key still works")
    actions = [e["action"] for e in call("GET", "/api/v1/audit", key=ADMIN)[1]["entries"]]
    check(actions[0] == "access.many_wrong_keys" and actions.count("access.many_wrong_keys") == 1 and
          "access.wrong_key" in actions, "wrong keys are recorded once", actions)


def check_routes(server):
    call = server.call
    _, made, _ = call("POST", "/api/v1/keys", {"name": "Router"}, ADMIN)
    check(call("GET", "/api/v1/routes")[0] == 401, "routes need a key")
    for method, path in (("GET", "/api/v1/routes"), ("POST", "/api/v1/routes"), ("DELETE", "/api/v1/routes/x")):
        check(call(method, path, {} if method == "POST" else None, made["api_key"])[0] == 403, "admin only", path)
    for body in ({}, [], {"name": "x"}, {"name": "x", "models": []}, {"name": "x", "models": "m"},
                 {"name": "x", "models": [1]}, {"name": "a*b", "models": ["m"]},
                 {"name": "x", "models": ["m"], "prefer_idle": 1}, {"name": "x", "models": ["m"], "previous_name": "y"}):
        check(call("POST", "/api/v1/routes", body, ADMIN)[0] == 400, "bad route", body)
    status, reply, _ = call("POST", "/api/v1/routes", {"name": "team/fast*", "models": ["m1", "m2"]}, ADMIN)
    check(status == 200, "add route", reply)
    routes = call("GET", "/api/v1/routes", key=ADMIN)[1]["routes"]
    check(routes == [{"name": "team/fast*", "models": [{"name": "m1", "loaded": False}, {"name": "m2", "loaded": False}],
                      "prefer_idle": False, "active_model": None}], "list routes", routes)
    status, reply, _ = call("POST", "/api/v1/generate", {"model": "team/fast-1", "prompt": "x"}, ADMIN)
    check(status == 422 and "m1, m2" in reply["error"]["message"], "no model of the route is loaded", reply)
    check(call("DELETE", "/api/v1/routes/team%2Ffast%2A", key=ADMIN)[0] == 200, "delete route")
    check(call("DELETE", "/api/v1/routes/team%2Ffast%2A", key=ADMIN)[0] == 404, "delete route twice")
    call("DELETE", "/api/v1/keys/" + made["key"]["id"], key=ADMIN)


def check_routed_replies(server, model):
    call = server.call
    call("POST", "/api/v1/models/load", {"model_id": "second", "file_path": str(model)}, ADMIN)
    call("POST", "/api/v1/routes", {"name": "best", "models": ["absent", "second", "small"]}, ADMIN)
    call("POST", "/api/v1/routes", {"name": "claude-*", "models": ["small"]}, ADMIN)
    ask = {"messages": [{"role": "user", "content": "Say hello."}], "max_tokens": 4, "stream": False}

    def used(path, name, key=ADMIN):
        status, reply, _ = call("POST", path, {**ask, "model": name, "prompt": "Hi"}, key)
        return reply["model"] if status == 200 else status

    for path in ("/v1/chat/completions", "/v1/messages", "/api/v1/generate"):
        check(used(path, "best") == "second", "route falls back to a loaded model", path)
        check(used(path, "claude-sonnet-9") == "small", "pattern", path)
        check(used(path, "second") == "second", "plain model", path)
        check(used(path, "gpt-9") == 422, "unknown name", path)
    status, reply, _ = call("POST", "/v1/chat/completions", {**ask, "model": "best", "stream": True}, ADMIN)
    check(status == 200 and '"model":"second"' in reply, "streamed reply names the model", reply)

    ids = [m["id"] for m in call("GET", "/v1/models", key=ADMIN)[1]["data"]]
    check("best" in ids and "claude-*" not in ids, "routes are listed as models", ids)
    _, made, _ = call("POST", "/api/v1/keys", {"name": "Only best", "allowed_models": ["best"]}, ADMIN)
    key = made["api_key"]
    check(used("/v1/chat/completions", "best", key) == "second", "key may use the route")
    check(used("/v1/chat/completions", "", key) == "second", "and gets it by default")
    check(used("/v1/chat/completions", "second", key) == 403, "but not its model directly")
    check(used("/v1/messages", "claude-x", key) == 403, "nor other routes")
    check([m["id"] for m in call("GET", "/v1/models", key=key)[1]["data"]] == ["best"], "sees only the route")
    call("POST", "/api/v1/keys/" + made["key"]["id"], {"allowed_models": ["small"]}, ADMIN)
    check(used("/v1/chat/completions", "best", key) == "small", "a route uses only allowed models")
    call("DELETE", "/api/v1/keys/" + made["key"]["id"], key=ADMIN)
    call("POST", "/api/v1/models/unload", {"name": "second"}, ADMIN)
    check(used("/v1/chat/completions", "best") == "small", "next model after unloading")


def check_tools(server):
    """Which calls a small model makes is up to it, so only the format is checked."""
    call = server.call
    tool = {"type": "function", "function": {"name": "weather", "parameters": {"type": "object"}}}
    ask = {"model": "small", "max_tokens": 4, "messages": [{"role": "user", "content": "Hi"}]}

    status, reply, _ = call("POST", "/v1/chat/completions", {**ask, "tools": [tool]}, ADMIN)
    check(status == 200 and isinstance(reply, dict), "one JSON reply unless asked to stream", reply)
    plain = call("POST", "/v1/chat/completions", {**ask, "stream": False}, ADMIN)[1]
    check(reply["usage"]["prompt_tokens"] > plain["usage"]["prompt_tokens"] + 20, "tools reach the model", reply)
    none = call("POST", "/v1/chat/completions", {**ask, "tools": [tool], "tool_choice": "none"}, ADMIN)[1]
    check(none["usage"]["prompt_tokens"] == plain["usage"]["prompt_tokens"], "tool_choice none", none)
    for nothing in ({}, {"stream": None, "max_tokens": None, "max_completion_tokens": 4, "stop": None}):
        reply = call("POST", "/v1/chat/completions", {**ask, **nothing}, ADMIN)[1]
        check(isinstance(reply, dict) and reply["usage"]["completion_tokens"] <= 4, "plain reply by default", reply)
    _, text, _ = call("POST", "/v1/chat/completions", {**ask, "tools": [tool], "stream": True}, ADMIN)
    check('"role":"assistant"' in text and text.endswith("data: [DONE]\n\n"), "streamed with tools", text)

    history = ask["messages"] + [
        {"role": "assistant", "content": None, "tool_calls": [
            {"id": "call_1", "type": "function", "function": {"name": "weather", "arguments": "{}"}}]},
        {"role": "tool", "tool_call_id": "call_1", "content": "Sunny"},
        {"role": "user", "content": [{"type": "text", "text": "Thanks"}]}]
    status, reply, _ = call("POST", "/v1/chat/completions", {**ask, "messages": history, "tools": [tool]}, ADMIN)
    check(status == 200, "tool call and result in the history", reply)

    for name, wrong in {
        "tools not a list": {"tools": "weather"},
        "unknown choice": {"tools": [tool], "tool_choice": "always"},
        "missing function": {"tools": [tool], "tool_choice": {"type": "function", "function": {"name": "x"}}},
        "image": {"messages": [{"role": "user", "content": [{"type": "image_url", "image_url": {"url": "x"}}]}]},
        "no content": {"messages": [{"role": "user"}]},
        "stop": {"stop": 5},
        "stream": {"stream": "yes"},
        "max_completion_tokens": {"max_completion_tokens": 0},
    }.items():
        status, reply, _ = call("POST", "/v1/chat/completions", {**ask, **wrong}, ADMIN)
        check(status == 400 and reply["error"]["message"], name, reply)


def check_stop(server):
    def chat(**extra):
        ask = {"model": "small", "messages": [{"role": "user", "content": "Count from one to twenty in words."}],
               "max_completion_tokens": 30, "temperature": 0, **extra}
        status, reply, _ = server.call("POST", "/v1/chat/completions", ask, ADMIN)
        check(status == 200, "stop", reply)
        if not extra.get("stream"):
            choice = reply["choices"][0]
            return choice["message"]["content"], choice["finish_reason"], reply["usage"]["completion_tokens"]
        chunks = [json.loads(line[6:]) for line in reply.split("\n") if line.startswith("data: {")]
        return ("".join(c["choices"][0]["delta"].get("content", "") for c in chunks),
                chunks[-1]["choices"][0]["finish_reason"], chunks[-1]["usage"]["completion_tokens"])

    chat()
    text, _, tokens = chat()
    check(len(text) > 12 and tokens <= 30, "max_completion_tokens", (text, tokens))
    start = len(text) // 2
    while text[start].isspace():
        start += 1
    stop = text[start:start + 5]  # Rarely the start or end of a token
    for stream in (False, True):
        got, reason, used = chat(stop=["never written", stop], stream=stream)
        check(got == text[:text.index(stop)] and reason == "stop" and used < tokens,
              "stop, stream %s" % stream, (text, stop, got, reason, used))
        got = chat(stop="never written", stream=stream)[0]
        check(got == text, "nothing lost without a match, stream %s" % stream, (text, got))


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
            check_routes(server)
            check_hardening(server)
            if model:
                local = workspace / "models" / "small.gguf"
                shutil.copyfile(model, local)
                rows, working_key = check_accounting(server, local)
        finally:
            server.stop()
        stored = b"".join(p.read_bytes() for p in home.rglob("*.*") if p.suffix in (".json", ".log") and p.name != "server.log")
        check(b"snapllm_" not in stored and b"Say hello" not in stored, "no secrets or prompts on disk")
        if os.name != "nt":
            for name in ("keys.json", "usage.json", "audit.log"):
                for path in home.rglob(name):
                    check(path.stat().st_mode & 0o077 == 0, "private file", path)
        if model:
            server = Server(binary, home, workspace, ADMIN)
            try:
                check(server.call("GET", "/api/v1/usage", key=ADMIN)[1]["rows"] == rows, "usage after restart")
                check(server.call("GET", "/v1/models", key=working_key)[0] == 200, "key after restart")
                server.call("POST", "/api/v1/models/load", {"model_id": "small", "file_path": str(local)}, ADMIN)
                check_tools(server)
                check_stop(server)
                check_routed_replies(server, local)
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
            before = server.call("GET", "/api/v1/config")[1]
            if before["restart_supported"]:
                started = time.time()
                check(server.call("POST", "/api/v1/server/restart")[0] == 202, "restart")
                after = before
                while after["instance_id"] == before["instance_id"] and time.time() - started < 30:
                    time.sleep(0.2)
                    try:
                        after = server.call("GET", "/api/v1/config")[1]
                    except OSError:
                        pass  # Between the two servers
                check(after["instance_id"] != before["instance_id"], "back after a restart")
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
