<p align="center">
  <img src="logo_files/FULL_TRIMMED_transparent.png" alt="SnapLLM Logo" width="400"/>
</p>

<h1 align="center">High-Performance Multi-Model LLM Inference Engine with Sub-Millisecond Model Switching, </br> Switch models in a snap! with Desktop UI, CLI & API</h1>

<p align="center">
  <strong>Arxiv Paper Link to be added</strong>
</p>

# Release Checklist (Public/Release-Grade)

Use this checklist for tagged releases and public distributions.

## Preflight
- Confirm submodules are synced: `git submodule update --init --recursive`
- Verify clean working tree (no local build artifacts)
- Ensure version is updated (see `CMakeLists.txt` project version)

## Build + Smoke Test
### Windows CPU
- `build_cpu.bat`
- Smoke test: `scripts\ci_smoke_test.ps1 -SnapllmPath build_cpu\bin\snapllm.exe`

### Windows GPU (if shipping GPU build)
- `build_gpu.bat`
- Smoke test: `scripts\ci_smoke_test.ps1 -SnapllmPath build_gpu\bin\snapllm.exe`

### Linux CPU
- `./build.sh cpu`
- Smoke test: `scripts/ci_smoke_test.sh build_cpu/bin/snapllm`

### Linux GPU (if shipping GPU build)
- `./build.sh gpu`
- Smoke test: `scripts/ci_smoke_test.sh build_gpu/bin/snapllm`

### macOS (Apple Silicon)
- Built by the release workflow for macOS 14 or later, unsigned. Mac users
  follow "Opening it on a Mac" in `QUICKSTART.md`.
- Smoke test: `scripts/ci_smoke_test.sh build_cpu/bin/snapllm`

### Docker
- The publish workflow pushes `amd64` and `arm64` CPU images under the same tags
  and an `amd64` CUDA image.

### Optional Model Load/Switch Smoke Test
Requires local model files (not included in the repo):

```bash
export SNAPLLM_MODEL1_ID=llama3
export SNAPLLM_MODEL1_PATH=/path/to/model1.gguf
export SNAPLLM_MODEL2_ID=gemma
export SNAPLLM_MODEL2_PATH=/path/to/model2.gguf
scripts/model_smoke_test.sh build_cpu/bin/snapllm
```

### Desktop App
- `cd desktop-app`
- `npm ci`
- `npm run build`

### Python Bindings (optional)
- `cmake -S . -B build_cpu -DSNAPLLM_ENABLE_PYTHON_BINDINGS=ON -DSNAPLLM_CUDA=OFF`
- `cmake --build build_cpu`
- `python -c "import sys; sys.path.insert(0, 'build_cpu/python'); import snapllm_bindings"`

## OpenSSL
- The release stops if `external/openssl/build.cmake` does not have the newest OpenSSL 3.5. To update it, change the
  version and the checksum there and the version in `external/libraries.json`, then run `node scripts/third_party.mjs --write`
- After a security update of OpenSSL, consider a release of SnapLLM: the downloads contain it

## Packaging
- Use `package_release.bat` (Windows) or `package_release.sh` (Linux)
- Verify output package contents match expected targets

## Saved Data
- Rename `tests/saved_data/next` to the new version, and adjust the tests that use it
- Start the previous release, the new one, and the previous one again with the same
  settings folder. See `docs/UPGRADING.md` for what must work

## Release Notes
- Summarize new features and breaking changes
- Provide upgrade notes and known issues

## Final Verification
- Run `/health` check on the packaged binaries
- Confirm no large model files are included
