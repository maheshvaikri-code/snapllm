# SnapLLM Quick Start Guide
<p align="center">
  <img src="logo_files/FULL_TRIMMED_transparent.png" alt="SnapLLM Logo" width="400"/>
</p>

<h1 align="center">Local Multi-Model LLM Inference with Desktop UI, CLI & API</h1>

<p align="center">
  <strong>Arxiv Paper Link to be added</strong>
</p>
<p align="center">
  <a href="https://www.linkedin.com/company/aroora-ai-labs">
    <img src="logo_files/AROORA_315x88.png" alt="AroorA AI Lab" width="180"/>
  </a>
</p>

Get up and running with SnapLLM in under 5 minutes.

---

## Table of Contents

- [Prerequisites](#prerequisites)
- [Option 1: Download Pre-built Release](#option-1-download-pre-built-release)
- [Option 2: Build from Source](#option-2-build-from-source)
- [Running the Server](#running-the-server)
- [Loading Your First Model](#loading-your-first-model)
- [Making Your First Request](#making-your-first-request)
- [Multi-Model Switching](#multi-model-switching)
- [Using the Web UI](#using-the-web-ui)
- [Troubleshooting](#troubleshooting)

---

## Prerequisites

### Hardware Requirements

| | Small models, 4B | Medium models, 8B |
|---|---|---|
| Memory | 8 GB | 16 GB |
| Free disk space | 3 GB | 6 GB |

A GPU is not required, but much faster: NVIDIA with CUDA, AMD and Intel with Vulkan, or Apple Silicon.

### Software Requirements

- **Windows 10/11**, **Linux** (Ubuntu 22.04 or later), or **macOS 14** or later on Apple Silicon
- For NVIDIA GPUs: driver 528.33 or later on Windows, 525.60 on Linux. The `cuda` download gets the other files at the first start

### Getting Models

A model is one file in the GGUF format. SnapLLM suggests some for your computer and can download them, see [Loading Your First Model](#loading-your-first-model).
To choose yourself, here are some examples. They are free (Apache 2.0) and published by Qwen:

| Model | Size | For computers with |
|---|---|---|
| [Qwen3 0.6B](https://huggingface.co/Qwen/Qwen3-0.6B-GGUF) | 0.6 GB | less than 8 GB of memory, or a quick try |
| [Qwen3 4B](https://huggingface.co/Qwen/Qwen3-4B-GGUF) (`Q4_K_M`) | 2.5 GB | 8 GB of memory |
| [Qwen3 8B](https://huggingface.co/Qwen/Qwen3-8B-GGUF) (`Q4_K_M`) | 5.0 GB | 16 GB of memory |

There are many more on [Hugging Face](https://huggingface.co/models?sort=trending&search=gguf).

---

## Option 1: Download Pre-built Release

### Step 1: Download

Download the latest release from the [Releases](https://github.com/maheshvaikri-code/snapllm/releases) page.

Choose:
- `snapllm-X.X.X-windows-x64-cuda.zip` for Windows with an NVIDIA GPU
- `snapllm-X.X.X-linux-x64-cuda.tar.gz` for Linux with an NVIDIA GPU
- `snapllm-X.X.X-macos-arm64.tar.gz` for Macs with Apple Silicon (uses the GPU)
- `snapllm-X.X.X-windows-x64-vulkan.zip` or `snapllm-X.X.X-linux-x64-vulkan.tar.gz` with a GPU
  of AMD or Intel
- `snapllm-X.X.X-windows-x64-cpu.zip` or `snapllm-X.X.X-linux-x64-cpu.tar.gz` without a GPU

The `cuda` downloads need some files of the NVIDIA CUDA Toolkit, which are not included. At the first start, SnapLLM offers to load them
from NVIDIA (about 430 MB on Windows, 525 MB on Linux), and checks that they are the right ones. NVIDIA has its
[own licence](https://docs.nvidia.com/cuda/eula/) for them.

### Step 2: Extract

```bash
# Windows (PowerShell)
Expand-Archive snapllm-X.X.X-windows-x64-cuda.zip -DestinationPath snapllm

# Linux
tar -xzf snapllm-X.X.X-linux-x64-cuda.tar.gz
cd snapllm-X.X.X-linux-x64-cuda

# macOS
tar -xzf snapllm-X.X.X-macos-arm64.tar.gz
cd snapllm-X.X.X-macos-arm64
```

### Step 3: Run

```bash
# Windows
run_server.bat

# Linux and macOS
./run_server.sh
```

### Encrypted connections

When other computers use SnapLLM, give it a certificate. To try it, [mkcert](https://github.com/FiloSottile/mkcert)
makes one that your computer trusts:

```bash
mkcert -install
mkcert -cert-file cert.pem -key-file key.pem localhost
./run_server.sh --tls-cert cert.pem --tls-key key.pem
```

On Windows, use `run_server.bat` with the same options. Then open `https://localhost:6930`. See
[HTTPS](DEVELOPER_GUIDE.md#https) for other computers and real certificates.

### Opening it on a Mac

The Mac download needs Apple Silicon and macOS 14 or later (before 1.18.0:
macOS 26). It is not signed by Apple, so macOS may block it with a message such
as "Apple could not verify...". If you downloaded it from the Releases page
above, allow it once in Terminal, from the extracted folder:

```bash
xattr -dr com.apple.quarantine .
./run_server.sh
```

This removes the "downloaded from the internet" mark from this folder only. You
can also choose **Open Anyway** in System Settings > Privacy & Security after
macOS blocks it.

Docker on a Mac cannot use the Apple GPU, so use this download or a source build
instead.

---

## Option 2: Build from Source

### Step 1: Clone Repository

```bash
git clone --recursive https://github.com/maheshvaikri-code/snapllm.git
cd snapllm
```

### Step 2: Build

**Windows (GPU):**
```cmd
build_gpu.bat
```

**Windows (CPU only):**
```cmd
build_cpu.bat
```

**Linux (GPU):**
```bash
chmod +x build.sh
./build.sh gpu
```

**Linux (CPU only):**
```bash
./build.sh
```

**macOS (Apple Silicon, uses the GPU):**
```bash
cmake -S . -B build_cpu -DSNAPLLM_CUDA=OFF -DSNAPLLM_AVX2=OFF -DSNAPLLM_OPENMP=OFF
cmake --build build_cpu -j 6
```

### Step 3: Verify Build

```bash
# Windows
build_gpu\bin\snapllm.exe --help

# Linux
./build_gpu/bin/snapllm --help
```

---

## Running the Server

### Basic Server Start

```bash
# Windows
build_gpu\bin\snapllm.exe --server --port 6930

# Linux
./build_gpu/bin/snapllm --server --port 6930
```

You should see:
```
================================================================
  SnapLLM HTTP Server v1.20.0
================================================================
  Listening on: http://127.0.0.1:6930
  Workspace:    C:\Users\YourName\SnapLLM_Workspace  (Windows)
                /home/yourname/SnapLLM_Workspace     (Linux)
  Browser origins: strict allowlist
================================================================
```

> **Note:** The workspace directory is automatically created in your home folder.
> - **Windows**: `%USERPROFILE%\SnapLLM_Workspace` (e.g., `C:\Users\YourName\SnapLLM_Workspace`)
> - **Linux/macOS**: `~/SnapLLM_Workspace` (e.g., `/home/yourname/SnapLLM_Workspace`)
>
> To use a custom location: `snapllm --server --workspace-root "D:\MyWorkspace"`
>
> The default loopback bind does not require a key. Before binding to any
> non-loopback address, set `SNAPLLM_API_KEY` to 32–4096 visible ASCII
> characters. See [Network access and Docker](#network-access-and-docker).

### Verify Server is Running

```bash
curl http://localhost:6930/health
```

Response:
```json
{"status": "ok", "version": "1.20.0"}
```

---

## Network Access and Docker

SnapLLM defaults to `127.0.0.1`. Keep that default unless another machine
must connect.

For a non-loopback listener, generate a random API key with at least 32 visible
ASCII characters and provide it only through the environment:

```bash
export SNAPLLM_API_KEY='replace-with-a-random-value-at-least-32-characters'
./build_gpu/bin/snapllm --server --host 0.0.0.0 --port 6930

curl -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  http://localhost:6930/api/v1/models
```

`X-API-Key` is also accepted. `/` and `/health` are public; other API routes
require the configured key. Requests with an unexpected Host are rejected.
Browser origins are exact-match allowlisted with repeatable `--cors-origin`
options or the comma-separated `SNAPLLM_CORS_ORIGINS` environment variable.

To run SnapLLM in Docker without its source code, follow [SnapLLM in Docker](docker/README.md).

The included Compose configuration publishes the service only on host loopback
and creates an API key if you do not set `SNAPLLM_API_KEY`:

```bash
mkdir -p workspace models
docker compose up --build
```

The web UI on your own computer gets a generated key by itself. The log does not show it:

```bash
docker compose exec snapllm cat /app/.config/snapllm/api_key   # Shows the generated key, for programs that need it
```

This builds the CPU image and mounts `./models`. To use another folder, set
`SNAPLLM_HOST_MODELS_PATH` (for example `D:/Models`) before starting. For an
NVIDIA GPU, add the CUDA profile explicitly:

```bash
docker compose -f docker-compose.yml -f docker-compose.cuda.yml up --build
```

The image runs as an unprivileged user (number 999). On Linux, Compose makes this user
the owner of `./workspace` and `./config`, so that it can save there. Compose mounts `./models` read-only and
`./workspace` read/write, drops Linux capabilities, and uses a read-only root
filesystem. API-supplied model and workspace paths are canonicalized and must
remain under their configured roots. To expose the published port beyond the
host, change the Compose port mapping deliberately and place TLS plus network
access controls in front of SnapLLM.

---

## Loading Your First Model

### In the web UI

1. Open `http://localhost:6930`. With a download, it opens by itself.
2. SnapLLM suggests models that your computer can run, with the speed to expect. Click **Download** below **Best for this computer**.
3. Click **Load and chat**.

For other models, use **Get a model** on the Models page. In Docker, see [Downloads in Docker](DEVELOPER_GUIDE.md#downloads-in-docker).

### Via Command Line (at startup)

```bash
# Windows
build_gpu\bin\snapllm.exe --server --port 6930 --load-model mymodel "D:\Models\llama-3-8b.gguf"

# Linux
./build_gpu/bin/snapllm --server --port 6930 --load-model mymodel "/home/user/models/llama-3-8b.gguf"
```

### Via API (after server starts)

```bash
curl -X POST http://localhost:6930/api/v1/models/load \
  -H "Content-Type: application/json" \
  -d '{
    "model_id": "llama3",
    "file_path": "D:/Models/llama-3-8b-instruct.Q5_K_M.gguf"
  }'
```

Response:
```json
{
  "status": "success",
  "message": "Model loaded: llama3",
  "model_type": "Text LLM",
  "load_time_ms": 2500.5,
  "active": true
}
```

### Verify Model is Loaded

```bash
curl http://localhost:6930/api/v1/models
```

---

## Making Your First Request

### Chat Completion (OpenAI-compatible)

```bash
curl -X POST http://localhost:6930/v1/chat/completions \
  -H "Content-Type: application/json" \
  -d '{
    "model": "llama3",
    "messages": [
      {"role": "system", "content": "You are a helpful assistant."},
      {"role": "user", "content": "What is the capital of France?"}
    ],
    "max_tokens": 100
  }'
```

Response:
```json
{
  "id": "chatcmpl-abc123",
  "object": "chat.completion",
  "model": "llama3",
  "choices": [
    {
      "index": 0,
      "message": {
        "role": "assistant",
        "content": "The capital of France is Paris."
      },
      "finish_reason": "stop"
    }
  ],
  "usage": {
    "prompt_tokens": 25,
    "completion_tokens": 8,
    "total_tokens": 33,
    "tokens_per_second": 65.5
  }
}
```

### Streaming Response

```bash
curl -X POST http://localhost:6930/v1/chat/completions \
  -H "Content-Type: application/json" \
  -d '{
    "model": "llama3",
    "messages": [{"role": "user", "content": "Count from 1 to 5"}],
    "stream": true
  }'
```

---

## Multi-Model Switching

SnapLLM can select another already-loaded model without reloading its weights.
Observed latency depends on residency, hardware, and memory pressure.

### Load Multiple Models

```bash
# Load first model
curl -X POST http://localhost:6930/api/v1/models/load \
  -H "Content-Type: application/json" \
  -d '{"model_id": "general", "file_path": "/models/llama-3-8b.gguf"}'

# Load second model
curl -X POST http://localhost:6930/api/v1/models/load \
  -H "Content-Type: application/json" \
  -d '{"model_id": "coder", "file_path": "/models/codellama-7b.gguf"}'
```

### Select a Loaded Model

```bash
# Select the loaded coder model
curl -X POST http://localhost:6930/api/v1/models/switch \
  -H "Content-Type: application/json" \
  -d '{"model_id": "coder"}'
```

### Query the Active Model

```bash
curl -X POST http://localhost:6930/v1/chat/completions \
  -H "Content-Type: application/json" \
  -d '{
    "model": "coder",
    "messages": [{"role": "user", "content": "Write a bubble sort function in Python"}]
  }'
```

---

## Using the Web UI

The downloads and the Docker images contain the web UI. Start the server and open `http://localhost:6930`.

### Run the server in the background

SnapLLM can keep running after the terminal closes:

```powershell
snapllm.exe --daemon --port 6930
snapllm.exe --daemon-status
snapllm.exe --daemon-stop
```

There is one such server for each user. If it does not start, run the same command with `--server`
instead of `--daemon` to see the reason.

To start it when you log in, see `packaging/windows/install-daemon.ps1`,
`packaging/systemd/snapllm.service` or `packaging/macos/com.snapllm.daemon.plist`.

### Change the web UI yourself

For work on the web UI, run it from the source code. You need **Node.js 20.19+** from
https://nodejs.org/ and a running server:

```bash
node --version   # Should show v20.19.x or higher
cd desktop-app
npm install      # Only the first time
npm run dev
```

Then open `http://localhost:9780`.

### UI Pages Overview

| Page | Description | How to Use |
|------|-------------|------------|
| **Dashboard** | System overview, health metrics | View GPU/CPU usage, loaded models |
| **Chat** | Interactive chat interface | Select model, type messages, get responses |
| **Models** | Model management | Load new models, view loaded models, scan folders |
| **Quick Switch** | Loaded-model selection | Select another resident model |
| **Images** | Stable Diffusion generation | Enter prompt, generate images (requires SD model) |
| **Vision** | Multimodal analysis | Upload image, ask questions about it |
| **Contexts** | vPID L2 KV cache | Ingest documents for indexed cache lookup |
| **A/B Compare** | Side-by-side comparison | Compare responses from 2 models |
| **Playground** | API testing | Test raw API calls |
| **Metrics** | Performance analytics | View tokens/sec, latency, memory usage |

### Quick Workflow: Multi-Model Switching

1. **Load multiple models** via Models page
2. **Go to Quick Switch page** (sidebar → Quick Switch)
3. **Click any loaded model card** to select it
4. **Go to Chat** and chat with the active model
5. **Switch again** without reloading

### Troubleshooting UI Issues

**UI shows "Cannot connect to server"**
- Ensure backend is running on port 6930
- Check: `curl http://localhost:6930/health`
- Verify firewall isn't blocking port 6930

**UI loads but models don't appear**
- Follow the steps on the Dashboard, or load one on the Models page
- Or start backend with `--load-model` flag

**Chat doesn't respond**
- Ensure a model is selected in the dropdown
- Check backend terminal for errors
- Verify model loaded successfully

**"npm install" fails**
- Update Node.js to version 20.19+
- Delete `node_modules` folder and try again
- Run `npm cache clean --force`

**Port 9780 already in use**
- Kill existing process: `npx kill-port 9780`
- Or change port in `desktop-app/vite.config.ts`

---

## CLI Reference

### Complete Command Reference

```bash
snapllm [OPTIONS]
```

### Server Mode Options

| Option | Description | Default |
|--------|-------------|---------|
| `--server` | Start HTTP server mode | - |
| `--port PORT` | Server port | 6930 |
| `--host HOST` | Bind address | 127.0.0.1 |
| `--cors-origin ORIGIN` | Allow one exact browser origin (repeatable) | - |
| `--trusted-proxy ADDRESS` | Believe `X-Forwarded-For` of this proxy (repeatable) | - |
| `--workspace-root PATH` | Workspace directory | ~/SnapLLM_Workspace |
| `--load-model NAME PATH` | Pre-load model (repeatable) | - |

### Text Generation Options

| Option | Description | Default |
|--------|-------------|---------|
| `--prompt TEXT` | Generate text from prompt | - |
| `--generate TEXT` | Alias for --prompt | - |
| `--max-tokens N` | Maximum tokens to generate | 2000 |
| `--temperature N` | Sampling temperature (0.0-2.0) | 0.8 |
| `--top-p N` | Nucleus sampling (0.0-1.0) | 0.95 |
| `--top-k N` | Top-K sampling | 40 |
| `--repeat-penalty N` | Repetition penalty | 1.1 |
| `--seed N` | Random seed (-1 = random) | -1 |
| `--stream` | Enable streaming output | false |

### Model Management Options

| Option | Description |
|--------|-------------|
| `--load-model NAME PATH` | Load a model with given name and path |
| `--switch-model NAME` | Switch to a loaded model |
| `--list-models` | List all loaded models |
| `--stats` | Show cache statistics |
| `--multi-model-test` | Run switching benchmark |

### GPU Configuration

| Option | Description | Default |
|--------|-------------|---------|
| `--gpu-layers N` | Layers on the GPU (-1 = as many as fit) | -1 |
| `--vram-budget N` | GPU memory for chat models in MB, at most what the GPU has free (0 = all of that) | 0 |

### Image Generation Options (Stable Diffusion)

| Option | Description | Default |
|--------|-------------|---------|
| `--load-diffusion NAME PATH` | Load SD model | - |
| `--generate-image PROMPT` | Generate image from prompt | - |
| `--output PATH` | Output image path | output.png |
| `--width N` | Image width | 512 |
| `--height N` | Image height | 512 |
| `--steps N` | Sampling steps | 20 |
| `--cfg-scale N` | CFG guidance scale | 7.0 |
| `--negative PROMPT` | Negative prompt | - |

### Vision/Multimodal Options

| Option | Description |
|--------|-------------|
| `--multimodal MODEL MMPROJ` | Load vision model with projector |
| `--image PATH` | Input image for vision |
| `--vision-prompt TEXT` | Prompt with `<__media__>` marker |

### CLI Examples

#### Server Mode

```bash
# Basic server
bin\snapllm.exe --server

# Server on custom port
bin\snapllm.exe --server --port 8080

# Server with model pre-loaded
bin\snapllm.exe --server --load-model assistant "C:\Models\llama3.gguf"

# Server with multiple models
bin\snapllm.exe --server ^
  --load-model general "C:\Models\llama3.gguf" ^
  --load-model coder "C:\Models\codellama.gguf" ^
  --load-model medical "C:\Models\medicine.gguf"

# Server with custom workspace
bin\snapllm.exe --server --workspace-root "D:\MyWorkspace"
```

#### Direct Text Generation (No Server)

```bash
# Simple generation
bin\snapllm.exe --load-model mymodel "C:\Models\llama3.gguf" ^
  --prompt "Explain quantum computing"

# With sampling parameters
bin\snapllm.exe --load-model mymodel "C:\Models\llama3.gguf" ^
  --prompt "Write a poem about AI" ^
  --temperature 0.9 ^
  --max-tokens 500 ^
  --top-p 0.95

# Streaming output
bin\snapllm.exe --load-model mymodel "C:\Models\llama3.gguf" ^
  --prompt "Count from 1 to 10" ^
  --stream

# Multi-model switching benchmark
bin\snapllm.exe ^
  --load-model a "C:\Models\model1.gguf" ^
  --load-model b "C:\Models\model2.gguf" ^
  --load-model c "C:\Models\model3.gguf" ^
  --multi-model-test
```

#### Image Generation

```bash
# Generate image with Stable Diffusion
bin\snapllm.exe --load-diffusion sd15 "C:\Models\sd-v1-5.ckpt" ^
  --generate-image "A beautiful sunset over mountains" ^
  --output sunset.png ^
  --steps 30 ^
  --cfg-scale 7.5

# With negative prompt
bin\snapllm.exe --load-diffusion sdxl "C:\Models\sdxl.safetensors" ^
  --generate-image "A cute robot" ^
  --negative "blurry, low quality, distorted" ^
  --width 1024 --height 1024 ^
  --output robot.png
```

#### Vision/Multimodal

```bash
# Analyze image with vision model
bin\snapllm.exe ^
  --multimodal "C:\Models\gemma-3-4b.gguf" "C:\Models\mmproj-gemma-3.gguf" ^
  --image "photo.jpg" ^
  --vision-prompt "<__media__> Describe this image in detail" ^
  --max-tokens 500
```

#### Utility Commands

```bash
# Show help
bin\snapllm.exe --help

# List loaded models
bin\snapllm.exe --load-model test "C:\Models\test.gguf" --list-models

# Show cache statistics
bin\snapllm.exe --load-model test "C:\Models\test.gguf" --stats
```

### Environment Variables

| Variable | Description | Default |
|----------|-------------|---------|
| `SNAPLLM_PORT` | Default server port | 6930 |
| `SNAPLLM_API_KEY` | Runtime-only API key; required off loopback | Unset |
| `SNAPLLM_CORS_ORIGINS` | Comma-separated exact browser origins | Unset |
| `SNAPLLM_TRUSTED_PROXIES` | Addresses of your reverse proxies, whose `X-Forwarded-For` is believed | Unset |
| `SNAPLLM_TLS_CERT`, `SNAPLLM_TLS_KEY` | Certificate and private key, to answer [`https://`](DEVELOPER_GUIDE.md#https) | Unset |
| `SNAPLLM_MODEL_DOWNLOADS` | `off`: SnapLLM downloads no models | on |
| `SNAPLLM_HF_MODEL` | A model from Hugging Face to download and load at the start, such as `Qwen/Qwen3-4B-GGUF:Q4_K_M` | - |
| `SNAPLLM_HUGGING_FACE_URL` | A copy of Hugging Face in your network | `https://huggingface.co` |
| `CUDA_VISIBLE_DEVICES` | GPU selection | 0 |

### Exit Codes

| Code | Meaning |
|------|---------|
| 0 | Success |
| 1 | General error |
| 2 | Invalid arguments |
| 3 | Model load failed |
| 4 | Server startup failed |

---

## Troubleshooting

### Server Won't Start

**The Vulkan download does not start (`vulkan-1.dll` or `libvulkan.so.1` is missing)**
- Install the current driver of your graphics card. On Ubuntu: `sudo apt install libvulkan1 mesa-vulkan-drivers`
- Or use the `cpu` download

**Error: CUDA not found**
- Install NVIDIA GPU drivers (525+)
- In the `cuda` download for Windows, run `powershell -ExecutionPolicy Bypass -File get_cuda.ps1`. It loads missing CUDA files into the `bin` folder

**Error: Port 6930 is already in use**
- SnapLLM may be running already: open `http://localhost:6930`
- Stop a server in the background with `snapllm --daemon-stop`
- Or choose another port: `--port 8080`

### Model Won't Load

**Error: File not found**
- Use absolute paths: `D:\Models\model.gguf`
- Escape backslashes in JSON: `D:\\Models\\model.gguf`

**Error: Out of memory**
- Use a smaller quantization (Q4_K_M instead of Q8_0)
- Reduce GPU layers: model loads will use hybrid GPU/CPU

### Slow Performance

**Low tokens/second**
- Ensure CUDA build is being used (not CPU)
- Check GPU utilization with `nvidia-smi`
- Use smaller quantization for faster inference

### Can't Connect from Browser

**CORS errors**
- Browser origins are exact-match allowlisted; add trusted origins with
  `--cors-origin` or `SNAPLLM_CORS_ORIGINS`
- Confirm the request Host matches the configured listener
- Check firewall settings

---

## Next Steps

1. **Read the full [README](README.md)** for complete API documentation
2. **Try the [examples](examples/)** for Python integration
3. **Explore [vPID L2 Context Caching](docs/vPID_L2_Context_KV_Cache_Architecture.md)** for RAG use cases
4. **Join the community** and share your feedback!

---

## Getting Help

- **GitHub Issues**: Report bugs and request features
- **Discussions**: Ask questions and share ideas
- **Documentation**: Check `docs/` folder for detailed guides

---

<p align="center">
  <strong>Happy inferencing!</strong>
</p>

<p align="center">
  <em>Developed by</em><br/>
  <a href="https://aroora.ai">
    <img src="logo_files/AROORA_315x91.png" alt="AroorA AI Lab" width="180"/>
  </a>
</p>


