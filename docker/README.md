![SnapLLM](https://raw.githubusercontent.com/maheshvaikri-code/snapllm/main/logo_files/SnapLLM_Small_transparent_320x103.png)

# SnapLLM

| [![Release](https://img.shields.io/github/v/release/maheshvaikri-code/snapllm?label=release&style=flat-square)](https://github.com/maheshvaikri-code/snapllm/releases) | [![CI](https://img.shields.io/github/actions/workflow/status/maheshvaikri-code/snapllm/ci.yml?branch=main&label=CI&style=flat-square)](https://github.com/maheshvaikri-code/snapllm/actions/workflows/ci.yml) | [![CodeQL](https://img.shields.io/github/actions/workflow/status/maheshvaikri-code/snapllm/codeql.yml?branch=main&label=CodeQL&style=flat-square)](https://github.com/maheshvaikri-code/snapllm/actions/workflows/codeql.yml) | [![License: MIT](https://img.shields.io/badge/license-MIT-blue?style=flat-square)](https://github.com/maheshvaikri-code/snapllm/blob/main/LICENSE) |
|---|---|---|---|
| [![NVIDIA: CUDA](https://img.shields.io/badge/NVIDIA-CUDA_12-76B900?style=flat-square&logo=nvidia&logoColor=white)](https://github.com/maheshvaikri-code/snapllm#nvidia-gpus) | [![AMD: Vulkan or ROCm](https://img.shields.io/badge/AMD-Vulkan_%7C_ROCm-ED1C24?style=flat-square&logo=amd&logoColor=white)](https://github.com/maheshvaikri-code/snapllm#gpus-of-amd-and-intel) | [![Intel: Vulkan](https://img.shields.io/badge/Intel-Vulkan-0071C5?style=flat-square&logo=intel&logoColor=white)](https://github.com/maheshvaikri-code/snapllm#gpus-of-amd-and-intel) | [![Apple Silicon: Metal](https://img.shields.io/badge/Apple_Silicon-Metal-555555?style=flat-square&logo=apple&logoColor=white)](https://github.com/maheshvaikri-code/snapllm/blob/main/QUICKSTART.md#opening-it-on-a-mac) |
| [![Tools: MCP](https://img.shields.io/badge/tools-MCP-8A2BE2?style=flat-square)](https://github.com/maheshvaikri-code/snapllm/blob/main/DEVELOPER_GUIDE.md#tools-from-mcp-servers) | [![API: OpenAI and Anthropic](https://img.shields.io/badge/API-OpenAI_%7C_Anthropic-8A2BE2?style=flat-square)](https://github.com/maheshvaikri-code/snapllm#api-reference) | [![llama.cpp b13666](https://img.shields.io/badge/llama.cpp-b13666-orange?style=flat-square)](https://github.com/ggml-org/llama.cpp) | [![Docker: amd64 and arm64](https://img.shields.io/badge/Docker-amd64_%7C_arm64-2496ED?style=flat-square&logo=docker&logoColor=white)](https://hub.docker.com/r/maheshvaikri/snapllm) |

**Run AI models on your own computer or server, with a web UI and an API that works with apps made for OpenAI and Anthropic.**

**Private.** Chats stay on your computer. Cloud providers are off until you allow them.

[Source code](https://github.com/maheshvaikri-code/snapllm) ·
[Documentation](https://github.com/maheshvaikri-code/snapllm/blob/main/DEVELOPER_GUIDE.md) ·
[Demo videos](#demo-videos) ·
[Changes](https://github.com/maheshvaikri-code/snapllm/blob/main/CHANGELOG.md) ·
[Report a problem](https://github.com/maheshvaikri-code/snapllm/issues)

## What you can do

| Goal | With SnapLLM |
|---|---|
| **Start easily** | SnapLLM suggests models that fit your hardware, and downloads them from Hugging Face with one click |
| **Chat and documents** | Ask about PDF, Word, web and text files, and about pictures. Answers name the pages they are based on |
| **Pictures and speech** | Create pictures, turn recordings into text or subtitles, and have texts read aloud |
| **Connect your apps** | Works with apps made for OpenAI and Anthropic, and with tools from MCP servers. Embeddings, ranking, batches and JSON that fits a schema |
| **Use several servers** | One address for local models, vLLM, SGLang, Ollama, other SnapLLM servers and cloud providers. Routes choose by order, load, price, speed or percent |
| **Work as a team** | API keys with roles, limits and budgets, single sign-on, usage and costs, alerts, guardrails and an audit log |
| **Run it safely** | HTTPS, encrypted documents and backups, metrics for Prometheus and traces for OpenTelemetry |

**Models:** Llama, Qwen, Gemma, Mistral, Phi, DeepSeek and other GGUF models. Stable Diffusion 1.5, SDXL, SD3 and FLUX for pictures.
Qwen3-ASR, Qwen3-TTS and Soprano for speech.

## Which image?

| Tag | For | Processor |
|---|---|---|
| `1.20.0`, `latest` | Any computer, without a GPU | Intel/AMD (`amd64`) and ARM (`arm64`) |
| `1.20.0-cuda`, `cuda` | NVIDIA GPUs | Intel/AMD (`amd64`) |

The ARM image needs ARMv8.2 with dot product support, such as AWS Graviton2 or later, or Raspberry Pi 5.

### Which one for my graphics card?

| Your hardware | Best choice | In Docker |
|---|---|---|
| **NVIDIA** (GTX 10 or later) | CUDA | `1.20.0-cuda`, see [With an NVIDIA GPU](#with-an-nvidia-gpu) |
| **AMD** on Linux | Vulkan [download](https://github.com/maheshvaikri-code/snapllm/releases), without Docker | Build the ROCm image, see [With an AMD GPU](#with-an-amd-gpu) |
| **AMD** on Windows | Vulkan [download](https://github.com/maheshvaikri-code/snapllm/releases) | CPU only |
| **Intel** Arc and graphics in the processor | Vulkan [download](https://github.com/maheshvaikri-code/snapllm/releases) | CPU only |
| **Apple Silicon** | Mac [download](https://github.com/maheshvaikri-code/snapllm/releases), with Metal | CPU only, because Docker on a Mac cannot use the GPU |
| **No graphics card** | The normal image | `1.20.0` |

CUDA, Vulkan and ROCm are made and checked on GitHub, which has no such graphics cards. SnapLLM 1.20.0 was not tried on real cards of
AMD and Intel, and its NVIDIA image not yet either. [Tell us](https://github.com/maheshvaikri-code/snapllm/issues) how it runs on yours.

Use a version number instead of `latest`, so that SnapLLM only changes when you want it.

## Start

**1. Start SnapLLM.** In PowerShell, write the command on one line, without the `\`.

```bash
docker run -d --name snapllm --restart unless-stopped \
  -p 127.0.0.1:6930:6930 \
  -v snapllm-models:/models \
  -v snapllm-data:/workspace \
  -v snapllm-config:/app/.config/snapllm \
  maheshvaikri/snapllm:1.20.0
```

**2. Show your API key.** SnapLLM made it at the first start. Treat it like a password.

```bash
docker exec snapllm cat /app/.config/snapllm/api_key
```

**3. Open http://localhost:6930** and enter the key under **Server Settings**. The Dashboard then suggests a model for your
computer. Click **Download**, then **Load and chat**.

The page forgets the key when you reload it. See [Skip entering the key](#skip-entering-the-key) for your own computer.

### Start with a model

SnapLLM can also download and load a model by itself. Add this line to the command of step 1, before the last one:

```bash
  -e SNAPLLM_HF_MODEL=Qwen/Qwen3-4B-GGUF:Q4_K_M \
```

It is the name of a model on [Hugging Face](https://huggingface.co/models?search=gguf) and the kind of file. Without `:Q4_K_M`, SnapLLM
takes the file that fits your computer best. `docker logs -f snapllm` shows the progress.

## With an NVIDIA GPU

You need the NVIDIA driver and the
[NVIDIA Container Toolkit](https://docs.nvidia.com/datacenter/cloud-native/container-toolkit/latest/install-guide.html).
On Windows, Docker Desktop with WSL 2 includes the toolkit.

```bash
docker run -d --name snapllm --restart unless-stopped --gpus all \
  -p 127.0.0.1:6930:6930 \
  -v snapllm-models:/models \
  -v snapllm-data:/workspace \
  -v snapllm-config:/app/.config/snapllm \
  maheshvaikri/snapllm:1.20.0-cuda
```

The **Metrics** page shows whether SnapLLM found the GPU, and what to do if not.

## With an AMD GPU

There is no finished image for AMD. On Linux with the `amdgpu` driver, build one with ROCm from the source code, and start it:

```bash
docker build -t snapllm:1.20.0-rocm -f Dockerfile.rocm https://github.com/maheshvaikri-code/snapllm.git#v1.20.0
```

```bash
docker run -d --name snapllm --restart unless-stopped \
  --device /dev/kfd --device /dev/dri \
  --group-add $(getent group render | cut -d: -f3) \
  -p 127.0.0.1:6930:6930 \
  -v snapllm-models:/models \
  -v snapllm-data:/workspace \
  -v snapllm-config:/app/.config/snapllm \
  snapllm:1.20.0-rocm
```

It is built for Radeon RX 6800/6900 (`gfx1030`), RX 7000, RX 9000 and the graphics of Ryzen AI 300 processors. The
[Vulkan download](https://github.com/maheshvaikri-code/snapllm/releases) works on more cards and needs only the graphics driver, so try it first. More in
[GPUs of AMD and Intel](https://github.com/maheshvaikri-code/snapllm#gpus-of-amd-and-intel).

## With Docker Compose

Save this as `compose.yaml`, and run `docker compose up -d`:

```yaml
services:
  snapllm:
    image: maheshvaikri/snapllm:1.20.0    # NVIDIA: 1.20.0-cuda, and remove the # before gpus
    # gpus: all
    container_name: snapllm
    restart: unless-stopped
    ports:
      - "127.0.0.1:6930:6930"
    volumes:
      - models:/models
      - data:/workspace
      - config:/app/.config/snapllm
    read_only: true
    tmpfs:
      - /tmp
    cap_drop:
      - ALL
    security_opt:
      - no-new-privileges:true

volumes:
  models:
  data:
  config:
```

## Use your own models

SnapLLM runs models in the GGUF format. To use a folder that you already have, replace the line with `snapllm-models`:

```bash
  -v /path/to/your/models:/models:ro \
```

With `:ro`, SnapLLM can only read the folder, so the web UI cannot download models into it.

## Use it from your programs

Load a model in the web UI first. This shows the names of your models:

```bash
export SNAPLLM_KEY=$(docker exec snapllm cat /app/.config/snapllm/api_key)
curl http://localhost:6930/v1/models -H "Authorization: Bearer $SNAPLLM_KEY"
```

Then send a chat with one of them:

```bash
curl http://localhost:6930/v1/chat/completions \
  -H "Authorization: Bearer $SNAPLLM_KEY" \
  -H "Content-Type: application/json" \
  -d '{"model": "YOUR-MODEL", "messages": [{"role": "user", "content": "Hello!"}]}'
```

| App made for | Address |
|---|---|
| OpenAI | `http://localhost:6930/v1` |
| Anthropic, such as Claude Code | `http://localhost:6930` |

This key may change everything. Make a separate key for each app on the **API Keys** page.

## Demo videos

- [The web UI, with switching models and creating pictures](https://vimeo.com/1157629276) (1 minute)
- [The server and its API](https://vimeo.com/1157624031) (8 minutes)
- [Starting on Windows without Docker, loading a model and chatting](https://github.com/maheshvaikri-code/snapllm/blob/main/video/How_To_Start_Server_Locally.mp4) (1 minute)
- [Creating a picture](https://github.com/maheshvaikri-code/snapllm/blob/main/video/ImageGenerationDemo.mp4) (1 minute)

They show earlier versions, so some pages look different now.

## What to keep

| Folder in the container | Contains |
|---|---|
| `/models` | Models. They can be downloaded again |
| `/workspace` | Saved documents and contexts |
| `/app/.config/snapllm` | Settings, API keys and usage. Without this folder, saved documents cannot be opened any more |

The commands above keep all three in Docker volumes. They stay when you remove the container.
**Server Settings > Backup** saves the settings and keys in one encrypted file.

## Update

```bash
docker pull maheshvaikri/snapllm:NEW-VERSION
docker stop snapllm
docker rm snapllm
```

Then start the new version with the same `docker run` command. SnapLLM copies your settings before a new version uses them.
Read [Upgrading and Going Back](https://github.com/maheshvaikri-code/snapllm/blob/main/docs/UPGRADING.md) first.

## Settings

Add these with `-e NAME=value`. Everything else is in the web UI.

| Name | Meaning |
|---|---|
| `SNAPLLM_API_KEY` | Your own API key with at least 32 characters, instead of a generated one |
| `SNAPLLM_CORS_ORIGINS` | Address of the web UI in the browser, if it is not `http://localhost:6930` |
| `SNAPLLM_TLS_CERT`, `SNAPLLM_TLS_KEY` | Certificate and private key in the container, for `https://` |
| `SNAPLLM_MODEL_DOWNLOADS` | `off` turns downloads of models off |
| `SNAPLLM_TRUSTED_PROXIES` | Addresses of your reverse proxies |
| `SNAPLLM_SHARE_LOCAL_KEY` | See below |

### Skip entering the key

With `-e SNAPLLM_SHARE_LOCAL_KEY=1`, the web UI gets a generated key by itself. **Only use this together with
`-p 127.0.0.1:6930:6930`:** anyone who can connect gets full access.

### Use it from other computers

`-p 127.0.0.1:6930:6930` lets only your own computer connect. Before you change it, set up
[HTTPS](https://github.com/maheshvaikri-code/snapllm/blob/main/DEVELOPER_GUIDE.md#https), do not use
`SNAPLLM_SHARE_LOCAL_KEY`, and limit who can connect with a firewall.

## If something does not work

| Problem | Solution |
|---|---|
| The page does not open | `docker ps` shows whether SnapLLM runs, and `docker logs snapllm` says why not |
| 401, or the page asks for a key | Enter the key from step 2 under **Server Settings** |
| A model does not load, or the container stops | Choose a smaller model, or give Docker more memory in the settings of Docker Desktop |
| Keys, settings or documents are lost after an update | Use the volumes from step 1. If you use folders instead, on Linux make SnapLLM their owner: `sudo chown -R 999 /path/to/folder` |
| The GPU is not used | Check `docker run --rm --gpus all ubuntu nvidia-smi`. If this fails, set up the NVIDIA Container Toolkit first |
| Port 6930 is in use | Write `-p 127.0.0.1:8080:6930 -e SNAPLLM_CORS_ORIGINS=http://localhost:8080`, and open port 8080 |

## Security

SnapLLM runs as a user without special rights. Images since 1.19.0 have a list of their contents and a signed proof of where
they were built:

```bash
gh attestation verify oci://docker.io/maheshvaikri/snapllm:1.20.0 --repo maheshvaikri-code/snapllm
```

Do not use the images 1.17.41 to 1.18.0: they can
[give away the admin key](https://github.com/maheshvaikri-code/snapllm/security/advisories/GHSA-vvqh-pmjr-p6h8).
Report security problems [privately](https://github.com/maheshvaikri-code/snapllm/blob/main/SECURITY.md).

## License

[MIT](https://github.com/maheshvaikri-code/snapllm/blob/main/LICENSE). The licenses of the included software are in the image under
`/usr/share/doc/snapllm`. Models have their own licenses.

Made by [AroorA AI Labs](https://www.linkedin.com/company/aroora-ai-labs). Built on
[llama.cpp](https://github.com/ggml-org/llama.cpp) and [stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp).
Paper: [doi.org/10.32388/7MLDM5](https://doi.org/10.32388/7MLDM5).
