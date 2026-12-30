#!/usr/bin/env bash
# Finds AVX-512 in what was compiled for SnapLLM. Many processors do not have it, and the program would end there.
# This looks at the compiled files and not at the program: OpenSSL is in it too, and has AVX-512
# code that it uses only after it has asked the processor.
#
#   bash scripts/check_cpu_requirements.sh build_cpu
set -euo pipefail

build="${1:?Name the build folder}"
count=0
found=0
while IFS= read -r -d '' file; do
  count=$((count + 1))
  code="$(objdump -d "$file")"
  if [[ "$code" == *%zmm* ]]; then
    echo "AVX-512 in $file" >&2
    found=1
  fi
done < <(find "$build" -name '*.o' -print0)

if [ "$count" -lt "${2:-100}" ]; then
  echo "Only $count compiled files in $build, so this check says nothing" >&2
  exit 1
fi
if [ "$found" -ne 0 ]; then
  echo "SnapLLM would need AVX-512, which many processors do not have" >&2
  exit 1
fi
echo "No AVX-512 in $count compiled files"
