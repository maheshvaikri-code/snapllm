#!/usr/bin/env python3
"""Compare the speed of two SnapLLM programs on this computer.

    python3 scripts/compare_speed.py old/snapllm new/snapllm model.gguf

Both run in turns, each time as a new server with its own temporary folder, so that other
work on the computer slows down both alike. What seems slower is measured again before it
counts. On GitHub Actions it adds a warning and a table to the run. It never fails because
of the speed: shared computers are too uneven for that. Needs only Python 3.8 or later.
"""
import argparse
import json
import os
import pathlib
import shutil
import socket
import statistics
import subprocess
import sys
import tempfile
import time
import types
import urllib.request

from benchmark import chat, first_token, user, writing_speed

KEY = "speed-" + "k" * 34
# What is measured, its unit, whether more is better, from which share on a change counts,
# and the smallest difference that anybody would notice
MEASURES = {
    "start": ("Start of the server", "ms", False, 0.25, 50),
    "load": ("Loading the model", "ms", False, 0.25, 50),
    "request": ("Request without a model", "ms", False, 0.25, 0.3),
    "short": ("First word, short prompt", "ms", False, 0.20, 3),
    "long": ("First word, long prompt", "ms", False, 0.15, 3),
    "follow_up": ("First word, next message", "ms", False, 0.20, 3),
    "one": ("Writing, 1 chat", "tokens/s", True, 0.15, 0),
    "four": ("Writing, 4 chats at once", "tokens/s", True, 0.15, 0),
    "memory": ("Memory after that", "MB", False, 0.10, 20),
}


def call(url, path, body=None):
    request = urllib.request.Request(url + path, None if body is None else json.dumps(body).encode(),
                                     {"Content-Type": "application/json", "Authorization": "Bearer " + KEY})
    with urllib.request.urlopen(request, timeout=300) as reply:
        return json.load(reply)


def milliseconds(work):
    start = time.perf_counter()
    work()
    return 1000 * (time.perf_counter() - start)


def memory_mb(process):
    """Memory in use, or None where `ps` does not exist."""
    try:
        text = subprocess.run(["ps", "-o", "rss=", "-p", str(process.pid)], capture_output=True, text=True).stdout
        return int(text) / 1024
    except (OSError, ValueError):
        return None


