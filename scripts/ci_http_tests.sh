#!/usr/bin/env bash
# Runs the HTTP tests with a tiny real model, so that chats, tools and token counts
# are tested as well. Usage: ci_http_tests.sh <snapllm binary>
set -euo pipefail

SNAPLLM_PATH="${1:?usage: ci_http_tests.sh <snapllm_path>}"
MODEL_URL="https://huggingface.co/ggml-org/tiny-llamas/resolve/6e091d820cbe8f22eeb604d136403eca290b8c1e/stories260K.gguf"
MODEL_SHA256="047bf46455a544931cff6fef14d7910154c56afbc23ab1c5e56a72e69912c04b"

FOLDER="$(mktemp -d)"
trap 'rm -rf "$FOLDER"' EXIT
curl -fsSL --retry 3 -o "$FOLDER/model.gguf" "$MODEL_URL"
ACTUAL="$( (sha256sum "$FOLDER/model.gguf" 2>/dev/null || shasum -a 256 "$FOLDER/model.gguf") | cut -d' ' -f1)"
if [[ "$ACTUAL" != "$MODEL_SHA256" ]]; then
  echo "Unexpected test model: $ACTUAL" >&2
  exit 1
fi
python3 "$(dirname "$0")/../tests/access_http_test.py" "$SNAPLLM_PATH" "$FOLDER/model.gguf"
