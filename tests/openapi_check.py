#!/usr/bin/env python3
"""Keeps docs/openapi.json in line with the server.

access_http_test.py passes every request and reply to Checker.saw(), so a field, status or
path that the file does not have makes the test fail. Run alone, only the file and the
source code are compared: openapi_check.py
"""

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FILE = ROOT / "docs" / "openapi.json"

# Answered by the server, but not part of the API
LEFT_OUT = {
    ("GET", "/"): "web UI",
    ("GET", "/ws/stream"): "always answers 426",
    ("GET", "/mcp"): "always answers 405",
    ("DELETE", "/mcp"): "always answers 405",
    ("GET", "/api/v1/models/"): "same as without the slash",
    ("POST", "/models/scan"): "old name",
}
TYPES = {"object": dict, "array": list, "string": str, "boolean": bool, "null": type(None)}


class Spec:
    def __init__(self):
        self.doc = json.loads(FILE.read_text(encoding="utf-8"))
        self.operations = {}
        for path, methods in self.doc["paths"].items():
            # Only the names of routes may contain slashes
            names = "(.+)" if path == "/api/v1/routes/{name}" else "([^/]+)"
            pattern = re.compile("^" + re.sub(r"\\?{\w+\\?}", lambda _: names, path) + "$")
            for method, operation in methods.items():
                self.operations[(method.upper(), path)] = (pattern, operation)

    def find(self, method, path):
        """The operation for a request. Fixed paths count before those with names."""
        exact = self.operations.get((method, path))
        if exact and "{" not in path:
            return path, exact[1]
        for (known, name), (pattern, operation) in self.operations.items():
            if known == method and pattern.match(path):
                return name, operation
        return None

    def resolve(self, part):
        while "$ref" in part:
            target = self.doc
            for name in part["$ref"][2:].split("/"):
                target = target[name]
            part = target
        return part

    def problems(self, schema, value, strict, where="body"):
        """What is wrong with a value. `strict` also reports fields that the schema does not have.
        Values are not quoted: they can be keys and passphrases, and the logs of GitHub are public."""
        schema = self.resolve(schema)
        found = []
        if "const" in schema and value != schema["const"]:
            return [f"{where}: another value instead of {schema['const']!r}"]
        if "enum" in schema and value not in schema["enum"]:
            return [f"{where}: the value is not one of {schema['enum']}"]
        if "type" in schema:
            types = schema["type"] if isinstance(schema["type"], list) else [schema["type"]]
            if not any(self.has_type(value, name) for name in types):
                return [f"{where}: a value of the type {type(value).__name__} is not {' or '.join(types)}"]
        for part in schema.get("allOf", []):
            found += self.problems(part, value, strict, where)
        for word in ("oneOf", "anyOf"):
            if word not in schema:
                continue
            tries = [self.problems(part, value, strict and word == "oneOf", where) for part in schema[word]]
            fitting = sum(not problems for problems in tries)
            if fitting == 0:
                found += min(tries, key=len)
            elif word == "oneOf" and fitting > 1:
                found.append(f"{where}: fits {fitting} of the choices")
        if isinstance(value, dict):
            found += [f"{where}: '{name}' is missing" for name in schema.get("required", []) if name not in value]
            fields, others = schema.get("properties", {}), schema.get("additionalProperties")
            for name, content in value.items():
                if name in fields:
                    found += self.problems(fields[name], content, strict, f"{where}.{name}")
                elif isinstance(others, dict):
                    found += self.problems(others, content, strict, f"{where}.{name}")
                elif strict and not others and schema.get("type") == "object":
                    found.append(f"{where}: '{name}' is not in the file")
        if isinstance(value, list):
            for number, item in enumerate(value):
                found += self.problems(schema.get("items", {}), item, strict, f"{where}[{number}]")
        size = value if isinstance(value, (int, float)) and not isinstance(value, bool) else None
        length = len(value) if isinstance(value, (str, list)) else None
        for word, actual, wrong in (("minimum", size, -1), ("maximum", size, 1), ("minLength", length, -1),
                                    ("maxLength", length, 1), ("minItems", length, -1), ("maxItems", length, 1)):
            if word.endswith("Length") != isinstance(value, str) and word.endswith(("Length", "Items")):
                continue
            if word in schema and actual is not None and (actual - schema[word]) * wrong > 0:
                found.append(f"{where}: {actual} breaks {word} {schema[word]}")
        return found

    @staticmethod
    def has_type(value, name):
        if name == "number":
            return isinstance(value, (int, float)) and not isinstance(value, bool)
        if name == "integer":
            return isinstance(value, int) and not isinstance(value, bool)
        return isinstance(value, TYPES[name])


