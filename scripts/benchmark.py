#!/usr/bin/env python3
"""Measure a running SnapLLM server. Needs Python 3.8 or later and nothing else.

    SNAPLLM_API_KEY=... python3 scripts/benchmark.py --model qwen3-8b
    python3 scripts/benchmark.py --model qwen3-8b --second-model gemma --json

The models must be loaded. Replies use temperature 0 and a fixed length. Other
work on the computer changes the results, so close what you do not need.
"""
import argparse
import json
import os
import statistics
import sys
import time
import urllib.error
import urllib.request
import uuid
from concurrent.futures import ThreadPoolExecutor

TOPICS = ["the sea", "trains", "bread", "the moon", "bees", "a lighthouse", "snow", "chess"]


def request(args, messages, max_tokens, stream, model=None):
    body = {"model": model or args.model, "messages": messages, "max_tokens": max_tokens,
            "temperature": 0, "stream": stream,
            "chat_template_kwargs": {"enable_thinking": False}}
    headers = {"Content-Type": "application/json"}
    if os.environ.get("SNAPLLM_API_KEY"):
        headers["Authorization"] = "Bearer " + os.environ["SNAPLLM_API_KEY"]
    return urllib.request.urlopen(urllib.request.Request(
        args.url.rstrip("/") + "/v1/chat/completions", json.dumps(body).encode(), headers),
        timeout=600)


def chat(args, messages, max_tokens):
    with request(args, messages, max_tokens, False) as reply:
        return json.load(reply)


def first_token(args, messages, model=None):
    """Seconds until the first text of a streamed reply, and the reply."""
    start, first, text = time.perf_counter(), None, ""
    with request(args, messages, 16, True, model) as reply:
        for line in reply:
            if not line.startswith(b"data: {"):
                continue
            data = json.loads(line[6:])
            if "error" in data:
                raise RuntimeError(data["error"])
            for choice in data.get("choices", []):
                piece = choice.get("delta", {}).get("content")
                if piece:
                    first = first or time.perf_counter() - start
                    text += piece
    if first is None:
        raise RuntimeError("The reply had no text")
    return first, text


def user(text):
    return {"role": "user", "content": text}


def writing_speed(args, count):
    """Tokens per second of all chats together, reading the short prompts included."""
    prompts = [[user(f"[{uuid.uuid4().hex[:8]}] Write a long story about {topic}.")]
               for topic in TOPICS[:count]]
    start = time.perf_counter()
    with ThreadPoolExecutor(count) as pool:
        replies = list(pool.map(lambda p: chat(args, p, args.tokens), prompts))
    seconds = time.perf_counter() - start
    return sum(r["usage"]["completion_tokens"] for r in replies) / seconds


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--url", default="http://127.0.0.1:6930")
    parser.add_argument("--model", required=True)
    parser.add_argument("--second-model", help="also measure changing between two loaded models")
    parser.add_argument("--tokens", type=int, default=128, help="length of each reply")
    parser.add_argument("--chats", type=int, nargs="+", default=[1, 2, 4], choices=range(1, 9),
                        metavar="N", help="chats at the same time, 1 to 8")
    parser.add_argument("--runs", type=int, default=3, help="the median of this many runs counts")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()

    def median(measure):
        return statistics.median(measure() for _ in range(args.runs))

    result = {"model": args.model}
    chat(args, [user("Hi")], 4)

    result["short_prompt_first_token_ms"] = 1000 * median(
        lambda: first_token(args, [user(f"[{uuid.uuid4().hex[:8]}] Say hello.")])[0])

    # The same conversation twice: read in full, and then with its beginning in memory.
    new, followed = [], []
    for _ in range(args.runs):
        messages = [user(f"[{uuid.uuid4().hex}] " + "The quick brown fox jumps over the lazy dog. "
                         * 200 + "Which animals are in this text?")]
        seconds, text = first_token(args, messages)
        new.append(seconds)
        messages += [{"role": "assistant", "content": text}, user("Name one of them.")]
        followed.append(first_token(args, messages)[0])
    result["long_prompt_tokens"] = chat(args, messages[:1], 1)["usage"]["prompt_tokens"]
    result["long_prompt_first_token_ms"] = 1000 * statistics.median(new)
    result["follow_up_first_token_ms"] = 1000 * statistics.median(followed)

    if args.second_model:
        turns = []
        first_token(args, [user("Hi")], args.second_model)
        for _ in range(args.runs):
            for model in (args.model, args.second_model):
                turns.append(first_token(
                    args, [user(f"[{uuid.uuid4().hex[:8]}] Say hello.")], model)[0])
        result["change_model_first_token_ms"] = {
            args.model: 1000 * statistics.median(turns[::2]),
            args.second_model: 1000 * statistics.median(turns[1::2])}

    result["tokens_per_second"] = {
        str(count): median(lambda: writing_speed(args, count)) for count in args.chats}

    if args.json:
        print(json.dumps(result, indent=2))
        return
    print(f"Model: {args.model}, median of {args.runs} runs")
    print(f"First token, short prompt:        {result['short_prompt_first_token_ms']:.0f} ms")
    print(f"First token, {result['long_prompt_tokens']} token prompt:   "
          f"{result['long_prompt_first_token_ms']:.0f} ms")
    print(f"First token, its next message:    {result['follow_up_first_token_ms']:.0f} ms")
    for model, ms in result.get("change_model_first_token_ms", {}).items():
        print(f"First token after changing to {model}: {ms:.0f} ms")
    for count, speed in result["tokens_per_second"].items():
        print(f"{count} chat(s) at the same time:       {speed:.1f} tokens/s in total")


if __name__ == "__main__":
    try:
        main()
    except urllib.error.HTTPError as error:
        sys.exit(f"The server answered {error.code}: {error.read().decode(errors='replace')}")
    except (OSError, RuntimeError) as error:
        sys.exit(f"Failed: {error}")
