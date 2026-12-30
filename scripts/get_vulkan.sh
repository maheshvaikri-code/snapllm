#!/usr/bin/env bash
# Installs what is needed to build SnapLLM with -DSNAPLLM_VULKAN=ON on Ubuntu and on Windows (Git Bash).
# Made for the build computers of GitHub: it changes the system.
#
#   bash scripts/get_vulkan.sh FOLDER
#
# On Linux, the headers are then in FOLDER/include. On Windows, set VULKAN_SDK to FOLDER.
set -euo pipefail

folder="${1:?Name a folder}"
version=1.4.357.0

load() {  # address file sha256
  curl -fsSL --retry 3 -o "$2" "$1"
  echo "$3  $2" | sha256sum -c -
}

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
if [[ "$(uname -s)" == Linux ]]; then
  sudo apt-get update
  sudo apt-get install -y libvulkan-dev
  # Ubuntu 22.04 has too old headers. This is the commit of vulkan-sdk-$version.
  load "https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/e3b1eec08173d6b825cd3ac88c885a63b621504a" \
    "$work/headers.tar.gz" f492279345cbc10708b64fcd432b3ff6c8246a5837c4db2b649abba00cf82208
  mkdir -p "$folder"
  tar -xzf "$work/headers.tar.gz" -C "$folder" --strip-components=1
else
  load "https://sdk.lunarg.com/sdk/download/$version/windows/vulkansdk-windows-X64-$version.exe" \
    "$work/sdk.exe" 81f474711e9042f4cd22b31b2f7a8870db2e428b21586fb43dd80150be97310d
  "$work/sdk.exe" --root "$(cygpath -w "$folder")" --accept-licenses --default-answer --confirm-command install
  test -f "$folder/Lib/vulkan-1.lib"
fi
