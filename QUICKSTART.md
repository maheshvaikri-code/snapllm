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
- [Using the Desktop App](#using-the-desktop-app)
- [Troubleshooting](#troubleshooting)

---

## Prerequisites

### Hardware Requirements

| Component | Minimum | Recommended |
|-----------|---------|-------------|
| GPU | NVIDIA GTX 1060 6GB | RTX 3060 12GB+ |
| RAM | 16 GB | 32 GB |
| Storage | 10 GB free | 50 GB+ (for models) |

### Software Requirements

- **Windows 10/11** or **Linux** (Ubuntu 20.04+)
- **NVIDIA GPU Driver** 525+ (for CUDA support)
- **CUDA Toolkit 12.x** (included in release package for Windows)

### Getting Models

Download GGUF models from:
- [Hugging Face](https://huggingface.co/models?sort=trending&search=gguf)
- [TheBloke's Models](https://huggingface.co/TheBloke)

Recommended starter models:
- `Llama-3-8B-Instruct-Q5_K_M.gguf` (~5.5 GB)
- `Mistral-7B-Instruct-v0.2-Q5_K_M.gguf` (~5 GB)
- `Gemma-2-9B-it-Q5_K_M.gguf` (~6.5 GB)

---

## Option 1: Download Pre-built Release

### Step 1: Download

Download the latest release from the [Releases](https://github.com/maheshvaikri-code/snapllm/releases) page.

Choose:
- `snapllm-X.X.X-windows-x64-gpu.zip` for Windows with GPU
- `snapllm-X.X.X-linux-x64-gpu.tar.gz` for Linux with GPU
- `snapllm-X.X.X-macos-arm64.tar.gz` for Macs with Apple Silicon (uses the GPU)
- `snapllm-X.X.X-windows-x64-cpu.zip` or `snapllm-X.X.X-linux-x64-cpu.tar.gz`
  without an NVIDIA GPU

GPU files for Windows and Linux are not attached to every release.

### Step 2: Extract

```bash
# Windows (PowerShell)
Expand-Archive snapllm-X.X.X-windows-x64-gpu.zip -DestinationPath snapllm

# Linux
tar -xzf snapllm-X.X.X-linux-x64-gpu.tar.gz
cd snapllm-X.X.X-linux-x64-gpu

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
  SnapLLM HTTP Server v1.18.1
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
{"status": "ok", "version": "1.18.1"}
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

The included Compose configuration publishes the service only on host loopback:

```bash
mkdir -p workspace models
export SNAPLLM_API_KEY='replace-with-a-random-value-at-least-32-characters'
docker compose up --build
```

Enter this key in the web UI at `http://localhost:9780`, under Settings. The page
does not store it, so enter it again after reloading. Without `SNAPLLM_API_KEY`, SnapLLM
generates a key, and the web UI on your own computer gets it by itself.

This builds the CPU image and mounts `./models`. To use another folder, set
`SNAPLLM_HOST_MODELS_PATH` (for example `D:/Models`) before starting. For an
NVIDIA GPU, add the CUDA profile explicitly:

```bash
docker compose -f docker-compose.yml -f docker-compose.cuda.yml up --build
```

The image runs as an unprivileged user. Compose mounts `./models` read-only and
`./workspace` read/write, drops Linux capabilities, and uses a read-only root
filesystem. API-supplied model and workspace paths are canonicalized and must
remain under their configured roots. To expose the published port beyond the
host, change the Compose port mapping deliberately and place TLS plus network
access controls in front of SnapLLM.

---

## Loading Your First Model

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

## Using the Desktop UI

The SnapLLM Desktop UI provides a beautiful web interface for managing models and chatting.

### Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                     Your Browser                             │
│                  http://localhost:9780                       │
└─────────────────────┬───────────────────────────────────────┘
                      │ HTTP/REST
                      ▼
┌─────────────────────────────────────────────────────────────┐
│              SnapLLM Desktop UI (React + Vite)              │
│                     Port: 9780                               │
└─────────────────────┬───────────────────────────────────────┘
                      │ HTTP/REST API calls
                      ▼
┌─────────────────────────────────────────────────────────────┐
│              SnapLLM Backend Server (C++)                   │
│                     Port: 6930                               │
│                                                              │
│  ┌─────────┐  ┌─────────┐  ┌─────────┐  ┌─────────┐        │
│  │ Model A │  │ Model B │  │ Model C │  │   ...   │        │
│  └─────────┘  └─────────┘  └─────────┘  └─────────┘        │
└─────────────────────────────────────────────────────────────┘
```

### Prerequisites for UI

- **Node.js 20.19+** - Download from https://nodejs.org/
- **npm** (comes with Node.js)

Verify installation:
```bash
node --version   # Should show v20.19.x or higher
npm --version    # Should show 9.x.x or higher
```

### Step 1: Start the Backend Server

**Important:** The backend MUST be running before starting the UI.

```bash
# Windows - Option A: Double-click
run_server.bat

# Windows - Option B: Command line
bin\snapllm.exe --server --port 6930

# Windows - Option C: With a model pre-loaded
bin\snapllm.exe --server --port 6930 --load-model mymodel "C:\Models\llama-3-8b.gguf"
```

Wait until you see:
```
================================================================
  SnapLLM HTTP Server v1.13.0
================================================================
  Listening on: http://127.0.0.1:6930
  Workspace:    C:\Users\YourName\SnapLLM_Workspace
  Browser origins: strict allowlist
================================================================
```

Verify the backend is running:
```bash
curl http://localhost:6930/health
# Should return: {"status":"ok","version":"1.18.1"...}

## Run the local API as a background daemon

SnapLLM can keep the loopback API available after the terminal closes:

```powershell
snapllm.exe --daemon --port 6930
snapllm.exe --daemon-status
snapllm.exe --daemon-stop
```

The daemon is user-scoped and binds to loopback by default. For login-start
integration, use `packaging/windows/install-daemon.ps1`,
`packaging/systemd/snapllm.service`, or
`packaging/macos/com.snapllm.daemon.plist` for the native platform service.
```

### Step 2: Start the Desktop UI

Open a **new terminal** (keep the backend running):

```bash
# Navigate to the desktop-app folder
cd desktop-app

# Install dependencies (first time only)
npm install

# Start the development server
npm run dev
```

You should see:
```
  VITE v5.x.x  ready in xxx ms

  ➜  Local:   http://localhost:9780/
  ➜  Network: http://192.168.x.x:9780/
```

### Step 3: Open the UI in Browser

Open your browser and navigate to:

```
http://localhost:9780
```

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

### Quick Workflow: Load Model and Chat

1. **Go to Models page** (sidebar → Models)
2. **Click "Load Model"** button
3. **Fill in the form:**
   - Model ID: `assistant` (any name you want)
   - File Path: `C:\Models\llama-3-8b-instruct.Q5_K_M.gguf` (your actual path)
   - Model Type: `auto`
4. **Click "Load"** and wait for completion
5. **Go to Chat page** (sidebar → Chat)
6. **Select your model** from the dropdown
7. **Type a message** and press Enter
8. **See the response** stream in real-time!

### Quick Workflow: Multi-Model Switching

1. **Load multiple models** via Models page
2. **Go to Quick Switch page** (sidebar → Quick Switch)
3. **Click any loaded model card** to select it
4. **Go to Chat** and chat with the active model
5. **Switch again** without reloading - that's the SnapLLM magic!

### Running Both as Services (Production)

For a more permanent setup, you can run both as background services:

**Windows (PowerShell):**
```powershell
# Terminal 1: Backend
Start-Process -NoNewWindow -FilePath "bin\snapllm.exe" -ArgumentList "--server --port 6930"

# Terminal 2: Frontend
cd desktop-app
npm run dev
```

**Linux:**
```bash
# Terminal 1: Backend
./bin/snapllm --server --port 6930 &

# Terminal 2: Frontend
cd desktop-app
npm run dev &
```

### Troubleshooting UI Issues

**UI shows "Cannot connect to server"**
- Open the web UI at `http://localhost:9780`; `http://localhost:6930/` is the API root, not the UI.
- Start the web UI with `start_frontend.bat` after starting the backend.
- Ensure backend is running on port 6930
- Check: `curl http://localhost:6930/health`
- Verify firewall isn't blocking port 6930

**UI loads but models don't appear**
- Load models via the Models page first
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
| `--gpu-layers N` | Layers to offload to GPU (-1 = all) | -1 |
| `--vram-budget N` | VRAM budget in MB (0 = auto) | 0 |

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

**Error: CUDA not found**
- Install NVIDIA GPU drivers (525+)
- Ensure CUDA DLLs are in the `bin` folder or PATH

**Error: Port already in use**
- Change port: `--port 8080`
- Or kill the process using port 6930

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