class Checker:
    """Compares what a server does with the file. `report` gets each problem once."""

    def __init__(self, report):
        self.spec, self.report = Spec(), report
        self.reported, self.answered = set(), set()

    def problem(self, text):
        if text not in self.reported:
            self.reported.add(text)
            self.report(text)

    def saw(self, method, target, sent, status, kind, reply):
        """`sent` and `reply` are parsed JSON, or text if they are something else."""
        path = target.split("?")[0]
        if (method, path) in LEFT_OUT or path.startswith("/scim/v2/"):
            return
        found = self.spec.find(method, path)
        if not found:
            if status < 400:
                self.problem(f"{method} {path} works, but is not in the file")
            return
        name, operation = found
        where = f"{method} {name} {status}"
        if str(status) not in operation["responses"]:
            self.problem(f"{where}: this status is not in the file")
            return
        if status < 400:
            self.answered.add((method, name))
            self.sent(where, target, operation, sent)
        contents = self.spec.resolve(operation["responses"][str(status)]).get("content")
        if not contents:
            return
        kind = (kind or "").split(";")[0]
        content = contents.get(kind)
        if content is None:
            self.problem(f"{where}: the type '{kind}' is not in the file")
        elif kind == "text/event-stream":
            for line in reply.splitlines():
                if line.startswith("data: ") and line != "data: [DONE]":
                    self.compare(where + " event", content["x-event-schema"], json.loads(line[6:]), True)
        elif kind == "application/json":
            self.compare(where, content["schema"], reply, True)

    def sent(self, where, target, operation, sent):
        """A request that the server accepts must also be right for the file."""
        body = operation.get("requestBody")
        if sent is not None and body:
            schema = next(iter(body["content"].values()))["schema"]  # JSON or a form
            self.compare(where + " request", schema, sent, False)
        elif body and body["required"]:
            self.problem(f"{where}: works without a body, but the file says it is required")
        known = {p["name"] for p in operation.get("parameters", []) if p["in"] == "query"}
        for part in target.partition("?")[2].split("&"):
            if part and part.split("=")[0] not in known:
                self.problem(f"{where}: the parameter '{part.split('=')[0]}' is not in the file")

    def compare(self, where, schema, value, strict):
        for text in self.spec.problems(schema, value, strict):
            self.problem(f"{where}: {text}")

    def check_unanswered(self, allowed):
        """Every operation must have been used successfully, or be known as one that cannot be here."""
        for method, name in sorted(set(self.spec.operations) - self.answered - set(allowed)):
            self.problem(f"{method} {name}: no test uses it successfully")


def read(name):
    return (ROOT / name).read_text(encoding="utf-8")


def source_problems():
    """Compares the paths with the source code, and looks for mistakes in the file itself."""
    spec, found = Spec(), []
    server = read("src/server.cpp")
    general = {(method, re.sub(r"{\w+}", "{}", path)) for method, path in spec.operations}

    routes = set()
    for method, pattern, plain in re.findall(
            r'svr_->(Get|Delete)\((?:R"\((.*?)\)"|"([^"]*)"),', server):
        routes.add((method.upper(), plain or re.sub(r"\(\[\^/\]\+(\\\.png)?\)|\(\.\+\)", "{}", pattern)))
    routes.discard(("GET", "/(.*)"))  # Pages of the web UI
    routes -= {(method, "/scim/v2/(.*)") for method in ("GET", "DELETE")}  # Described by RFC 7644
    start = server.index("bool SnapLLMServer::dispatch_post")
    # The part for models is a function of its own
    end = server.index("\n}\n", server.index("bool SnapLLMServer::dispatch_model_request", start))
    posts = server[start:end]
    routes |= {("POST", path) for path in re.findall(r'path == "([^"]+)"', posts)}
    prefixes = set(re.findall(r'path\.rfind\("([^"]+)", 0\)', posts))
    endings = {"/api/v1/contexts/": ["{}/" + action for action in re.findall(r'action == "(\w+)"', posts)],
               "/api/v1/collections/": ["{}", "{}/documents", "{}/search"],
               "/api/v1/alerts/webhooks/": ["{}", "{}/test"],
               "/api/v1/servers/": ["{}/check"],
               "/v1/batches/": ["{}/cancel"],
               "/api/v1/keys/": ["{}", "{}/renew"],
               "/api/v1/me/keys/": ["{}/renew"],
               "/api/v1/tool-servers/": ["{}/check", "{}/tools"]}
    for prefix in prefixes:
        routes |= {("POST", prefix + ending) for ending in endings.get(prefix, ["{}"])}
    routes -= set(LEFT_OUT)
    for method, path in sorted(routes - general):
        found.append(f"{method} {path} is in the source code, but not in the file")
    for method, path in sorted(general - routes):
        found.append(f"{method} {path} is in the file, but not in the source code")

    metrics = read("src/metrics.cpp")
    for method, path in sorted(spec.operations):
        if "{" not in path and f'"{path}"' not in metrics:
            found.append(f"{path} is missing in kEndpoints in src/metrics.cpp")

    names = [operation["operationId"] for _, operation in spec.operations.values()]
    found += [f"operationId '{name}' is used twice" for name in sorted(set(names)) if names.count(name) > 1]
    used = set(re.findall(r'"#/components/schemas/(\w+)"', json.dumps(spec.doc)))
    found += [f"The schema '{name}' is not used" for name in spec.doc["components"]["schemas"] if name not in used]
    for (method, path), (_, operation) in spec.operations.items():
        for content in operation.get("requestBody", {}).get("content", {}).values():
            if "example" in content:
                found += [f"{method} {path} example: {text}"
                          for text in spec.problems(content["schema"], content["example"], True)]
    version = re.search(r"project\(SnapLLM VERSION ([\d.]+)", read("CMakeLists.txt")).group(1)
    if spec.doc["info"]["version"] != version:
        found.append(f"The version is {spec.doc['info']['version']} instead of {version}")
    return found


if __name__ == "__main__":
    problems = source_problems()
    print("\n".join(problems) or "docs/openapi.json fits the source code")
    sys.exit(1 if problems else 0)