def measure(binary, model):
    """One run of a server, as a value for each of MEASURES."""
    home = pathlib.Path(tempfile.mkdtemp(prefix="snapllm-speed-"))
    (home / "workspace" / "models").mkdir(parents=True)
    local = home / "workspace" / "models" / "model.gguf"
    try:
        os.link(model, local)
    except OSError:
        shutil.copyfile(model, local)
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    url = f"http://127.0.0.1:{port}"
    env = {name: value for name, value in os.environ.items() if not name.startswith("SNAPLLM_")}
    env.update({"HOME": str(home), "XDG_CONFIG_HOME": str(home), "APPDATA": str(home), "LOCALAPPDATA": str(home),
                "USERPROFILE": str(home), "SNAPLLM_API_KEY": KEY})
    args = types.SimpleNamespace(url=url, model="model", tokens=96)
    values = {}
    with open(home / "server.log", "wb") as log:
        started = time.perf_counter()
        process = subprocess.Popen([binary, "--server", "--host", "127.0.0.1", "--port", str(port),
                                    "--workspace-root", str(home / "workspace")],
                                   env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            while True:
                try:
                    call(url, "/health")
                    break
                except OSError:
                    if process.poll() is not None or time.perf_counter() - started > 60:
                        raise RuntimeError(f"{binary} did not start:\n" +
                                           (home / "server.log").read_text(errors="replace")[-2000:])
                    time.sleep(0.005)
            values["start"] = 1000 * (time.perf_counter() - started)
            values["load"] = milliseconds(lambda: call(
                url, "/api/v1/models/load", {"model_id": "model", "file_path": str(local)}))
            chat(args, [user("Hi")], 4)
            values["request"] = statistics.median(milliseconds(lambda: call(url, "/v1/models")) for _ in range(100))
            values["short"] = 1000 * statistics.median(
                first_token(args, [user(f"[{number}] Say hello.")])[0] for number in range(5))
            new, followed = [], []
            for number in range(2):
                messages = [user(f"[{number}] " + "The quick brown fox jumps over the lazy dog. " * 100 +
                                 "Which animals are in this text?")]
                seconds, text = first_token(args, messages)
                new.append(seconds)
                messages += [{"role": "assistant", "content": text}, user("Name one of them.")]
                followed.append(first_token(args, messages)[0])
            values["long"], values["follow_up"] = 1000 * min(new), 1000 * min(followed)
            values["one"] = max(writing_speed(args, 1) for _ in range(2))
            values["four"] = max(writing_speed(args, 4) for _ in range(2))
            values["memory"] = memory_mb(process)
        finally:
            process.terminate()
            try:
                process.wait(20)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
    shutil.rmtree(home, ignore_errors=True)
    return values


def compare(old, new, measures=MEASURES):
    """Returns for each measure: old and new median, change (positive is worse), and whether it counts."""
    result = {}
    for name in measures:
        _, _, more_is_better, share, smallest = MEASURES[name]
        before = [run[name] for run in old if run.get(name) is not None]
        after = [run[name] for run in new if run.get(name) is not None]
        if not before or not after:
            continue
        a, b = statistics.median(before), statistics.median(after)
        worse = a / b - 1 if more_is_better else b / a - 1
        # Single slow runs happen. A real change also shows in the best run.
        best = min(before) / min(after) if not more_is_better else max(after) / max(before)
        counts = worse > share and abs(b - a) >= smallest and best < 1 / (1 + share / 2)
        result[name] = (a, b, worse, counts)
    return result


def run_both(old, new, model, rounds, results):
    for number in range(rounds):
        order = (0, 1) if number % 2 == 0 else (1, 0)  # The first may find a cooler computer
        for which in order:
            results[which].append(measure((old, new)[which], model))
        print(f"Round {len(results[0])} done", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("old", help="the program to compare with")
    parser.add_argument("new")
    parser.add_argument("model", help="a small chat model")
    parser.add_argument("--rounds", type=int, default=4)
    args = parser.parse_args()
    old, new, model = (os.path.abspath(path) for path in (args.old, args.new, args.model))
    os.environ["SNAPLLM_API_KEY"] = KEY  # For benchmark.py

    results = ([], [])
    run_both(old, new, model, args.rounds, results)
    compared = compare(*results)
    slower = [name for name in compared if compared[name][3]]
    if slower:
        print("Measuring again: " + ", ".join(MEASURES[name][0] for name in slower), file=sys.stderr)
        again = ([], [])
        run_both(old, new, model, args.rounds, again)
        repeated = compare(*again)
        slower = [name for name in slower if repeated[name][3]]
        compared = compare(results[0] + again[0], results[1] + again[1])

    lines = ["| | Before | After | Change |", "|---|---:|---:|---:|"]
    for name, (a, b, worse, _) in compared.items():
        title, unit, more_is_better, _, _ = MEASURES[name]
        change = b / a - 1
        digits = 2 if a < 10 else 0
        lines.append(f"| {title} | {a:,.{digits}f} {unit} | {b:,.{digits}f} {unit} | {change:+.0%}"
                     f"{' ⚠️ worse' if name in slower else ''} |")
    note = (f"Median of {args.rounds} runs each on the same computer, or of {2 * args.rounds} if something seemed "
            "worse. Small changes are chance.")
    print("\n".join(lines) + "\n\n" + note)
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write("## Speed\n\n" + "\n".join(lines) + "\n\n" + note + "\n")
    for name in slower:
        a, b, _, _ = compared[name]
        digits = 2 if a < 10 else 0
        text = f"{MEASURES[name][0]}: {a:,.{digits}f} before, {b:,.{digits}f} {MEASURES[name][1]} now, measured twice"
        print(f"::warning title=Worse than before::{text}" if os.environ.get("GITHUB_ACTIONS") else "WORSE " + text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
