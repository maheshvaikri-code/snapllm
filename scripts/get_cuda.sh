#!/usr/bin/env bash
# Gets files of the NVIDIA CUDA Toolkit from NVIDIA and checks them. They have a licence of their own:
# https://docs.nvidia.com/cuda/eula/
#
#   get_cuda.sh start FOLDER   For users of the Linux download. FOLDER is the unpacked SnapLLM. Looks if it can start,
#                              and offers to load missing files into FOLDER/lib. -y in front of it does not ask.
#   get_cuda.sh build FOLDER   Puts what is needed to build SnapLLM with -DSNAPLLM_CUDA=ON into FOLDER.
#                              Works on Linux and in Git Bash on Windows. No administrator rights needed.
set -euo pipefail

site=https://developer.download.nvidia.com/compute/cuda/redist

work=""
trap '[[ -z "$work" ]] || rm -rf "$work"' EXIT

load() {  # path sha256, prints the file
  local file="$work/${1##*/}" try
  for try in 1 2 3 4; do  # curl itself does not repeat a download that breaks off
    if curl -fL --connect-timeout 30 --progress-bar -o "$file" "$site/$1" >&2; then
      if echo "$2  $file" | sha256sum -c - >&2; then break; fi
      echo "The file from NVIDIA is not the expected one: $1" >&2
    fi
    if [[ "$try" == 4 ]]; then echo "Could not load $1 from NVIDIA" >&2; return 1; fi
    echo "Trying again ..." >&2
    sleep $((try * 5))
  done
  echo "$file"
}

cudart_linux="cuda_cudart/linux-x86_64/cuda_cudart-linux-x86_64-12.6.77-archive.tar.xz f74689258a60fd9c5bdfa7679458527a55e22442691ba678dcfaeffbf4391ef9"
cublas_linux="libcublas/linux-x86_64/libcublas-linux-x86_64-12.6.4.1-archive.tar.xz ec682bac6387f9cdfd0c20b25a16cd6ed0b8b3b7ff42be9eaeb41828e3a72572"

missing_files() {  # folder; what the program does not find
  LD_LIBRARY_PATH="$1/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ldd "$1/bin/snapllm" | awk '/not found/ {print $1}' | sort -u
}

start() {  # folder yes
  local folder="$1" missing answer path sum file
  missing="$(missing_files "$folder")"
  if grep -q '^libcuda\.so' <<<"$missing"; then
    echo "SnapLLM for NVIDIA GPUs needs the NVIDIA driver, which was not found." >&2
    echo "Install the driver, or use the cpu or vulkan download of SnapLLM." >&2
    return 1
  fi
  if grep -qE '^lib(cudart|cublas|cublasLt)\.so' <<<"$missing"; then
    echo "SnapLLM needs files of the CUDA Toolkit 12. They are not part of this download."
    echo "They can be loaded from NVIDIA now: about 525 MB, and 1.2 GB on the disk while unpacking."
    echo "By using them you accept the licence of NVIDIA: https://docs.nvidia.com/cuda/eula/"
    if [[ "$2" != yes ]]; then
      if [[ ! -t 0 ]]; then
        echo "To load them, run: $folder/get_cuda.sh -y start $folder" >&2
        return 1
      fi
      read -r -p "Load them now? [y/N] " answer
      [[ "$answer" == [yY]* ]] || return 1
    fi
    work="$(mktemp -d "$folder/cuda-load.XXXXXX")"
    mkdir -p "$folder/lib"
    while read -r path sum; do
      file="$(load "$path" "$sum")"
      tar -xJf "$file" -C "$work" --strip-components=1 --wildcards '*/LICENSE' '*/lib/lib*.so.*'
      rm -f "$file"
    done <<<"$cudart_linux"$'\n'"$cublas_linux"
    # Only what SnapLLM uses, and the licence
    mv "$work"/lib/lib{cudart,cublas,cublasLt}.so.* "$folder/lib/"
    mv "$work/LICENSE" "$folder/lib/NVIDIA_LICENSE.txt"
    missing="$(missing_files "$folder")"
  fi
  if [[ -n "$missing" ]]; then
    echo "SnapLLM cannot start, because these libraries are missing:" $missing >&2
    return 1
  fi
}

build() {  # folder
  local folder="$1" list path sum file
  work="$(mktemp -d)"
  mkdir -p "$folder"
  if [[ "$(uname -s)" == Linux ]]; then
    list="$cudart_linux
$cublas_linux
cuda_nvcc/linux-x86_64/cuda_nvcc-linux-x86_64-12.6.85-archive.tar.xz 840deff234d9bef20d6856439c49881cb4f29423b214f9ecd2fa59b7ac323817
cuda_cccl/linux-x86_64/cuda_cccl-linux-x86_64-12.6.77-archive.tar.xz 9c3145ef01f73e50c0f5fcf923f0899c847f487c529817daa8f8b1a3ecf20925
cuda_nvml_dev/linux-x86_64/cuda_nvml_dev-linux-x86_64-12.6.77-archive.tar.xz bf297acf16ddc9340859180c5395689fcd890c1e3295915851de3977f306d601"
  else
    list="cuda_cudart/windows-x86_64/cuda_cudart-windows-x86_64-12.6.77-archive.zip 7a313bc0c93b1a50bb03aa9783a199ae70c3b66e2d8084da65e8254a8577b925
libcublas/windows-x86_64/libcublas-windows-x86_64-12.6.4.1-archive.zip 1a87ec80f8c0e5a39badc87010d479930c5b63abd788b3a05bd688a5980a3d07
cuda_nvcc/windows-x86_64/cuda_nvcc-windows-x86_64-12.6.85-archive.zip 3fb9f76b87c37d02f947354be89b718ad5f2c76b6ab47995265bfa3a068a5e14
cuda_cccl/windows-x86_64/cuda_cccl-windows-x86_64-12.6.77-archive.zip 469b783b6731964170b3d27ae214e97e2a63ec93c57ace3ed4052e6d01261f2e
cuda_nvml_dev/windows-x86_64/cuda_nvml_dev-windows-x86_64-12.6.77-archive.zip 45f2466ff154a44701388a90913b7d1c4c0ec591f0ec33b3d30464d5c2ffbe8d"
  fi
  while read -r path sum; do
    file="$(load "$path" "$sum")"
    if [[ "$file" == *.zip ]]; then
      # The one of Windows can unpack zip files, the one of Git Bash cannot
      "$SYSTEMROOT/System32/tar.exe" -xf "$(cygpath -w "$file")" -C "$(cygpath -w "$folder")" --strip-components=1
    else
      tar -xJf "$file" -C "$folder" --strip-components=1
    fi
    rm -f "$file"
  done <<<"$list"
  # Where nvcc looks on Linux
  if [[ "$(uname -s)" == Linux && ! -e "$folder/lib64" ]]; then ln -s lib "$folder/lib64"; fi
}

yes=no
if [[ "${1:-}" == -y ]]; then yes=yes; shift; fi
folder="${2:-}"
case "${1:-}" in
  start) [[ -x "$folder/bin/snapllm" ]] || { echo "No SnapLLM in '$folder'" >&2; exit 2; }; start "$folder" "$yes" ;;
  build) [[ -n "$folder" ]] || { echo "Name a folder" >&2; exit 2; }; build "$folder" ;;
  *) echo "Use: $0 [-y] start FOLDER, or $0 build FOLDER" >&2; exit 2 ;;
esac
