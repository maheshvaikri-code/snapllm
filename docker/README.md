# SnapLLM

**Run AI models on your own computer or server, with a web UI and an API that works with apps made for OpenAI and Anthropic.**

- **Private:** chats stay on your computer. Cloud providers are off until you allow them.
- **Easy to start:** SnapLLM suggests models that fit your hardware, and downloads them with one click.
- **More than chat:** ask about documents and pictures, create images, and turn speech into text.
- **Ready for teams:** API keys with limits, single sign-on, usage and costs, and an audit log.

[Source code](https://github.com/maheshvaikri-code/snapllm) ·
[Documentation](https://github.com/maheshvaikri-code/snapllm/blob/main/DEVELOPER_GUIDE.md) ·
[Demo videos](#demo-videos) ·
[Changes](https://github.com/maheshvaikri-code/snapllm/blob/main/CHANGELOG.md) ·
[Report a problem](https://github.com/maheshvaikri-code/snapllm/issues)

## Which image?

| Tag | For | Processor |
|---|---|---|
| `1.19.0`, `latest` | Any computer, without a GPU | Intel/AMD (`amd64`) and ARM (`arm64`) |
| `1.19.0-cuda`, `cuda` | NVIDIA GPUs | Intel/AMD (`amd64`) |

- **Mac:** Docker cannot use the Apple GPU. The [Mac download](https://github.com/maheshvaikri-code/snapllm/releases) is much faster.
- **GPUs of AMD and Intel:** use the [Vulkan download](https://github.com/maheshvaikri-code/snapllm/releases).
- **ARM:** needs ARMv8.2 with dot product support, such as AWS Graviton2 or later, or Raspberry Pi 5.

Use a version number instead of `latest`, so that SnapLLM only changes when you want it.

## Start

**1. Start SnapLLM.** In PowerShell, write the command on one line, without the `\`.

```bash
docker run -d --name snapllm --restart unless-stopped \
  -p 127.0.0.1:6930:6930 \
  -v snapllm-models:/models \
  -v snapllm-data:/workspace \
  -v snapllm-config:/app/.config/snapllm \
  maheshvaikri/snapllm:1.19.0
```

**2. Show your API key.** SnapLLM made it at the first start. Treat it like a password.

```bash
docker exec snapllm cat /app/.config/snapllm/api_key
```

**3. Open http://localhost:6930** and enter the key under **Server Settings**. The Dashboard then suggests a model for your
computer. Click **Download**, then **Load and chat**.

The page forgets the key when you reload it. See [Skip entering the key](#skip-entering-the-key) for your own computer.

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
  maheshvaikri/snapllm:1.19.0-cuda
```

The **Metrics** page shows whether SnapLLM found the GPU, and what to do if not.

## With Docker Compose

Save this as `compose.yaml`, and run `docker compose up -d`:

```yaml
services:
  snapllm:
    image: maheshvaikri/snapllm:1.19.0    # NVIDIA: 1.19.0-cuda, and remove the # before gpus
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
- [Starting the server without Docker](https://github.com/maheshvaikri-code/snapllm/blob/main/video/How_To_Start_Server_Locally.mp4)
- [Creating a picture](https://github.com/maheshvaikri-code/snapllm/blob/main/video/ImageGenerationDemo.mp4)
- [Chatting with a model](https://github.com/maheshvaikri-code/snapllm/blob/main/video/20260208_184422.mp4)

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
| The GPU is not used | Check `docker run --rm --gpus all ubuntu nvidia-smi`. If this fails, set up the NVIDIA Container Toolkit first |
| Port 6930 is in use | Write `-p 127.0.0.1:8080:6930 -e SNAPLLM_CORS_ORIGINS=http://localhost:8080`, and open port 8080 |

## Security

SnapLLM runs as a user without special rights. Images since 1.19.0 have a list of their contents and a signed proof of where
they were built:

```bash
gh attestation verify oci://docker.io/maheshvaikri/snapllm:1.19.0 --repo maheshvaikri-code/snapllm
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
