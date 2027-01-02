<p align="center">
  <img src="logo_files/FULL_TRIMMED_transparent.png" alt="SnapLLM Logo" width="400"/>
</p>

<h1 align="center">One Secure Server for Local, Connected and Cloud Models</h1>

<p align="center">
  <strong>Preprint Paper Link (https://doi.org/10.32388/7MLDM5)</strong></br>
  <strong>🤩 Star this repository - It helps others discover SnapLLM 🤩</strong>
</p>


<video src="https://github.com/user-attachments/assets/4c06bcb8-cccd-478b-abbc-aa2d4c07db86" autoplay loop muted playsinline width="800"></video>


<p align="center">
  <a href="#features">Features</a> |
  <a href="#how-it-works">How It Works</a> |
  <a href="#performance">Performance</a> |
  <a href="#installation">Installation</a> |
  <a href="#quick-start">Quick Start</a> |
  <a href="#api-reference">API Reference</a> |
  <a href="#architecture">Architecture</a> |
  <a href="#demo-videos">Demo Videos</a> |
  <a href="#contributing">Contributing</a> |
  <a href="#sponsors">Sponsors</a>
</p>

<p align="center">
  <a href="https://github.com/maheshvaikri-code/snapllm/releases"><img src="https://img.shields.io/github/v/release/maheshvaikri-code/snapllm?label=release&amp;style=flat-square" alt="Release"/></a>
  <a href="https://github.com/maheshvaikri-code/snapllm/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/maheshvaikri-code/snapllm/ci.yml?branch=main&amp;label=CI&amp;style=flat-square" alt="CI"/></a>
  <a href="https://github.com/maheshvaikri-code/snapllm/actions/workflows/codeql.yml"><img src="https://img.shields.io/github/actions/workflow/status/maheshvaikri-code/snapllm/codeql.yml?branch=main&amp;label=CodeQL&amp;style=flat-square" alt="CodeQL"/></a>
  <a href="https://hub.docker.com/r/maheshvaikri/snapllm"><img src="https://img.shields.io/docker/pulls/maheshvaikri/snapllm?style=flat-square" alt="Docker pulls"/></a>
  <a href="https://github.com/maheshvaikri-code/snapllm/blob/main/LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue?style=flat-square" alt="License: MIT"/></a>
  <a href="https://github.com/maheshvaikri-code/snapllm"><img src="https://img.shields.io/github/stars/maheshvaikri-code/snapllm?style=flat-square" alt="Stars"/></a>
</p>

<p align="center">
  <a href="#nvidia-gpus"><img src="https://img.shields.io/badge/NVIDIA-CUDA_12-76B900?style=flat-square&amp;logo=nvidia&amp;logoColor=white" alt="NVIDIA: CUDA"/></a>
  <a href="#gpus-of-amd-and-intel"><img src="https://img.shields.io/badge/AMD-Vulkan_%7C_ROCm-ED1C24?style=flat-square&amp;logo=amd&amp;logoColor=white" alt="AMD: Vulkan or ROCm"/></a>
  <a href="#gpus-of-amd-and-intel"><img src="https://img.shields.io/badge/Intel-Vulkan-0071C5?style=flat-square&amp;logo=intel&amp;logoColor=white" alt="Intel: Vulkan"/></a>
  <a href="QUICKSTART.md#opening-it-on-a-mac"><img src="https://img.shields.io/badge/Apple_Silicon-Metal-555555?style=flat-square&amp;logo=apple&amp;logoColor=white" alt="Apple Silicon: Metal"/></a>
</p>

<p align="center">
  <a href="https://github.com/maheshvaikri-code/snapllm/releases"><img src="https://img.shields.io/badge/runs_on-Windows_%7C_Linux_%7C_macOS-informational?style=flat-square" alt="Windows, Linux and macOS"/></a>
  <a href="https://hub.docker.com/r/maheshvaikri/snapllm"><img src="https://img.shields.io/badge/Docker-amd64_%7C_arm64-2496ED?style=flat-square&amp;logo=docker&amp;logoColor=white" alt="Docker: amd64 and arm64"/></a>
  <a href="#api-reference"><img src="https://img.shields.io/badge/API-OpenAI_%7C_Anthropic-8A2BE2?style=flat-square" alt="API: OpenAI and Anthropic"/></a>
  <a href="https://github.com/maheshvaikri-code/snapllm/blob/main/DEVELOPER_GUIDE.md#tools-from-mcp-servers"><img src="https://img.shields.io/badge/tools-MCP-8A2BE2?style=flat-square" alt="Tools: MCP"/></a>
  <a href="https://github.com/ggml-org/llama.cpp"><img src="https://img.shields.io/badge/llama.cpp-b13666-orange?style=flat-square" alt="llama.cpp b13666"/></a>
</p>

<p align="center">
  <em>Developed by Mahesh Vaikri</em><br/>
  <a href="https://www.linkedin.com/company/aroora-ai-labs">
    <img src="logo_files/AROORA_315x88.png" alt="AroorA AI Lab" width="200"/>
</p>

---

## What is SnapLLM?

SnapLLM is one server for all your language models. It runs GGUF models on your own
computer, connects vLLM, SGLang, Ollama and cloud providers, and offers them all through
one API that works with OpenAI and Anthropic apps. Each person or app gets its own key,
with a role, limits and a usage report. Everything can be set up in the web UI.

```mermaid
flowchart LR
    apps["Apps and SDKs<br/>OpenAI, Anthropic, Claude Code"] -- "https, with your certificate" --> access
    agents["Programs that use tools (MCP)<br/>Claude Code, your agents"] --> access
    ui["Web UI"] --> access
    login["Company accounts<br/>Google, Entra, Okta, Keycloak"] -. "sign in" .-> ui
    prom["Prometheus"] --> access

    subgraph snap["SnapLLM"]
        batch["Batches<br/>large files, chats go first"] --> routes
        access --> batch
        access["Access<br/>keys, teams, roles, limits, budgets"] --> routes["Routes<br/>in order, overflow, share,<br/>cheapest, fastest, by percent"]
        access --> records["Usage, audit log, metrics"]
        routes --> guard["Guardrails<br/>mask or refuse secrets"]
        records --> alerts["Alerts<br/>limits, servers, errors, wrong keys"]
        access --> toolgate["Tools<br/>allowed one by one"]
        guard --> saved["Saved answers<br/>for the same request, if on"]
        saved --> engine["Local engine<br/>text, vision, images, speech"]
        saved --> connect["Connected servers"]
    end

    alerts -. "signed webhooks" .-> chatapps["Slack, Discord, Teams,<br/>your program"]
    records -. "audit log, if on" .-> siem["Splunk, Elasticsearch,<br/>Grafana Loki"]
    records -. "traces, if on" .-> tools["Jaeger, Grafana,<br/>OpenTelemetry"]
    toolgate --> mcp["MCP servers<br/>files, calendars, databases"]
    engine --> hw["Your GPU or CPU<br/>CUDA, Metal, Vulkan, ROCm"]
    connect --> net["Your network<br/>vLLM, SGLang, Ollama, SnapLLM"]
    connect -. "only if allowed" .-> cloud["Cloud providers<br/>OpenAI, OpenRouter, Mistral, Groq"]
```

Chats stay on your computer unless you connect another server. Cloud providers are off
until an admin allows them.

> **Coming from 1.18?** Most of the features below are new in 1.19.0. See the
> [changelog](CHANGELOG.md) and [what to know before upgrading](docs/UPGRADING.md).

---

## Features

### Running models

| Feature | What it does |
|---------|--------------|
| **For everybody** | The web UI works with the keyboard and names its controls for screen readers. Each page is checked against WCAG 2.2 AA automatically |
| **Easy first start** | One click downloads a model that fits your computer, another one loads it |
| **Models for your computer** | SnapLLM looks at your graphics card, memory and disk, and suggests models with the speed to expect. The same advice is next to each file from Hugging Face. [Details](DEVELOPER_GUIDE.md#models-for-this-computer) |
| **One command** | `snapllm --server -hf Qwen/Qwen3-4B-GGUF:Q4_K_M` starts SnapLLM with a model from Hugging Face. [Details](DEVELOPER_GUIDE.md#start-with-a-model) |
| **Model downloads** | Find models on Hugging Face in the web UI. They go on after a restart, and each file is checked. With a Hugging Face token, also models with conditions, such as Gemma and Llama. [Details](DEVELOPER_GUIDE.md#downloading-models) |
| **Ask your documents** | Add PDF, Word, web and text files in the web UI. Answers show the passages and pages they are based on. [Details](DEVELOPER_GUIDE.md#document-search) |
| **Several models loaded** | Each request names its model. Changing between loaded models does not reload them |
| **Several chats at once** | Chats with the same model are computed together, 4 by default |
| **Conversations stay in memory** | A follow-up reads only the new message. Several conversations per model, and also with Qwen3.5, LFM2 and Mamba |
| **Uses your hardware** | NVIDIA GPUs with CUDA, GPUs of AMD and Intel with Vulkan or ROCm (AMD on Linux), Apple Silicon with Metal, or the CPU. SnapLLM asks the GPU how much memory is free, and the Metrics page shows it. A chat model that does not fit runs partly on the CPU |
| **Long documents** | Read a document once, save it, and ask about it later, even after a restart |
| **Text, vision, images** | GGUF chat models, vision models, and Stable Diffusion |
| **Pictures in chats** | Paste or drop a picture into a chat and ask about it. [Details](DEVELOPER_GUIDE.md#pictures-in-chats) |
| **Speech** | Record something or choose a sound file, and a model writes it down, also as subtitles. Another one reads texts aloud. [Details](DEVELOPER_GUIDE.md#speech-api) |

### Working with apps

| Feature | What it does |
|---------|--------------|
| **Tools for models** | Connect MCP servers for files, calendars or databases. In Chat you allow each call; programs such as Claude Code use one address for all tools. [Details](DEVELOPER_GUIDE.md#tools-from-mcp-servers) |
| **Large files in the background** | Up to 50,000 requests in one file, answered while nobody chats, also after a restart. Works like the Batch API of OpenAI, with local models, connected servers and allowed providers. [Details](DEVELOPER_GUIDE.md#batches) |
| **OpenAI API** | `/v1/chat/completions` with streaming. Tool calls, `stop` and `max_completion_tokens` |
| **Responses API** | `/v1/responses`, the newer format of OpenAI, with streaming, reasoning, tools and JSON. [Details](DEVELOPER_GUIDE.md#responses-api) |
| **Suggestions for editors** | `/v1/completions` goes on with a text, or fills the gap at the cursor with a code model. [Details](DEVELOPER_GUIDE.md#completions-for-editors) |
| **Pictures for OpenAI apps** | `/v1/images/generations` creates pictures with your own image models. [Details](DEVELOPER_GUIDE.md#pictures-for-openai-apps) |
| **Questions about pictures** | Apps send pictures in the format of OpenAI or Anthropic, to a vision model here or on a connected server. [Details](DEVELOPER_GUIDE.md#pictures-in-chats) |
| **Speech for OpenAI apps** | `/v1/audio/transcriptions` and `/v1/audio/speech`, with models on this computer or on connected servers. [Details](DEVELOPER_GUIDE.md#speech-api) |
| **Guaranteed JSON** | With a JSON schema, a local model can only write answers that fit it. Required tool calls work the same way. [Details](DEVELOPER_GUIDE.md#json-answers) |
| **Document search** | Programs can fill and search collections too, or add one to a chat with `collection` |
| **Embeddings** | `/v1/embeddings` turns texts into vectors, so that a program can search documents by meaning. [Details](DEVELOPER_GUIDE.md#embeddings) |
| **Faster repeated text** | Changed code, quotes and JSON are written several words at a time, up to 4 times as fast in our test. [Details](DEVELOPER_GUIDE.md#writing-repeated-text-faster) |
| **Saved answers** | The same request again gets the same answer at once, without costs. Off at first, and separate for each API key. [Details](DEVELOPER_GUIDE.md#saved-answers) |
| **Ranking** | `/v1/rerank` sorts texts by how well they answer a question, in the format of Cohere and Jina. [Details](DEVELOPER_GUIDE.md#ranking) |
| **API description** | An [OpenAPI file](docs/openapi.json) for Postman, client generators and other tools. Tests compare it with the real replies |
| **Anthropic API** | `/v1/messages`, also for Claude Code. Separate blocks for tools and thinking when streaming |
| **Routes** | A name such as `fast` stands for a list of models. If one fails, the next one answers |
| **Cheapest or fastest** | A route picks the model with the lowest price, or the one with the quickest replies lately. SnapLLM measures them itself. [Details](DEVELOPER_GUIDE.md#model-routes) |
| **Trying a new model** | A route splits new conversations by percent, for example 90% to your current model and 10% to a new one. A conversation stays with its model. [Details](DEVELOPER_GUIDE.md#trying-a-new-model) |
| **Sharing load** | A route spreads chats over several servers and keeps each conversation where it is in memory |
| **Other servers** | Models of vLLM, SGLang, Ollama or another SnapLLM as `server/model` |
| **Cloud providers** | Paid models with prices, monthly budgets, and a permission for each key |

### Security and operation

| Feature | What it does |
|---------|--------------|
| **Control over tools** | Nothing is allowed at first. A tool whose description changes pauses until an admin has seen it. Permissions for each key and team, and an entry in the audit log for each call |
| **Teams** | Keys and people share limits, a list of models and one budget. Pause a whole team at once |
| **Guardrails** | Masks API keys, card numbers, email addresses or your own words before a model in the cloud gets a request, or refuses it. [Details](DEVELOPER_GUIDE.md#guardrails) |
| **Alerts** | Slack, Discord, Microsoft Teams or your own program hears when a budget is nearly used, a server stops answering, or wrong keys are tried |
| **API keys with roles** | User, viewer, operator or admin. Limits for models, requests, tokens and costs |
| **Keys that end** | An API key can expire, work only from your own network, and get a new secret while apps still use the old one. [Details](DEVELOPER_GUIDE.md#keys-that-end-and-where-they-work) |
| **Single sign-on** | People use their Google, Microsoft Entra, Okta or Keycloak account in the web UI. Groups can decide the role |
| **Access ends at once** | Okta, Microsoft Entra and others report who has left (SCIM). The person then loses all sessions and personal keys, and their batches wait. [Details](DEVELOPER_GUIDE.md#when-somebody-leaves-scim) |
| **Personal keys** | People who sign in make their own keys for editors and scripts. All keys of a person share the limits of that person, and stop when the person is blocked. [Details](DEVELOPER_GUIDE.md#personal-api-keys) |
| **Token economics** | The Dashboard shows the last 30 days: tokens, cloud costs with a forecast, the most expensive models and keys, and what your own models save compared with a price you enter |
| **Usage report** | Requests, tokens and costs per day, key and model, also as CSV. Chat texts are not stored |
| **Audit log** | Who changed what, and attempts with wrong keys. Search it, export it as CSV, and check whether somebody changed the log itself. [Details](DEVELOPER_GUIDE.md#audit-log) |
| **Copies of the audit log** | Each new entry goes to Splunk, Elasticsearch, Grafana Loki, OpenTelemetry or your own program. While that is away, entries wait, also over a restart. [Details](DEVELOPER_GUIDE.md#copies-in-another-place) |
| **Monitoring** | Metrics for Prometheus, with [alerts to start from](docs/monitoring) |
| **Traces** | Jaeger, Grafana and other tools with OpenTelemetry show how long each request took and which models were tried, without prompts and replies. [Details](DEVELOPER_GUIDE.md#traces) |
| **HTTPS without a proxy** | Give SnapLLM a certificate, and chats and keys are encrypted on the network. Renewed certificates are used without a restart, and an alert comes before one expires. [Details](DEVELOPER_GUIDE.md#https) |
| **Encryption of stored data** | Documents, contexts and the keys of other servers are stored encrypted. Backups are encrypted with a passphrase |
| **Safe upgrades** | Copies your settings before a new version uses them. [You can go back](docs/UPGRADING.md) |
| **Reliable start and stop** | One server for each port: a second one stops at once and says why. Stopping the background server never ends another program, also after a crash |
| **Verifiable downloads** | Checksums, a list of all parts, and a signed proof of origin with each release |
| **Careful defaults** | Listens only on your own computer. An API key is required in a network |
| **Fair limits** | One key, a slow program or a slow server cannot block everybody else. [Details](DEVELOPER_GUIDE.md#limits-for-requests) |

### Supported Models

- **Text:** Llama, Mistral, Mixtral, Qwen, Gemma, Phi, DeepSeek and other GGUF models that
  the bundled llama.cpp can load
- **Vision:** Gemma 3, Qwen-VL and LLaVA, each with its mmproj file
- **Images:** Stable Diffusion 1.5, SDXL, SD3 and FLUX, through stable-diffusion.cpp
- **Speech to text:** Qwen3-ASR, with its mmproj file
- **Text to speech:** Soprano (English) and Qwen3-TTS (ten languages), each with its mmproj file

### Good to Know

- `https://`, both to other servers and login providers and for SnapLLM itself, works in the downloads and the Docker images.
  [Your own build](DEVELOPER_GUIDE.md#https-in-your-own-build) needs OpenSSL 3.
- SnapLLM does not split one model over several computers. vLLM and SGLang can do that;
  connect them as a server.
- Connected servers answer chats, also with pictures, compute embeddings, rank texts, and handle speech. Creating
  pictures, the prompt list on the Batch page (not its large files) and contexts use local models.
- Pictures in chats were tested with SmolVLM on a Mac and with simulated servers, not yet on NVIDIA GPUs. A local
  vision model answers one chat at a time and reads the whole chat again for each message. Guardrails cannot check
  what a picture shows.
- Speech was tested on a Mac and with simulated servers, not yet on NVIDIA GPUs. Cloud providers are not used for
  it, because SnapLLM could not count their costs. Guardrails cannot check what is said in a recording.
- Batches were tested with a local model, simulated servers and the OpenAI SDK for Python, not yet with a paid provider.
  They run on your own computer and get no discount from a provider. They are not part of a backup.
- Tools were tested with the official MCP reference server and client, not yet with Claude Code. Tool servers must
  use HTTP; signing in to them with OAuth is not supported. SnapLLM cannot check what a tool really does.
- Connecting servers was tested with other SnapLLM servers and simulated ones, not yet with
  vLLM, SGLang, Ollama or a paid cloud account.
- Single sign-on was tested with an OpenID Connect server on the same computer, not yet by
  signing in with a Google, Microsoft Entra, Okta or Keycloak account. The desktop app does not support it.
- SCIM was tested with the requests that Okta and Microsoft Entra describe, not yet with a real account there.
- Costs are calculated from the prices you enter. The provider's bill decides.

---

## How It Works

### A chat through a route

The app only knows the name `fast`. If the first server fails before it has written
anything, the next model answers, and the app does not notice.

```mermaid
sequenceDiagram
    participant App
    participant Snap as SnapLLM
    participant A as gpu-box (vLLM)
    participant B as Local model

    App->>Snap: Chat with model "fast"
    Snap->>Snap: Check key (its end, address and role), and limits of key and team
    Snap->>Snap: Order the models of the route
    Snap->>A: Chat
    A--xSnap: Not reachable
    Snap->>B: Chat
    B-->>Snap: Tokens
    Snap-->>App: Streamed reply
    Snap->>Snap: Count usage for the key
```

In a route with the mode `share`, the server that already has the conversation in memory
comes first, unless it is full. Otherwise it is the least busy one. A server that fails
three times in a row is used last for a while.

### Keeping secrets away from the cloud

```mermaid
sequenceDiagram
    participant App
    participant Snap as SnapLLM
    participant Cloud as Model in the cloud
    participant Local as Local model

    App->>Snap: "Write to ann@example.com"
    Snap->>Snap: Look for secrets and personal data
    alt The rule says mask
        Snap->>Cloud: "Write to [email address 1 removed]"
        Cloud-->>App: Answer
    else The rule says refuse, and the route has a local model
        Snap->>Local: "Write to ann@example.com"
        Local-->>App: Answer
    else The rule says refuse
        Snap-->>App: Error that names the kind of data, but not the value
    end
```

An admin turns on the rules on the page **Guardrails**. They help against mistakes, but cannot find
everything: see [what they do not find](DEVELOPER_GUIDE.md#guardrails).

### A tool in a chat

```mermaid
sequenceDiagram
    actor You
    participant UI as Chat page
    participant Snap as SnapLLM
    participant Model
    participant Tools as MCP server

    You->>UI: "What is on my list?"
    UI->>Snap: Chat with the allowed tools
    Snap->>Model: Chat
    Model-->>UI: Wants to read list.txt
    UI->>You: Shows the tool and what is sent
    You->>UI: Allow once
    UI->>Snap: Use the tool
    Snap->>Snap: Check key, team, limits and guardrails,<br/>and whether the tool has changed
    Snap->>Tools: Call
    Tools-->>UI: Result
    UI->>Snap: Chat with the result
    Model-->>You: "Milk and eggs"
```

An admin connects tools on the page **Tools**.

### A large file in the background

```mermaid
sequenceDiagram
    actor You
    participant Snap as SnapLLM
    participant Disk as Encrypted files
    participant Model

    You->>Snap: File with 1,000 questions
    Snap->>Disk: Save the requests
    Snap-->>You: Started. You can close the page
    loop Each question, while no chat waits for a model
        Snap->>Snap: Check key, team, limits, budgets and guardrails
        Snap->>Model: Question
        Model-->>Snap: Answer
        Snap->>Disk: Save the answer at once
    end
    You->>Snap: Download the table
```

If a limit is reached or a model is not loaded, the file waits and says why. After a restart it goes on
where it was.

### A suggestion in an editor

```mermaid
sequenceDiagram
    participant Editor
    participant Snap as SnapLLM
    participant Model as Code model

    Editor->>Snap: Code before and after the cursor
    Snap->>Snap: Check key, limits and guardrails
    Snap->>Model: Both, with the marks of the model for a gap
    Model-->>Editor: What belongs at the cursor
    Editor->>Snap: One letter more
    Note over Snap,Model: The code before the cursor is still in memory
    Model-->>Editor: Next suggestion
```

### The same request again

```mermaid
sequenceDiagram
    participant App
    participant Snap as SnapLLM
    participant Model as Local model or cloud

    App->>Snap: Request
    Snap->>Snap: Check key, limits and guardrails
    Snap->>Model: Request
    Model-->>App: Answer
    Snap->>Snap: Keep the answer in memory
    App->>Snap: The same request, with the same key
    Snap->>Snap: Check key, limits and guardrails
    Snap-->>App: Saved answer, without a model
```

An admin turns this on in **Settings**. An app that wants a new answer sends `Cache-Control: no-cache`.

### Several chats with one model

```mermaid
sequenceDiagram
    participant A as Anna's app
    participant B as Ben's app
    participant Snap as SnapLLM
    participant GPU as Model on the GPU

    A->>Snap: Chat 1
    Snap->>GPU: Read prompt 1
    B->>Snap: Chat 2
    loop Each step
        Snap->>GPU: Next token of chat 1 and part of prompt 2
        GPU-->>Snap: Token
        Snap-->>A: Token
    end
    loop Each step, both together
        Snap->>GPU: Next token of chats 1 and 2
        GPU-->>Snap: Two tokens
        Snap-->>A: Token
        Snap-->>B: Token
    end
    Note over Snap,GPU: Both conversations stay in memory for follow-ups
```

A conversation is reused only by the API key that started it.

### An answer in a fixed format

```mermaid
sequenceDiagram
    participant App
    participant Snap as SnapLLM
    participant Model as Local model

    App->>Snap: Chat with a JSON schema
    alt The schema has a rule that cannot be guaranteed
        Snap-->>App: Refused, with the reason
    else
        Snap->>Snap: Turn the schema into a grammar
        loop Until the JSON is complete
            Model-->>Snap: Likely next words
            Snap->>Snap: Keep only those that fit
        end
        Snap-->>App: JSON that matches the schema
    end
```

This guarantees the form, not that the content is right.

### Asking your documents

```mermaid
sequenceDiagram
    actor You
    participant UI as Web UI
    participant Snap as SnapLLM
    participant Embed as Embedding model
    participant Chat as Chat model

    You->>UI: Add a PDF
    UI->>UI: Read its text in the browser
    UI->>Snap: Text with page numbers
    Snap->>Snap: Cut into passages
    Snap->>Embed: Passages
    Embed-->>Snap: One vector for each
    Note over Snap: Saves both in private files
    You->>UI: Ask a question
    UI->>Snap: Chat with this collection
    Snap->>Embed: The question
    Embed-->>Snap: Its vector
    Snap->>Snap: Find passages by meaning and by words
    Snap->>Chat: The best passages and the question
    Chat-->>UI: Answer that names its passages
    Snap-->>UI: The passages, to check the answer
```

A collection belongs to the person who created it, who can share it with everybody on the server.
Nothing leaves your computer unless you choose a model on another server.

### Searching documents with your own program

Here, the program keeps the vectors; SnapLLM computes them and writes the answer.

```mermaid
sequenceDiagram
    participant App
    participant Snap as SnapLLM
    participant Embed as Embedding model
    participant Chat as Chat model

    App->>Snap: /v1/embeddings with parts of the documents
    Snap->>Embed: Many short texts in one step
    Embed-->>App: One vector for each part
    Note over App: Saves them once
    App->>Snap: /v1/embeddings with a question
    Snap->>Embed: The question
    Embed-->>App: Its vector
    App->>App: Find the parts with the closest vectors
    App->>Snap: Chat with these parts and the question
    Snap->>Chat: Messages
    Chat-->>App: Answer
```

Both models can stay loaded. Vectors of different models cannot be compared, so a route is refused
here if its models differ.

### Writing down a recording

```mermaid
sequenceDiagram
    participant App
    participant Snap as SnapLLM
    participant Ears as Speech model

    App->>Snap: /v1/audio/transcriptions with a sound file
    Snap->>Snap: Check key, limits, length and format
    Snap->>Snap: Cut it at pauses, leave out silence
    loop Each piece of up to 30 seconds
        Snap->>Ears: Sound
        Ears-->>Snap: Text
        Snap-->>App: Text so far, if streaming
    end
    Snap-->>App: Whole text, or subtitles with times
```

The recording is only held in memory. If a connected server has the speech model, it gets the whole file.

### A chat with a cloud provider

```mermaid
sequenceDiagram
    participant App
    participant Snap as SnapLLM
    participant Cloud as Cloud provider

    App->>Snap: Chat with "openrouter/some-model"
    alt Cloud is off, or the key has no permission
        Snap-->>App: Refused, nothing is sent
    else Highest likely cost is over a budget
        Snap-->>App: 429, or the next model of the route answers
    else Allowed
        Snap->>Snap: Set the highest likely cost aside
        Snap->>Cloud: Messages, without names of keys or computers
        Cloud-->>Snap: Reply and token counts
        Snap-->>App: Reply
        Snap->>Snap: Record the calculated cost
    end
```

The header `X-SnapLLM-Local-Only: 1` keeps a single request away from cloud providers.

### A renewed certificate

```mermaid
sequenceDiagram
    participant Tool as certbot or another program
    participant Files as Certificate and key
    participant Snap as SnapLLM
    participant App

    loop Every 5 seconds
        Snap->>Files: Have they changed?
    end
    Tool->>Files: Write the new ones
    Snap->>Files: Read and check them
    alt They fit together
        App->>Snap: New connection
        Snap-->>App: The new certificate
        Note over App,Snap: Running replies go on undisturbed
    else They do not
        Snap->>Snap: Keep the earlier certificate, and show the problem in Settings
    end
```

### Signing in with a company account

```mermaid
sequenceDiagram
    participant Ana as Ana's browser
    participant Snap as SnapLLM
    participant Login as Company login

    Ana->>Snap: Sign in
    Snap-->>Ana: Go to the company login
    Ana->>Login: Email, password, second factor
    Login-->>Ana: Back to SnapLLM, with a code
    Ana->>Snap: Code
    Snap->>Login: Code and client secret
    Login-->>Snap: Name, email, groups
    alt Not allowed, or blocked
        Snap-->>Ana: Refused
    else Allowed
        Snap->>Snap: Choose the role, write to the audit log
        Snap-->>Ana: Session for 8 hours
    end
```

SnapLLM never sees the password. Set it up on the **Single Sign-On** page; the
[Developer Guide](DEVELOPER_GUIDE.md#single-sign-on) explains it for each provider.

If an admin allows it, Ana can also make [personal keys](DEVELOPER_GUIDE.md#personal-api-keys) for her editor and scripts:

```mermaid
sequenceDiagram
    participant Ana as Ana's browser
    participant App as Ana's editor
    participant Snap as SnapLLM

    Ana->>Snap: Make a key for my editor
    Snap-->>Ana: Key, shown once
    Ana->>App: Key
    App->>Snap: Chat, with the key
    alt Ana has left, is blocked, or has not signed in for 30 days
        Snap-->>App: Refused, with the reason
    else
        Snap->>Snap: Count it for Ana, with her limits
        Snap-->>App: Reply
    end
```

### Who may do what

| Role | Use models | See usage, metrics and audit log | Load models, change routes | Settings, keys, servers, tools, backups |
|------|:---:|:---:|:---:|:---:|
| **User** | Yes | Own usage | No | No |
| **Viewer** | No | Yes | No | No |
| **Operator** | Yes | Yes | Yes | No |
| **Admin** | Yes | Yes | Yes | Yes |

Requests that SnapLLM does not know are for admins only. More in the
[Developer Guide](DEVELOPER_GUIDE.md#roles) and the [security policy](SECURITY.md).

---

## Performance

Measured on 26 December 2026 on an Apple M6 with 16 GB of memory, with the `main` branch,
Metal, and default settings. Values are medians of 3 runs, or of 9 for the small model.

| | Qwen3-8B (Q4_K_M) | SmolVLM-500M (Q8_0) |
|---|---:|---:|
| First word, short prompt | 132 ms | 6 ms |
| First word, new prompt of about 2,060 tokens | 2,687 ms | 199 ms |
| First word, next message in that conversation | 171 ms | 20 ms |
| Writing, 1 chat | 24 tokens/s | 236 tokens/s |
| Writing, 2 chats at once, in total | 48 tokens/s | not measured |
| Writing, 4 chats at once, in total | 80 tokens/s | not measured |
| Loading the model | 11 to 16 s | 0.9 s |

- **Changing models:** with both models loaded, selecting the other one took 0.3 ms, and
  Qwen3-8B wrote its first word after 142 ms, close to the 132 ms without a change.
- **Connected servers:** a chat passed on to a second SnapLLM on the same computer started
  0.3 ms later than a direct one. Your network adds its own delay.
- **Embeddings** (27 December, two runs, parts of about 155 tokens): nomic-embed-text v1.5 (Q8_0) made
  about 190 per second and answered a short question in 3 ms. Qwen3-Embedding 0.6B (Q8_0) made about
  60 per second and took 13 ms.
- **Documents** (27 December): 10 files with 343 KB of text became searchable in 3.2 s with
  nomic-embed-text v1.5 (Q8_0), and in 9.5 s with Qwen3-Embedding 0.6B (Q8_0). A search took 4 ms
  and 16 ms. In a test with 24 questions about our own guides, the right passage was among the
  five that a chat gets for 21 and 20 of them.
- **Repeated text** (27 December, one run): changing a name in 3.5 KB of code, SnapLLM wrote 174
  instead of 39 tokens/s with Qwen3-4B (Q4_K_M), because it guesses text that the chat already has
  and lets the model check it. A quote was 2.6 times as fast, JSON 1.4 times, and a story about the
  same. With three other chats at once, those became at most 4% slower. Qwen3.5 2B (Q4_K_M) wrote the
  code with 262 instead of 80 tokens/s; there, the three other chats became 11% slower.
- **Follow-ups with Qwen3.5** (27 December, one run): in a chat with 6,700 tokens, the first word of a
  follow-up came after 38 ms with Qwen3.5 2B (Q4_K_M). Reading the whole chat takes 2.1 s, which
  was needed for every message before.
- **Ranking** (27 December): sorting 10 passages of our guides took 0.25 s with
  bge-reranker-v2-m3 (Q8_0) and 0.33 s with Qwen3-Reranker 0.6B (Q8_0).
- **Saved contexts** (28 December, middle of 5 runs): a document with 6,600 tokens and Qwen3 0.6B (Q8_0)
  takes 384 MB. Loading it from the disk takes 0.21 s, including decryption, instead of about 2 s for
  reading it again. Version 1.18.1 without encryption needed 0.20 s.
- **Speech** (29 December, after the first request): Qwen3-ASR 0.6B (Q8_0) wrote down a recording of 5 minutes in 9.5 s
  and one of 6.5 s in 0.2 to 0.3 s. Soprano 1.1 (F32) made 8.3 s of speech in 0.5 s, and Qwen3-TTS 1.7B (Q4_K_M)
  9.1 s in 4.2 s.
- **Questions about pictures** (29 December, middle of 5 runs): with SmolVLM 500M (Q8_0), the first word came after
  0.10 s for a picture of 640 × 420 pixels, and after 0.33 s for one of 1536 × 1024. Larger vision models take longer.
- **Batches** (29 December, one run): 40 questions with answers of 60 tokens and Qwen3 0.6B (Q8_0) took 15.6 s one
  after another (154 tokens/s), 8.7 s with two at once, which is the default (275 tokens/s), and 5.4 s with four
  (441 tokens/s; one place stays free for chats). A short chat took 0.15 to 0.23 s while a batch ran with two at once, instead of 0.13 s.
- **Tools** (29 December, middle of 100 calls): using a tool that returns its text took 1.1 ms with the official MCP
  reference server on the same computer, for both together.
- **Guardrails** (28 December, middle of 5 runs): checking 32 KB of text with all rules and 20 own words
  took 0.7 ms.
- **Saved answers** (28 December, middle of 5 questions and 100 repeats): a question with 3,200 tokens and an
  answer of 200 tokens took 2.2 s with Qwen3 0.6B (Q8_0). The saved answer came after 0.2 ms.
- **Suggestions for editors** (28 December, one run): with 1,000 tokens of code around the cursor and
  Qwen2.5-Coder 0.5B (Q8_0), the first suggestion of up to 16 tokens took 155 ms. After each further letter
  it took 79 ms, because the code before the cursor stays in memory.
- **Pictures** (28 December, one run): Stable Diffusion 1.5 (Q4_0) made a picture of 512 × 512 pixels with 20 steps
  in 14.9 s.
- **Traces** (28 December, middle of 5 rounds of 400 short requests to a simulated server): a request took 0.27 ms with traces
  and 0.26 ms without.
- **Not measured yet:** NVIDIA GPUs, vLLM and SGLang.

Your results depend on the model, hardware and settings. Measure a running server with
loaded models:

```bash
SNAPLLM_API_KEY=... python3 scripts/benchmark.py --model qwen3-8b
```

Each pull request is compared with `main` on the same computer, with a small real model. If
something got clearly slower or needs more memory, the check shows a warning. To compare two
programs yourself: `python3 scripts/compare_speed.py old/snapllm new/snapllm model.gguf`.

---

## Installation

### Prerequisites

- **Windows**: Visual Studio 2022 with C++ workload
- **Linux**: GCC 11+ or Clang 14+
- **macOS**: Xcode command line tools, on Apple Silicon
- **CUDA**: 12.x (for NVIDIA GPUs)
- **Vulkan**: headers 1.4.357 or later, a loader with Vulkan 1.2, and Python 3 (for GPUs of AMD and Intel)
- **ROCm**: 6.3 or later, on Linux (for GPUs of AMD, instead of Vulkan)
- **CMake**: 3.18+
- **Node.js**: 20.19+ (for the web UI)

### Build from Source

#### Windows (GPU)

```bash
# Clone the repository
git clone https://github.com/maheshvaikri-code/snapllm.git
cd snapllm

# Build with CUDA support
build_gpu.bat
```

#### Windows (CPU only)

```bash
build_cpu.bat
```

#### Linux (GPU)

```bash
chmod +x build.sh
./build.sh gpu    # or: ./build.sh cpu
```

#### macOS (Apple Silicon, uses the GPU)

```bash
cmake -S . -B build_cpu -DSNAPLLM_CUDA=OFF -DSNAPLLM_AVX2=OFF -DSNAPLLM_OPENMP=OFF
cmake --build build_cpu -j 6
```

#### Web UI

The downloads and the Docker images include the web UI. If you build from source, build it
too, and name its folder when you start the server:

```bash
npm --prefix desktop-app ci
npm --prefix desktop-app run build
build_gpu/bin/snapllm --server --ui-dir desktop-app/dist
```

### Verify Installation

```bash
# Check the build (build_cpu instead of build_gpu for CPU and macOS builds)
build_gpu/bin/snapllm --help

# Start the server
build_gpu/bin/snapllm --server --port 6930
```

---

## How to Start the Server

### Windows (recommended)

```bat
Start_Server.bat
```

This launcher auto-detects the newest build and starts the server on `127.0.0.1:6930`.
If the desktop app is built, it will launch the UI; otherwise it opens the browser.

### Windows (manual)

```bat
build_gpu\bin\snapllm.exe --server --host 127.0.0.1 --port 6930
```

### Start with a model preloaded

```bat
build_gpu\bin\snapllm.exe --server --host 127.0.0.1 --port 6930 --load-model mymodel D:\Models\mymodel.gguf
```

### Linux/macOS

```bash
chmod +x start_server.sh
./start_server.sh
```

On Apple Silicon, chat models and SD 1.x/SDXL image models run on the GPU through
Metal. SnapLLM checks how much GPU memory is free and keeps part of a chat model
on the CPU if it does not fit.

**On a Mac, use the download from
[Releases](https://github.com/maheshvaikri-code/snapllm/releases) or build from
source, not Docker.** Docker on macOS cannot use the Apple GPU, so models run on
the CPU only and are much slower. The download needs an Apple Silicon Mac with
macOS 14 or later (before 1.18.0: macOS 26). It is not signed by Apple; see
[Opening it on a Mac](QUICKSTART.md#opening-it-on-a-mac).

### NVIDIA GPUs

Use the `cuda` downloads for Windows and Linux, or [Docker](#docker). At the first start, SnapLLM offers to load
the files of the NVIDIA CUDA Toolkit that it needs, directly from NVIDIA (430 to 525 MB), and checks them. You only need the graphics
driver: 528.33 or later on Windows, 525.60 on Linux.

These downloads and the Docker image contain fast code for all generations since Pascal (GTX 10). Up to 1.18.1, the Docker image had only code for
the Maxwell generation of 2014, which newer GPUs also run, but slower. **Not measured yet on an NVIDIA GPU**, and GitHub, where they are built, has none. Reports are welcome.

### GPUs of AMD and Intel

The `vulkan` downloads for Windows and Linux use GPUs of AMD and Intel, and NVIDIA GPUs without CUDA, through
[Vulkan](https://www.vulkan.org). Graphics cards and the graphics of processors both work. SnapLLM asks the GPU how much memory
is free, and keeps part of a chat, vision or speech model on the CPU if it does not fit. SD 1.x and SDXL image models use the GPU
if all of the model fits; others run on the CPU.

- **Needed:** a graphics driver with Vulkan 1.2 or later. Windows drivers include it. On Ubuntu, install `mesa-vulkan-drivers`.
  Without Vulkan on the computer the program does not start; use the `cpu` download then.
- **Several GPUs:** SnapLLM uses graphics cards before the graphics of the processor. `GGML_VK_VISIBLE_DEVICES` chooses one, with its
  number in `vulkaninfo --summary`. With a number that does not exist, everything runs on the CPU.
- The first answer after a start takes about two seconds longer, because the GPU programs are made then.
- **Tested so far** on an Apple GPU through MoltenVK, and on GitHub with a driver that calculates on the CPU. SDXL has not been tried yet. Reports from AMD and Intel GPUs are welcome.

Measured on 30 December 2026 on an Apple M6 (16 GB) through MoltenVK: Qwen3-1.7B (Q8_0) answered a short question with 50 tokens/s,
compared with 63 with Metal, including the time to read the question. A 512x512 picture with SD 1.5 (Q4_0) and 12 steps took 7.4 s.
On a Mac, Metal is the better choice.

To build it, see [Build with Vulkan](DEVELOPER_GUIDE.md#build-with-vulkan).

### ROCm for GPUs of AMD

On Linux, SnapLLM can use ROCm instead of Vulkan. **Start with Vulkan:** it needs only the graphics driver and works on more GPUs. ROCm is for
computers that already use it, or to compare both. There is no download with ROCm; build it yourself or use Docker:

```bash
export SNAPLLM_RENDER_GROUP=$(getent group render | cut -d: -f3)
docker compose -f docker-compose.yml -f docker-compose.rocm.yml up --build
```

**Not yet run on a real GPU of AMD.** Reports are welcome. More in [Build with ROCm](DEVELOPER_GUIDE.md#build-with-rocm).

### Verify a download

Since 1.19.0, each release has a file `SHA256SUMS`, a list of
everything inside (`snapllm-<version>-sbom.cdx.json`, in the CycloneDX format), and a signed
statement that GitHub built the files from this repository. Check it with the
[GitHub CLI](https://cli.github.com):

```bash
gh attestation verify snapllm-<version>-linux-x64-cpu.tar.gz --repo maheshvaikri-code/snapllm
gh attestation verify oci://docker.io/maheshvaikri/snapllm:<version> --repo maheshvaikri-code/snapllm
```

This proves where a file comes from, not that it has no faults. It does not replace a
signature by Apple or Microsoft, so macOS and Windows may still show a warning.

### Docker

The Compose service binds inside its container on `0.0.0.0`, publishes only to
host loopback, and requires a runtime API key:

```bash
mkdir -p workspace models
export SNAPLLM_API_KEY='replace-with-a-random-value-at-least-32-characters'
docker compose up --build
```

Enter this key in the web UI at `http://localhost:6930`. Without `SNAPLLM_API_KEY`, SnapLLM
generates a key, and the web UI on your own computer gets it by itself. The log does not show it:

```bash
docker compose exec snapllm cat /app/.config/snapllm/api_key   # Shows the generated key, for programs that need it
```

This builds the CPU image and mounts `./models`. To use another folder, set
`SNAPLLM_HOST_MODELS_PATH` (for example `D:/Models`) before starting. For an
NVIDIA GPU, add the CUDA profile explicitly:

```bash
docker compose -f docker-compose.yml -f docker-compose.cuda.yml up --build
```

Settings and documents are in `./config` and `./workspace`. On Linux, Compose makes the user of the container (number 999) their owner,
so you need `sudo` to change them yourself. Your models folder is never changed.

### Docker Hub image

To run SnapLLM without its source code, use the image from [Docker Hub](https://hub.docker.com/r/maheshvaikri/snapllm):

```bash
docker run -d --name snapllm --restart unless-stopped \
  -p 127.0.0.1:6930:6930 \
  -v snapllm-models:/models \
  -v snapllm-data:/workspace \
  -v snapllm-config:/app/.config/snapllm \
  maheshvaikri/snapllm:1.20.0
docker exec snapllm cat /app/.config/snapllm/api_key   # The key for the web UI
```

Open `http://localhost:6930` and enter the key under Server Settings. **[All steps for Docker users](docker/README.md)** are on one page:
NVIDIA GPUs, Compose, your own models, updates and solutions for problems.

| Image | For |
|---|---|
| `maheshvaikri/snapllm:<version>` | CPU, for Intel/AMD (`amd64`) and ARM (`arm64`). ARM needs ARMv8.2 with dot product support, such as Apple Silicon, AWS Graviton2 or later, or Raspberry Pi 5 |
| `maheshvaikri/snapllm:<version>-cuda` | NVIDIA GPUs with CUDA 12.6, `amd64` only. Needs the NVIDIA Container Toolkit and `--gpus all` |

To open the web UI under another address than `http://localhost:6930`, set `SNAPLLM_CORS_ORIGINS` to that address, for example
`https://ai.example.com`.

The container runs as an unprivileged user with a read-only root filesystem,
dropped Linux capabilities, a read-only model mount, and a writable workspace
mount. Changing the host port mapping to a public interface is a deployment
decision: keep the API key enabled, encrypt connections with [a certificate](DEVELOPER_GUIDE.md#https)
or a reverse proxy, and limit who can connect with a firewall.

### Optional launch overrides (scripts)

- `SNAPLLM_SERVER_EXE`: Full path to the SnapLLM binary
- `SNAPLLM_HOST`: Host bind address (default `127.0.0.1`)
- `SNAPLLM_PORT`: Server port (default `6930`)
- `SNAPLLM_WORKSPACE_ROOT`: Workspace root directory
- `SNAPLLM_API_KEY`: Runtime-only API key; required when binding beyond loopback
- `SNAPLLM_CORS_ORIGINS`: Comma-separated exact browser origins to allow
- `SNAPLLM_TRUSTED_PROXIES`: Comma-separated addresses of your reverse proxies, whose `X-Forwarded-For` is believed
- `SNAPLLM_MODEL_DOWNLOADS`: `off` turns downloads of models off
- `SNAPLLM_TLS_CERT` and `SNAPLLM_TLS_KEY`: Files with a certificate and its private key, to answer `https://`

---

## Quick Start

The easiest way is the web UI at `http://localhost:6930`. Without a model, the Dashboard shows
what to do:

```mermaid
sequenceDiagram
    participant You
    participant UI as Web UI
    participant Server as SnapLLM
    participant Hub as Hugging Face
    participant Folder as Models folder

    You->>UI: Open the Dashboard
    UI->>Server: Which models are there?
    Server->>Folder: Look for model files
    Server-->>UI: None
    UI->>Server: Which ones can this computer run?
    Server->>Server: Look at graphics card, memory, its speed, and disk
    Server-->>UI: The best one, a faster one, a better but slower one
    UI-->>You: Suggestions with size and speed
    You->>UI: Download
    UI->>Server: This file, please
    Server->>Hub: Size, version and checksum?
    Hub-->>Server: File, also in several tries
    Server->>Folder: Save it if the checksum is right
    Server-->>UI: Complete
    You->>UI: Load and chat
    UI->>Server: Load the model
    UI-->>You: Ready to chat
```

Downloads can be [turned off](DEVELOPER_GUIDE.md#downloading-models). The Dashboard then shows links and the folder for the file.
The same steps with the API:

### 1. Start the Server

```bash
# Start with a model pre-loaded
./snapllm --server --port 6930 --load-model mymodel /path/to/model.gguf

# Or start empty and load models via API
./snapllm --server --port 6930
```

### 2. Load Models via API

```bash
# Load first model
curl -X POST http://localhost:6930/api/v1/models/load \
  -H "Content-Type: application/json" \
  -d '{
    "model_id": "llama3",
    "file_path": "/models/llama-3-8b-instruct.Q5_K_M.gguf"
  }'

# Load second model
curl -X POST http://localhost:6930/api/v1/models/load \
  -H "Content-Type: application/json" \
  -d '{
    "model_id": "gemma",
    "file_path": "/models/gemma-2-9b-it.Q5_K_M.gguf"
  }'
```

### 3. Chat

Name the model in each request:

```bash
# OpenAI-compatible chat endpoint
curl -X POST http://localhost:6930/v1/chat/completions \
  -H "Content-Type: application/json" \
  -d '{
    "model": "gemma",
    "messages": [
      {"role": "user", "content": "Explain quantum computing in simple terms"}
    ],
    "max_tokens": 256
  }'
```

### 4. Use the Web UI

Open `http://localhost:6930` in a browser. The web UI covers everything in this section.
`http://localhost:6930/health` tells whether the server runs.

---

## API Reference

### Base URL

```
http://localhost:6930
```

The default loopback listener can be used without an API key. For any
non-loopback bind, set `SNAPLLM_API_KEY` to 32–4096 visible ASCII characters
before starting the process, and use [a certificate](DEVELOPER_GUIDE.md#https) or a reverse proxy. Send that value as either
`Authorization: Bearer <key>` or `X-API-Key: <key>`. The key is read from the
environment only and is not persisted or returned by the API.

All requests are checked against the configured Host. Browser requests also
use an exact Origin allowlist; add trusted origins with repeatable
`--cors-origin` options or `SNAPLLM_CORS_ORIGINS`. Wildcards and reflected
origins are not accepted. Model and workspace paths are canonicalized and must
remain inside their configured roots.

The key above is the admin key. Give people and apps their own keys on the
**API Keys** page, with optional limits. See
[Named API Keys and Usage](DEVELOPER_GUIDE.md#named-api-keys-and-usage).

### Endpoints Overview

[docs/openapi.json](docs/openapi.json) describes every endpoint with its fields, limits, errors
and the roles that may use it. A running server returns it at `/api/v1/openapi.json`, without
a key, so tools such as Postman can import it from there. To generate a typed client:

```bash
npx openapi-typescript http://localhost:6930/api/v1/openapi.json -o snapllm.ts
```

#### Health & Status

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET | `/` | API information |
| GET | `/health` | Server health check |
| GET | `/v1/models` | List models (OpenAI format) |
| GET | `/api/v1/models` | List models (extended info) |

#### Model Management

| Method | Endpoint | Description |
|--------|----------|-------------|
| POST | `/api/v1/models/load` | Load a model |
| POST | `/api/v1/models/switch` | Select an already-loaded model |
| POST | `/api/v1/models/unload` | Unload a model |
| DELETE | `/api/v1/models/{id}` | Unload a model; its file stays |
| POST | `/api/v1/models/scan` | Scan folder for models |
| GET, POST | `/api/v1/model-downloads` | [Downloads of models](DEVELOPER_GUIDE.md#downloading-models), or start one; `/search` and `/files` find them |
| DELETE | `/api/v1/model-downloads/{id}` | Cancel a download |
| POST, DELETE | `/api/v1/model-downloads/token` | A Hugging Face token for [models with conditions](DEVELOPER_GUIDE.md#models-with-conditions) |

#### Routes

A route is a name such as `fast` that apps can use in place of a model. If its first
model is not loaded or fails, the next one answers. A route can also share chats
between several servers, choose the cheapest or fastest model, or split conversations by percent. Set them up on the **Routes** page;
see [Model Routes](DEVELOPER_GUIDE.md#model-routes).

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET, POST | `/api/v1/routes` | List routes, or create or change one |
| DELETE | `/api/v1/routes/{name}` | Delete a route |

#### Other Servers

Connect vLLM, SGLang, Ollama or another SnapLLM on the **Servers** page. Their models
can be used in chats and routes as `server/model`, with the same API keys, limits and
usage counts; see [Other Servers](DEVELOPER_GUIDE.md#other-servers).

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET, POST | `/api/v1/servers` | List servers, or connect or change one |
| POST | `/api/v1/servers/{name}/check` | Ask a server for its models now |
| DELETE | `/api/v1/servers/{name}` | Delete a server |
| POST | `/mcp` | Tools of connected servers for programs that speak MCP, see [the guide](DEVELOPER_GUIDE.md#tools-from-mcp-servers) |
| GET | `/api/v1/tools` | Tools that your key may use |
| POST | `/api/v1/tools/call` | Use a tool |
| GET, POST | `/api/v1/tool-servers` | List tool servers with their tools, or connect or change one |
| POST | `/api/v1/tool-servers/{name}/check` | Ask a server for its tools now |
| POST | `/api/v1/tool-servers/{name}/tools` | Choose which tools may be used |
| DELETE | `/api/v1/tool-servers/{name}` | Delete a tool server |

Paid models of OpenAI, OpenRouter, Mistral, Groq and others can be used the same way, with
prices and monthly budgets. They are off by default, and each API key needs permission; see
[Cloud Providers](DEVELOPER_GUIDE.md#cloud-providers).

#### API Keys & Usage

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET, POST | `/api/v1/keys` | List or create named API keys |
| POST, DELETE | `/api/v1/keys/{id}` | Change or delete a named API key |
| POST | `/api/v1/keys/{id}/renew` | Give a key a [new secret](DEVELOPER_GUIDE.md#keys-that-end-and-where-they-work) |
| GET, POST | `/api/v1/teams` | List or create [teams](DEVELOPER_GUIDE.md#teams) that share limits |
| POST, DELETE | `/api/v1/teams/{id}` | Change, pause or delete a team |
| GET | `/api/v1/usage` | Requests and tokens per day, key, model and team (JSON or CSV) |
| GET | `/api/v1/me` | Name and role of the key that is used |
| GET, POST | `/api/v1/me/keys` | List or create your [personal keys](DEVELOPER_GUIDE.md#personal-api-keys), after signing in |
| DELETE | `/api/v1/me/keys/{id}` | Delete one; `POST` with `/renew` at the end gives it a new secret |
| GET, POST | `/api/v1/sign-on` | Settings of [single sign-on](DEVELOPER_GUIDE.md#single-sign-on) |
| POST, DELETE | `/api/v1/sign-on/scim` | Make a token with which the login provider reports [who has left](DEVELOPER_GUIDE.md#when-somebody-leaves-scim), or stop that |
| GET | `/api/v1/people` | People who have signed in |
| POST | `/api/v1/people/{id}` | Block or unblock a person |
| GET, DELETE | `/api/v1/saved-replies` | What [saved answers](DEVELOPER_GUIDE.md#saved-answers) did, or delete them |
| GET, POST | `/api/v1/guardrails` | Rules for secrets and personal data ([guardrails](DEVELOPER_GUIDE.md#guardrails)) |
| POST | `/api/v1/guardrails/test` | Shows what a model in the cloud would get of a text |
| GET, POST | `/api/v1/traces` | Where [traces](DEVELOPER_GUIDE.md#traces) are sent; `/test` at the end sends a test |
| GET, POST | `/api/v1/alerts` | Recent [alerts](DEVELOPER_GUIDE.md#alerts), webhooks, and when to warn |
| POST, DELETE | `/api/v1/alerts/webhooks`, `/api/v1/alerts/webhooks/{id}` | Add, change or delete a webhook; `/test` at the end sends a test |
| GET | `/api/v1/audit` | Who changed what, and wrong API keys, with search and CSV |
| GET | `/api/v1/audit/check` | Whether [the log itself was changed](DEVELOPER_GUIDE.md#audit-log) |
| GET, POST | `/api/v1/audit/forwarding` | Where [copies of new entries](DEVELOPER_GUIDE.md#copies-in-another-place) are sent; `/test` at the end sends a test |
| GET | `/api/v1/metrics` | Counters for Prometheus |
| POST | `/api/v1/backup`, `/api/v1/backup/check`, `/api/v1/backup/restore` | Make, check or restore an encrypted [backup](DEVELOPER_GUIDE.md#backup-and-restore) |

A key has a role: user, viewer, operator or admin; see
[Roles](DEVELOPER_GUIDE.md#roles) and [Monitoring](DEVELOPER_GUIDE.md#monitoring).

#### Text Generation

| Method | Endpoint | Description |
|--------|----------|-------------|
| POST | `/v1/chat/completions` | Chat completion (OpenAI) |
| POST | `/v1/responses` | Chat in the newer format of OpenAI |
| POST | `/v1/completions` | Go on with a text or fill a gap, for [editors](DEVELOPER_GUIDE.md#completions-for-editors) |
| POST | `/v1/embeddings` | Texts as vectors (OpenAI) |
| POST | `/v1/rerank` | Texts sorted by how well they answer a question (Cohere, Jina) |
| POST | `/v1/messages` | Chat (Anthropic, Claude Code) |
| POST | `/api/v1/generate` | Text generation |
| POST | `/api/v1/generate/batch` | Batch generation |

#### Batches

Many requests in one file, answered in the background; see [Batches](DEVELOPER_GUIDE.md#batches).

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET, POST | `/v1/files` | List your files, or upload one |
| GET, DELETE | `/v1/files/{id}` | Show or delete a file; `/content` at the end downloads it |
| GET, POST | `/v1/batches` | List your batches, or start one |
| GET, DELETE | `/v1/batches/{id}` | How far a batch is, or delete one that has ended |
| POST | `/v1/batches/{id}/cancel` | Stop a batch |

#### Vision (Multimodal)

| Method | Endpoint | Description |
|--------|----------|-------------|
| POST | `/api/v1/vision/generate` | One question about pictures. The chat endpoints above take pictures too, see [the guide](DEVELOPER_GUIDE.md#pictures-in-chats) |

#### Image Generation

| Method | Endpoint | Description |
|--------|----------|-------------|
| POST | `/v1/images/generations` | Create pictures (OpenAI), see [the guide](DEVELOPER_GUIDE.md#pictures-for-openai-apps) |
| POST | `/api/v1/diffusion/generate` | Generate images |

#### Speech

| Method | Endpoint | Description |
|--------|----------|-------------|
| POST | `/v1/audio/transcriptions` | Write down a recording (OpenAI), see [the guide](DEVELOPER_GUIDE.md#speech-api) |
| POST | `/v1/audio/speech` | Read a text aloud (OpenAI) |

#### Documents

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET, POST | `/api/v1/collections` | List or create collections |
| GET, POST, DELETE | `/api/v1/collections/{id}` | Show, rename, share or delete a collection |
| POST | `/api/v1/collections/{id}/documents` | Add the text of a document |
| DELETE | `/api/v1/collections/{id}/documents/{document_id}` | Delete a document |
| POST | `/api/v1/collections/{id}/search` | Find the passages that fit a question |

#### Context API (vPID L2)

| Method | Endpoint | Description |
|--------|----------|-------------|
| POST | `/api/v1/contexts/ingest` | Pre-compute KV cache |
| GET | `/api/v1/contexts` | List contexts |
| POST | `/api/v1/contexts/{id}/query` | Query with indexed cache lookup |
| DELETE | `/api/v1/contexts/{id}` | Delete context |

### Detailed API Examples

#### Load Model

```bash
POST /api/v1/models/load
```

Request:
```json
{
  "model_id": "medical-llm",
  "file_path": "D:/Models/medicine-llm.Q8_0.gguf",
  "model_type": "auto"
}
```

Response:
```json
{
  "status": "success",
  "message": "Model loaded: medical-llm",
  "model": "medical-llm",
  "model_type": "Text LLM",
  "load_time_ms": 2500.5,
  "active": true
}
```

#### Chat Completion

```bash
POST /v1/chat/completions
```

Request:
```json
{
  "model": "medical-llm",
  "messages": [
    {"role": "system", "content": "You are a medical assistant."},
    {"role": "user", "content": "What are the symptoms of diabetes?"}
  ],
  "max_tokens": 512,
  "temperature": 0.7,
  "stream": false
}
```

Set `"stream": true` to get the reply while it is written. For tools, see
[Tool Calling with the OpenAI API](DEVELOPER_GUIDE.md#tool-calling-with-the-openai-api).

Response:
```json
{
  "id": "chatcmpl-abc123",
  "object": "chat.completion",
  "created": 1234567890,
  "model": "medical-llm",
  "choices": [
    {
      "index": 0,
      "message": {
        "role": "assistant",
        "content": "Common symptoms of diabetes include..."
      },
      "finish_reason": "stop"
    }
  ],
  "usage": {
    "prompt_tokens": 25,
    "completion_tokens": 150,
    "total_tokens": 175,
    "tokens_per_second": 64.5
  }
}
```

#### Load Vision Model

```bash
POST /api/v1/models/load
```

Request:
```json
{
  "model_id": "gemma-vision",
  "file_path": "/models/gemma-3-4b-it.gguf",
  "model_type": "vision",
  "mmproj_path": "/models/mmproj-gemma-3-4b.gguf"
}
```

The model can then be used in chats, see [Pictures in Chats](DEVELOPER_GUIDE.md#pictures-in-chats).
Speech models are loaded in the same way, with their own mmproj file and without `model_type`.

#### Vision Analysis

```bash
POST /api/v1/vision/generate
```

Request:
```json
{
  "prompt": "Describe this image in detail",
  "images": ["<base64-encoded-image>"],
  "max_tokens": 256
}
```

Response:
```json
{
  "status": "success",
  "response": "The image shows a beautiful sunset over mountains...",
  "model": "gemma-vision",
  "generation_time_s": 2.5,
  "tokens_per_second": 57.5
}
```

#### Context Ingestion (vPID L2)

```bash
POST /api/v1/contexts/ingest
```

Request:
```json
{
  "content": "Your large document text here...",
  "model_id": "llama3",
  "name": "company-handbook"
}
```

The context is saved encrypted on disk and survives a restart. How long the document can be
depends on Conversation Size in Settings.

Response:
```json
{
  "status": "success",
  "context_id": "ctx_abc123",
  "token_count": 5000,
  "storage_size_mb": 125.5,
  "tier": "hot",
  "ingest_time_ms": 1500.5
}
```

#### Query with Cached Context

```bash
POST /api/v1/contexts/ctx_abc123/query
```

Request:
```json
{
  "query": "What is the vacation policy?",
  "max_tokens": 100
}
```

Response:
```json
{
  "status": "success",
  "context_id": "ctx_abc123",
  "response": "According to the handbook, employees receive...",
  "cache_hit": true,
  "latency_ms": 15.2
}
```

---

## Architecture

The overview is at the [top of this page](#what-is-snapllm). This is what happens inside
the server:

```mermaid
flowchart TB
    http["HTTP server<br/>checks address, origin, key, role, limits of key and team"]
    http --> admin["Administration<br/>settings, keys, sign-on, routes, servers, backup"]
    http --> choose["Model choice<br/>routes, load, budgets,<br/>who can see pictures"]
    http --> tools["Tools<br/>permission, guardrails,<br/>has it changed?"]
    http --> queue["Batch queue<br/>rights checked again<br/>for each request"]
    queue --> choose
    queue --> work
    tools --> mcp["Client for MCP servers<br/>a session for each key"]
    choose --> remote["Remote servers<br/>health checks, pauses, retries"]
    choose --> slots["Inference slots<br/>one kind of work at a time by default"]
    slots --> chats["Chats of a model<br/>computed together"]
    slots --> docs["Saved documents<br/>vPID L2"]
    slots --> media["Images, vision, speech"]
    chats --> llama["llama.cpp"]
    docs --> llama
    media --> llama
    media --> sd["stable-diffusion.cpp"]
    admin --> files[("Config folder<br/>keys, sign-on, routes, servers, usage, audit log")]
    docs --> work[("Workspace<br/>saved documents, batches<br/>(encrypted)")]
```

### vPID (Virtual Processing-In-Disk)

vPID is how SnapLLM manages models and saved documents:

| Level | Name | Purpose |
|-------|------|---------|
| **L1** | Model cache | Data about each model, and a file per model in the workspace |
| **L2** | Context cache | Documents that a model has already read, saved for later questions |

Saved documents are `hot` or `warm` while they are in memory, and `cold` when they are only
on disk. A question about a cold document loads it first.

```
SnapLLM_Workspace/
|-- index.json                 # Known models
|-- <model>/<precision>/
|   `-- workspace.bin          # Managed by SnapLLM
`-- contexts/                  # Saved documents, encrypted
    |-- metadata/
    `-- hot/  warm/  cold/
```

The reasons behind larger decisions are in [docs/adr](docs/adr).

---

## Web UI and Desktop App

The web UI is at the same address as the API; for source builds, see [Web UI](#web-ui). A key sees only the pages
that its role can use.

| Area | Pages |
|------|-------|
| **Overview** | Dashboard |
| **Use** | Chat, Documents, Images, Vision, Speech, Contexts, Batch Processing |
| **Models** | Models, A/B Compare, Quick Switch, Routes, Servers, Tools |
| **Access & Usage** | API Keys, My API Keys, Teams, Guardrails, Single Sign-On, Usage, Metrics, Alerts, Audit Log |
| **Developer** | API Playground, API Docs |
| **Server Settings** | Folders, memory, chats at the same time, cloud providers, backup and restore |

To work on the UI itself, start it separately. It uses the server on port 6930:

```bash
cd desktop-app
npm install
npm run dev
# Open http://localhost:9780
```

---

## Demo Videos



https://github.com/user-attachments/assets/d6d964f9-0883-407d-bb8a-d935501dbb9d



- [SnapLLM Desktop App Demo (Vimeo)](https://vimeo.com/1157629276?fl=ip&fe=ec)
- [SnapLLM Server and API Demo (Vimeo)](https://vimeo.com/1157624031?fl=ip&fe=ec)
- [Start the Local Server, Load a Model and Chat](video/How_To_Start_Server_Locally.mp4)
- [Image Generation Demo](video/ImageGenerationDemo.mp4)

---

## Use Cases

### 1. One name for several models

Load models, and put them behind a route. The app keeps working when a model is not
available:

```python
import requests

BASE_URL = "http://localhost:6930"

for name in ["qwen3-8b", "gemma3-1b"]:
    requests.post(f"{BASE_URL}/api/v1/models/load", json={
        "model_id": name, "file_path": f"/models/{name}.gguf"}).raise_for_status()

requests.post(f"{BASE_URL}/api/v1/routes", json={
    "name": "best", "models": ["qwen3-8b", "gemma3-1b"]}).raise_for_status()


def ask(model, question):
    reply = requests.post(f"{BASE_URL}/v1/chat/completions", json={
        "model": model, "messages": [{"role": "user", "content": question}]})
    reply.raise_for_status()
    return reply.json()["choices"][0]["message"]["content"]


print(ask("best", "What is intellectual property?"))
```

### 2. Compare models

With `ask` from above. Changing between loaded models does not reload them:

```python
for model in ["qwen3-8b", "gemma3-1b"]:
    print(f"--- {model} ---\n{ask(model, 'Explain machine learning in one paragraph')}\n")
```

### 3. Questions about a document

The model reads the document once. Later questions start from the saved state:

```python
document = requests.post(f"{BASE_URL}/api/v1/contexts/ingest", json={
    "content": open("handbook.txt").read(),
    "model_id": "qwen3-8b",
    "name": "company-handbook"}).json()

reply = requests.post(f"{BASE_URL}/api/v1/contexts/{document['context_id']}/query", json={
    "query": "What is the vacation policy?", "max_tokens": 256})
print(reply.json()["response"])
```

### 4. A key for each app

Create a key on the **API Keys** page, or with the admin key:

```bash
curl -X POST http://localhost:6930/api/v1/keys \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"name": "Website chatbot", "role": "user", "allowed_models": ["best"], "tokens_per_day": 100000}'
```

---

## CLI Reference

### Server Options

```bash
./snapllm --server [OPTIONS]

Options:
  --port PORT              Server port (default: 6930)
  --host HOST              Bind address (default: 127.0.0.1)
  --cors-origin ORIGIN     Allow an exact browser origin (repeatable)
  --trusted-proxy ADDRESS  Believe X-Forwarded-For of this proxy (repeatable)
  --tls-cert FILE          Answer https:// with this certificate and its chain (PEM)
  --tls-key FILE           Its private key, without a passphrase
  --workspace-root PATH    Workspace directory
  --ui-dir PATH            Web UI directory (default: ui, next to the folder of the program)
  --load-model NAME PATH   Pre-load a model
```

### Text LLM Options

```bash
./snapllm --load-model NAME PATH [OPTIONS]

Options:
  --prompt TEXT            Generate text from prompt
  --max-tokens N           Maximum tokens to generate
  --temperature N          Sampling temperature
  --multi-model-test       Run multi-model switching benchmark
  --list-models            List all loaded models
  --stats                  Show cache statistics
```

### Image Generation Options

```bash
./snapllm --load-diffusion NAME PATH [OPTIONS]

Options:
  --generate-image PROMPT  Generate image from text
  --output PATH            Output image path
  --width N                Image width (default: 512)
  --height N               Image height (default: 512)
  --steps N                Sampling steps (default: 20)
  --cfg-scale N            CFG scale (default: 7.0)
  --seed N                 Random seed (-1 for random)
  --negative PROMPT        Negative prompt
```

### Vision Options

```bash
./snapllm --multimodal MODEL MMPROJ [OPTIONS]

Options:
  --image PATH             Input image file
  --vision-prompt TEXT     Question. <__media__> is the place of the picture, else it is at the end
  --max-tokens N           Maximum tokens to generate
```

---

## Configuration

### Environment Variables

| Variable | Description | Default |
|----------|-------------|---------|
| `SNAPLLM_HOME` | Workspace root directory | Platform default |
| `SNAPLLM_MODELS_PATH` | Default models directory | Platform default |
| `SNAPLLM_CONFIG_PATH` | Server config file path | Platform default |
| `SNAPLLM_API_KEY` | Runtime-only API key (required off loopback) | Unset |
| `SNAPLLM_CORS_ORIGINS` | Comma-separated exact browser origins | Unset |
| `SNAPLLM_TRUSTED_PROXIES` | Addresses of your reverse proxies | Unset |
| `SNAPLLM_TLS_CERT`, `SNAPLLM_TLS_KEY` | Certificate and private key, to answer `https://` | Unset |
| `SNAPLLM_ENCRYPTION_KEY_FILE` | File with the key that encrypts the keys of other servers, documents and contexts | `encryption_key` in the config folder |
| `SNAPLLM_MAX_ACTIVE_INFERENCES` | Optional concurrent inference slots for images, contexts and different models; bounded by HTTP workers and defaults to 1 for GPU safety. Chats with one model share a slot | `1` |

### Changing Settings from the UI

Server Settings saves to the config file. These take effect immediately: the
models path, cache precision, chat context, chats at the same time, inference slots, and the API key. Host, port,
workspace root, timeout, CORS, and HTTP workers need **Restart Server**, which
releases loaded models and ingested contexts.

- **Models path:** a folder the server can see. In Docker that is `/models` or a
  folder below it; choose the host folder with `SNAPLLM_HOST_MODELS_PATH`. A
  saved path is kept until `SNAPLLM_MODELS_PATH` itself changes.
- **Cache precision:** `fp8` (default), `fp16`, or `fp4` for the memory each
  conversation uses. Model weights keep the precision of their GGUF file.
- **Conversation size:** how many tokens of a chat the model can see (default
  8192). Recent conversations stay in memory while there is room, so follow-ups
  only read the new message.
- **Context compaction:** summarizes older messages once a streamed chat is 75%
  full (adjustable). This runs after the reply; a message sent at once waits for
  it. When off, or if a chat fills up anyway, the oldest messages are left out.
- **API key:** can be changed in Settings unless `SNAPLLM_API_KEY` sets it.
  Loopback-only servers do not use a key.
- Options given on the server command line, such as `--port`, are read-only.

---

## Contributing

We welcome contributions! Here's how to get started:

### Development Setup

```bash
# Clone the repository
git clone https://github.com/maheshvaikri-code/snapllm.git
cd snapllm

# Build debug version
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Debug
cmake --build .

# Run tests
ctest --output-on-failure
```

### Code Style

- **C++**: snake_case functions, PascalCase classes, `I*` prefix for interfaces
- **TypeScript**: ESLint + Prettier
- **Commits**: Conventional commits format

### Submitting Changes

1. Fork the repository
2. Create a feature branch (`git checkout -b feature/amazing-feature`)
3. Commit your changes (`git commit -m 'Add amazing feature'`)
4. Push to the branch (`git push origin feature/amazing-feature`)
5. Open a Pull Request

---

## Sponsors

<p align="center">
  <strong>Support SnapLLM Development</strong>
</p>

SnapLLM is an open-source project maintained by passionate developers. Your sponsorship helps us:

- Develop new features faster
- Fix bugs and improve stability
- Create better documentation
- Maintain infrastructure and CI/CD
- Support the open-source community

### Become a Sponsor

<p align="center">
research@aroora.ai
</p>

### Sponsor Tiers

| Tier | Monthly | Benefits |
|------|---------|----------|
| **Coffee** | $5 | Name in README |
| **Supporter** | $25 | Priority issue response, early access |
| **Pro** | $100 | Roadmap input, feature voting |
| **Enterprise** | $500 | Custom feature requests, onboarding help |
| **Corporate** | $2000+ | Logo placement, consulting hours |

### Corporate Sponsors

<p align="center">
  <!-- Add corporate sponsor logos here -->
  <em>Your company logo could be here!</em>
</p>

### Individual Sponsors

Thank you to our amazing individual sponsors:

<!-- sponsors -->
<!-- Add sponsor names here -->
<!-- /sponsors -->

### Other Ways to Support

- **Star this repository** - It helps others discover SnapLLM
- **Report bugs** - Help us improve quality
- **Improve documentation** - Clear docs help everyone
- **Join discussions** - Share ideas and feedback
- **Spread the word** - Share SnapLLM with others

---

## License

SnapLLM is released under the [MIT License](LICENSE).

Security issues should be reported privately as described in
[SECURITY.md](SECURITY.md).

```
MIT License

Copyright (c) 2024-2026 SnapLLM Contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
```

---

## Acknowledgments

SnapLLM is built on the shoulders of giants:

- [llama.cpp](https://github.com/ggerganov/llama.cpp) - The foundation for LLM inference
- [stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp) - Diffusion model support
- [cpp-httplib](https://github.com/yhirose/cpp-httplib) - HTTP server library
- [Monocypher](https://monocypher.org) - Encryption
- NVIDIA CUDA - GPU acceleration

---

<p align="center">
  <strong>Switch models in a snap!</strong>
</p>

<p align="center">
  <a href="https://www.linkedin.com/company/aroora-ai-labs">
    <img src="logo_files/AROORA_315x88.png" alt="AroorA AI Lab" width="180"/>
  </a>
</p>
<p align="center">
  </a>
  Follow SnapLLM in LinkedIn <br/>
    <a href="https://www.linkedin.com/company/snapllm">
    <img src="logo_files/SnapLLM_Small_transparent_320x103.png" alt="SnapLLM LinkedIn" width="200"/>
  </a>
</p>
<p align="center">
  Creator: Mahesh Vaikri <br/>
  Developed by <strong>AroorA AI Labs</strong><br/>
  Made with care for the AI community
</p>

<p align="center">
  <a href="https://github.com/maheshvaikri-code/snapllm/issues">Report Bug</a> |
  <a href="https://github.com/maheshvaikri-code/snapllm/issues">Request Feature</a> |
</p>


