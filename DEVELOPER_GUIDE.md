<p align="center">
  <img src="logo_files/FULL_TRIMMED_transparent.png" alt="SnapLLM Logo" width="400"/>
</p>

<h1 align="center">Local Multi-Model LLM Inference with Desktop UI, CLI & API</h1>

<p align="center">
  <strong>Arxiv Paper Link to be added</strong>
</p>


# SnapLLM Developer Guide

<p align="center">
  <a href="https://www.linkedin.com/company/aroora-ai-labs">
    <img src="logo_files/AROORA_315x88.png" alt="AroorA AI Lab" width="180"/>
  </a>
</p>

Complete API reference and integration guide for developers.

---

## Table of Contents

- [Overview](#overview)
- [API Compatibility](#api-compatibility)
- [Authentication](#authentication)
- [Model Routes](#model-routes)
- [Other Servers](#other-servers)
- [Cloud Providers](#cloud-providers)
- [Backup and Restore](#backup-and-restore)
- [Several Chats at the Same Time](#several-chats-at-the-same-time)
- [OpenAI-Compatible API](#openai-compatible-api)
- [Pictures in Chats](#pictures-in-chats)
- [Tools from MCP Servers](#tools-from-mcp-servers)
- [Batches](#batches)
- [Anthropic/Claude Code API](#anthropicclaude-code-api)
- [Model Management API](#model-management-api)
- [Document Search](#document-search)
- [Context API (vPID L2)](#context-api-vpid-l2)
- [Vision API (Multimodal)](#vision-api-multimodal)
- [Image Generation API](#image-generation-api)
- [Speech API](#speech-api)
- [Streaming](#streaming)
- [Error Handling](#error-handling)
- [SDK Integration](#sdk-integration)
- [Build with Vulkan](#build-with-vulkan)
- [Build with ROCm](#build-with-rocm)
- [Best Practices](#best-practices)

---

## Overview

SnapLLM provides a unified HTTP API that is compatible with both **OpenAI** and **Anthropic/Claude** API formats. This allows you to use existing SDKs and tools with SnapLLM as a drop-in replacement.

### Base URL

```
http://localhost:6930
```

### Key Features

| Feature | Description |
|---------|-------------|
| **OpenAI Compatibility** | `/v1/chat/completions` - Works with OpenAI SDKs |
| **Anthropic Compatibility** | `/v1/messages` - Works with Claude Code and Anthropic SDK |
| **Embeddings** | `/v1/embeddings` - Texts as vectors, to search documents by meaning |
| **Ranking** | `/v1/rerank` - Texts sorted by how well they answer a question |
| **Speech** | `/v1/audio/transcriptions` and `/v1/audio/speech` - Write down recordings, read texts aloud |
| **Resident Model Selection** | Select between loaded models without reloading their weights |
| **Tool Calling** | Function/tool calling support for agents |
| **Tools** | `/mcp` - Tools of connected MCP servers, with permissions for each key |
| **Batches** | `/v1/files` and `/v1/batches` - Many requests in one file, answered in the background |
| **Extended Thinking** | Step-by-step reasoning before response |
| **Streaming** | Server-Sent Events (SSE) for real-time responses |
| **Context Caching** | vPID L2 KV cache persistence with indexed lookup |

---

## API Compatibility

### Supported API Formats

| Format | Endpoint | SDK Support |
|--------|----------|-------------|
| OpenAI | `/v1/chat/completions` | openai-python, openai-node |
| OpenAI | `/v1/responses` | openai-python, openai-node |
| OpenAI | `/v1/embeddings` | openai-python, openai-node |
| OpenAI | `/v1/files`, `/v1/batches` | openai-python, openai-node |
| OpenAI | `/v1/audio/transcriptions`, `/v1/audio/speech` | openai-python, openai-node |
| Cohere, Jina | `/v1/rerank`, `/v2/rerank` | cohere-python, LiteLLM |
| Anthropic | `/v1/messages` | anthropic-python, Claude Code CLI |
| Native | `/api/v1/*` | Direct REST calls |

### API Description (OpenAPI)

[docs/openapi.json](docs/openapi.json) is an OpenAPI 3.1 description of all endpoints. The build puts
it into the program, and `GET /api/v1/openapi.json` returns it without a key: it holds no
settings or names of your server. Two fields go beyond the standard:

- `x-roles`: the roles of API keys that may use an endpoint.
- `x-event-schema`: what each event of a streamed reply looks like.

`tests/openapi_check.py` keeps it in line with the server. It compares the paths with the source
code. During `tests/access_http_test.py` it also compares every request and reply, and tries every
endpoint with every role. A field, status or path that is missing in the file fails the test.

### Using with Claude Code CLI

```bash
# Set environment variables
export ANTHROPIC_BASE_URL=http://localhost:6930
export ANTHROPIC_AUTH_TOKEN="${SNAPLLM_API_KEY:-local-loopback-client}"

# Run Claude Code with your local model
claude --model your-model-name
```

Claude Code also asks for other models by name, all starting with `claude-`. Create a
[route](#model-routes) called `claude-*` to answer them with your model; `--model` is
then not needed. Claude Code sends long instructions, so if you see "too long for the
conversation size", raise **Conversation Size** in Server Settings.

### Using with OpenAI SDK

```python
import os
from openai import OpenAI

client = OpenAI(
    base_url="http://localhost:6930/v1",
    api_key=os.environ.get("SNAPLLM_API_KEY", "local-loopback-client")
)

response = client.chat.completions.create(
    model="your-model-name",
    messages=[{"role": "user", "content": "Hello!"}]
)
```

### Using with Anthropic SDK

```python
import os
import anthropic

client = anthropic.Anthropic(
    base_url="http://localhost:6930",
    api_key=os.environ.get("SNAPLLM_API_KEY", "local-loopback-client")
)

response = client.messages.create(
    model="your-model-name",
    max_tokens=1024,
    messages=[{"role": "user", "content": "Hello!"}]
)
```

---

## Authentication

The default loopback listener can run without authentication. A non-loopback
bind requires `SNAPLLM_API_KEY` containing 32–4096 visible ASCII characters.
The key is read from the environment only; it is not accepted as a command-line
argument, persisted, or returned by the API.

```bash
export SNAPLLM_API_KEY='replace-with-a-random-value-at-least-32-characters'
./snapllm --server --host 0.0.0.0

curl -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  http://localhost:6930/api/v1/models

# X-API-Key is also accepted
curl -H "X-API-Key: $SNAPLLM_API_KEY" \
  http://localhost:6930/api/v1/models
```

`/` and `/health` remain unauthenticated health/information endpoints. Other API
routes require the configured key. All requests receive Host validation.
Browser requests additionally require an exact allowed Origin. Configure trusted
origins with repeatable `--cors-origin` options or the comma-separated
`SNAPLLM_CORS_ORIGINS` environment variable. Model and workspace paths are
canonicalized and confined to their configured roots.

### Named API Keys and Usage

The key described above is the admin key. Named keys are for people and apps.
Create them on the **API Keys** page, or with the admin key:

```bash
curl -X POST http://localhost:6930/api/v1/keys \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"name": "Website chatbot", "allowed_models": ["qwen3-8b"], "tokens_per_day": 100000}'
```

The reply contains `api_key`, which starts with `snapllm_`. It is shown only
once, because the server stores only a hash of it.

| Setting | Meaning |
|---------|---------|
| `name` | 1 to 100 characters, different from the other keys |
| `role` | `user`, `viewer`, `operator` or `admin`; see [Roles](#roles). `user` if left out |
| `allowed_models` | Model names; an empty list allows all models |
| `requests_per_minute` | 0 means no limit |
| `tokens_per_day`, `tokens_per_month` | Input plus output tokens; 0 means no limit |
| `allow_cloud` | `true` lets the key use [cloud providers](#cloud-providers); `false` if left out |
| `cost_per_month` | Budget for cloud models in US dollars; 0 means no limit |
| `tool_servers` | Whose [tools](#tools-from-mcp-servers) the key may use: names, or `["*"]` for all; an empty list means none |
| `enabled` | `false` pauses the key (only when changing a key) |
| `team` | The id of a [team](#teams) whose limits count as well; `null` for none |
| `expires_at` | Unix time at which the key ends; `null` means never. See [below](#keys-that-end-and-where-they-work) |
| `allowed_networks` | From where the key works, such as `["192.168.1.20", "10.0.0.0/8"]`; an empty list means everywhere |

`POST /api/v1/keys/{id}` changes only the settings it is given, and
`DELETE /api/v1/keys/{id}` deletes the key.

Endpoints that the role does not include, and models that the key may not use, answer
with status 403. When a limit is reached, the answer is 429 with a `Retry-After` header.

- Days and months follow the clock and time zone of the server.
- A reply that is being written when a token limit is reached is still finished,
  so usage can end above the limit.
- With `/api/v1/generate/batch`, each prompt counts as a request. A limit on tokens is checked again after every 8 prompts, and
  the rest then has the error.
- Without an admin key (possible only on loopback), a program on the same computer
  can leave out its key and has full access. Limits then apply only to programs
  that send their key.

`GET /api/v1/usage` returns requests and tokens per day, key, model and team. Choose the
period with `days` (default 30, including today) or `from` and `to`
(`YYYY-MM-DD`), one key with `key_id`, one team with `team_id`, and `format=csv` for a spreadsheet:

```bash
curl "http://localhost:6930/api/v1/usage?days=7&format=csv" \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" -o usage.csv
```

The Dashboard sums up the last 30 days under **Token economics**:

| Number | How it is calculated |
|--------|----------------------|
| Cloud costs | Sum of `cost`. The forecast uses the pace of the last 7 full days, or of the days since the first cost, and needs 3 |
| Input reused | `cached_tokens` divided by `input_tokens` |
| Handled by your own models | Share of the tokens that no cloud provider received. Free models of a cloud provider are not your own |
| Saved by your own models | Tokens of your own models at the price that you enter. Without `cached_tokens`, because providers charge little for them, without models for search and ranking, which cost far less in the cloud than chat models, and without electricity |

The price to compare with stays in the browser. SnapLLM does not suggest one, because prices change.

`cached_tokens` is the part of `input_tokens` that was still loaded from an earlier
message. Creating pictures counts as requests without tokens. Pictures in chats count with the tokens that the model
needs to read them. Summaries made by context
compaction are not counted. `cost` is in US dollars and only counts
[cloud providers](#cloud-providers). Keys and usage are kept in `keys.json` and `usage.json`
next to the server's config file. Usage is saved within about three seconds, for 400
days. Servers that run at the same time each need their own config folder
(`SNAPLLM_CONFIG_PATH`). A second server with the same folder does not start, and says so.

### Keys That End, and Where They Work

A key that leaks is less useful to others if it ends after some time and works only from
your own network. Set both on the **API Keys** page, or with the API:

```bash
curl -X POST http://localhost:6930/api/v1/keys/key_1a2b3c4d5e6f7a8b \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"expires_at": 1830297600, "allowed_networks": ["10.0.0.0/8"]}'
```

**Renewing** gives a key a new secret. Name, limits, budget and usage stay. The old secret can
go on working for up to 30 days, so that you can change your apps one after the other:

```bash
curl -X POST http://localhost:6930/api/v1/keys/key_1a2b3c4d5e6f7a8b/renew \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"keep_old_seconds": 86400}'
```

- Without `keep_old_seconds`, the old secret ends at once. That is right if somebody else may have it.
- `{"stop_old_key": true}` for `/api/v1/keys/{id}` ends the old secret earlier.
- A key has one old secret at most. Renewing again ends the one before.
- `expires_at` sets a new end in the same step. An expired key needs one, and its old secret stays unusable.
- With `GET /api/v1/me`, an app can read when its key ends.

| Reply | When |
|-------|------|
| 401 `This API key has expired` | After `expires_at` |
| 401 `This API key was renewed` | The old secret, after its time |
| 403 `This API key may not be used from the address …` | The address is not in `allowed_networks` |

These attempts are in the audit log, at most once an hour for each key and reason.
[Alerts](#alerts) warn a week and a day before a key ends, if it was made for more than two weeks or two days.
Requests that are running when a key ends are finished, except adding a long document, which stops. [Batches](#batches) of an expired key wait until it is renewed or
they run out of time. Addresses are checked when a batch is created, not for each of its requests.

#### HTTPS

Without encryption, everybody on the way can read chats and API keys. With a certificate, SnapLLM answers `https://` itself:

```bash
export SNAPLLM_API_KEY=...   # needed as soon as others can connect
snapllm --server --host 0.0.0.0 --tls-cert /tls/fullchain.pem --tls-key /tls/privkey.pem
# or
SNAPLLM_TLS_CERT=/tls/fullchain.pem
SNAPLLM_TLS_KEY=/tls/privkey.pem
```

Both files are in PEM format. The first has the certificate and, below it, those of the authorities in between; the key has no passphrase.
The Docker images and the downloads for Windows, Linux and macOS can do this. [Your own build](#https-in-your-own-build) needs OpenSSL 3;
without it, SnapLLM does not start with these options, so it never answers unencrypted by mistake.

**Where to get a certificate**

- **For a name on the internet:** Let's Encrypt, for example with certbot. It writes `fullchain.pem` and `privkey.pem`. SnapLLM must be allowed
  to read them, and should not run as root for this. Let a deploy hook of certbot copy them.
- **In a company:** from its own authority. Its computers trust it already.
- **To try it, or at home:** [mkcert](https://github.com/FiloSottile/mkcert) makes one that your computer trusts:
  `mkcert -cert-file cert.pem -key-file key.pem localhost 192.168.1.20`

**In Docker**, mount the folder and set both variables, for example in a `docker-compose.override.yml`:

```yaml
services:
  snapllm:
    environment:
      SNAPLLM_TLS_CERT: /tls/fullchain.pem
      SNAPLLM_TLS_KEY: /tls/privkey.pem
    volumes:
      - ./tls:/tls:ro
```

Mount the folder, not the single files: Docker does not notice when a mounted file is replaced. The separate `snapllm-ui` container calls
`http://localhost:6930`, so use the web UI of the server itself, at `https://localhost:6930`.

- **Renewing:** replace the files. SnapLLM looks every 5 seconds, and new connections use the new certificate. Running replies are not
  interrupted. If the new files do not fit together, cannot be used or have expired, the earlier certificate stays, and Settings shows why.
- **Expiry:** [alerts](#alerts) come 14 and 2 days before, and when it has expired. For certificates that last less than 56 days, the first comes when a quarter of the time is left. Prometheus gets `snapllm_certificate_ends_timestamp_seconds`,
  and `GET /api/v1/config` has `https` with `ends_at`, `names` and `problem`.
- **Only `https://`:** the port does not answer `http://` any more, also not on the same computer. Change the address in your apps.
- **Desktop app:** it finds out itself that the server on its computer uses `https://localhost:6930`. The certificate needs the name `localhost`, and
  the computer must trust it, as with mkcert. If the server is started with `--host`, also allow the app: `--cors-origin tauri://localhost`, on Windows
  `--cors-origin http://tauri.localhost`. The app starts servers only without a certificate, so start this one yourself.
- **TLS 1.2 or 1.3** is needed.
- **Web UI:** it works under all names in the certificate, also after a renewal. As long as SnapLLM listens on `127.0.0.1`, it only answers to
  names of this computer, such as `localhost`.
- **Admin key:** with a certificate, SnapLLM never gives a generated key to the web UI by itself, also not with `SNAPLLM_SHARE_LOCAL_KEY=1` as in the
  Compose file. Set `SNAPLLM_API_KEY` and enter it once.
- **On the internet**, a firewall or a reverse proxy is still a good idea. SnapLLM slows down wrong keys and limits each key, but does not limit
  how many connections one address opens.

##### HTTPS in Your Own Build

With OpenSSL 3 and its header files from your system, for example `libssl-dev` on Ubuntu, `-DSNAPLLM_HTTPS=ON` is enough. SnapLLM then needs this OpenSSL to run.
Or build it into the program, as the downloads do:

```bash
cmake -DTO=build_openssl -P external/openssl/build.cmake   # Needs Perl, on Windows also Visual Studio
cmake -S . -B build -DSNAPLLM_HTTPS=ON -DOPENSSL_ROOT_DIR="$PWD/build_openssl" -DOPENSSL_USE_STATIC_LIBS=ON
```

SnapLLM trusts the same authorities as your computer. On Linux, `SSL_CERT_FILE` can name another file with certificates.

#### Behind a Reverse Proxy

A proxy can also have the certificate. SnapLLM then listens on `127.0.0.1`, or needs `SNAPLLM_NETWORK_GUARD=reverse-proxy` to be reachable without one.


SnapLLM then sees only the address of the proxy. Name the proxy, so that SnapLLM believes the address in its
`X-Forwarded-For` header:

```bash
snapllm --server --trusted-proxy 127.0.0.1
# or, with several proxies
SNAPLLM_TRUSTED_PROXIES=127.0.0.1,10.0.0.5
```

The proxy has to add the address of its client to `X-Forwarded-For`. In nginx, this is
`proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;`. Clients can write anything into this header, so SnapLLM
reads it from the end and takes the first address that is not a trusted proxy. Name only proxies that you run.
**Every computer with a trusted address can claim to be any other,** so do not trust a whole network that also has clients in it.

The audit log and the limit for wrong keys then use the address of the client, too. If a request came through a proxy that is
not named, SnapLLM refuses keys with `allowed_networks` instead of guessing. Without a header, it cannot notice a proxy: do
not allow the address of a proxy in `allowed_networks`, or the key works for everybody behind it.

### Teams

API keys and people in a team share limits and a budget, for example a department or a
project. Create teams on the **Teams** page, or with the admin key:

```bash
curl -X POST http://localhost:6930/api/v1/teams \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"name": "Support", "tokens_per_month": 1000000, "allow_cloud": true, "cost_per_month": 50}'
```

The settings are those of a key, without `role` and `team`. Put a key into a team with its
`team` setting. For people who sign in, choose a team for everybody or for a group on the
[Single Sign-On](#single-sign-on) page.

```mermaid
flowchart LR
    request["Request"] --> key{"Allowed by<br/>the key?"}
    key -- yes --> team{"Allowed by<br/>its team?"}
    team -- yes --> model["Model"]
    key -- no --> refused["403 or 429,<br/>with the reason"]
    team -- no --> refused
```

- **Both have to allow a request**, the key and its team: the model, cloud providers, the
  requests per minute, the tokens, and the budget. A key cannot get more than its team has.
- `"enabled": false` pauses a team. Its members cannot use models until it continues.
- Usage stays with the team that spent it. Deleting a key or moving it to another team does
  not refill the budget.
- Token limits are checked before a request, and its length is not known then. Requests that
  run at the same time can therefore end above a token limit. The budget for cloud models
  covers such chats: the highest expected cost of each is set aside before it starts.
- Admins have no limits. What they use counts for their team.
- A list of models does not hold back operators on local models, because they can load a
  model under any name. In routes, they can only use models that they may use themselves.
- A changed or paused team counts from the next request, and within a long document from its
  next part. A chat that is being answered is finished.
- Members see the limits of their team and what it used in total, but not who used it.
- A team can only be deleted when no key and no sign-on setting uses it. If the team of a key
  is missing, for example after editing files by hand, the key cannot use any model.
- Earlier versions of SnapLLM cannot read `keys.json` and `usage.json` once there are teams,
  nor `sign_on.json` if it names one, because they would ignore the shared limits.

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET, POST | `/api/v1/teams` | List teams with their use, or create one (admin) |
| POST | `/api/v1/teams/{id}` | Changes only the settings it is given (admin) |
| DELETE | `/api/v1/teams/{id}` | Deletes a team without members (admin) |

### Roles

| Role | May do |
|------|--------|
| `user` | Use models, list them, use its own and shared [documents](#document-search), and see its own usage |
| `viewer` | See the usage of all keys, metrics, the audit log, routes and connected servers. Uses no models |
| `operator` | All of the above, read the settings, [download](#downloading-models), load and unload models, change routes, and check servers |
| `admin` | Everything, like the admin key. Its limits are ignored |

- Only admins can change settings, API keys, connected servers and tools, make or restore
  backups, restart the server, and see contexts.
- Operators can change what stands behind a route, and that affects everyone who uses it.
  They can only add models that they may use themselves.
- A changed role takes effect with the next request. The audit log records it.
- `GET /api/v1/me` tells a key its own name and role. The web UI uses it to show only the
  pages that a key can use.
- Earlier versions of SnapLLM cannot read `keys.json` once a key has another role than
  `user`. Named keys then do not work there; the admin key does.

### Single Sign-On

People can sign in to the web UI with their company account instead of an API key. It works
with providers that support OpenID Connect, such as Google, Microsoft Entra, Okta and
Keycloak. Apps keep using API keys.

**You need** an admin API key for the server, and an `https://` address under which people
reach SnapLLM, from [a certificate](#https) or a reverse proxy. `http://` works only on the same computer. To
reach the provider, SnapLLM needs `https://` support: the downloads and Docker images have it,
[your own build](#https-in-your-own-build) needs OpenSSL 3.

1. Open **Single Sign-On** in the web UI and enter the address of SnapLLM. The page shows the
   redirect address, which ends in `/api/v1/auth/callback`.
2. Register SnapLLM at the provider as a web application with this redirect address.
3. Enter the client ID and client secret that the provider shows.
4. Choose who may sign in, and save. SnapLLM tells you if it cannot reach the provider.

| Provider | Address of the provider | Good to know |
|----------|-------------------------|--------------|
| Google | `https://accounts.google.com` | Has no groups: use email addresses for roles. `*` is refused, because it would let in every Google account. A domain lets in only accounts that the company manages. A single address also works for a private Google account with that address, so remove it when the person leaves |
| Microsoft Entra | `https://login.microsoftonline.com/TENANT_ID/v2.0` | Does not confirm email addresses, so domains and addresses do not work. Use `*`, which here means everyone in your tenant, or groups. Entra sends groups as object IDs, once you add the groups claim to the token |
| Okta | `https://YOUR_COMPANY.okta.com` | For groups, add a groups claim to the app, and the scope `groups` if it needs one |
| Keycloak | `https://YOUR_SERVER/realms/YOUR_REALM` | For groups, add a group mapper to the client. With full paths, a group is called `/admins` |

**Who may sign in, and as what**

- `allowed` lists email domains, addresses, or `*`. These people get the default role, which
  can be `user`, `viewer` or `operator`.
- `rules` give a [role](#roles) to a group or an email address, and let these people in as
  well. If several match, the highest role counts. Only here can people become admins.
- `team` is the [team](#teams) of everybody. A rule can name another `team`; the first rule
  that fits and has one counts. The team is chosen at each sign-in, like the role.
- Only email addresses that the provider has confirmed count.
- The limits for models, requests, tokens, costs and cloud providers apply to each person
  separately. [Usage](#named-api-keys-and-usage) and the [audit log](#audit-log) show their
  email address.

**Leaving and signing out**

- The role is checked at each sign-in. Someone who leaves a group or the company keeps
  access until the session ends, after 8 hours by default. **Block** on the same page ends it
  at once, and [SCIM](#when-somebody-leaves-scim) does so without you.
- Saving the settings or restarting the server signs everyone out.
- Signing out of SnapLLM does not sign you out at the provider.
- API keys keep working. If the provider is not reachable, use the admin key.
- The desktop app cannot sign in this way; it uses an API key.

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET | `/api/v1/auth/methods` | Whether people can sign in, and the name of the provider. No key needed |
| GET | `/api/v1/auth/login` | Sends the browser to the provider |
| GET | `/api/v1/auth/callback` | The provider sends the browser back here |
| POST | `/api/v1/auth/logout` | Signs out |
| GET, POST | `/api/v1/sign-on` | Read or save the settings (admin) |
| GET | `/api/v1/people` | People who have signed in (admin) |
| POST | `/api/v1/people/{id}` | `{"blocked": true}` blocks a person (admin) |

The client secret is never returned. Leave out `client_secret` to keep the saved one. If you
change the provider or the client ID, enter it again.

### When Somebody Leaves (SCIM)

SnapLLM asks the login provider only when somebody signs in. With SCIM 2.0, the provider also reports when an account is
deactivated or deleted, and the person loses access at once.

**You need** a SnapLLM that the provider can reach with `https://`. Cloud providers send from the internet, so allow only the
path `/scim/v2/` from there if the rest should stay in your network.

1. Open **Single Sign-On** and choose **Turn on** under **When somebody leaves**. Copy the token; it is shown only once.
2. At the provider, open the provisioning of the application, and enter the address, which ends in `/scim/v2`, and the token.
3. Send users, but no groups. SnapLLM takes groups from the sign-in.

| Provider | Good to know |
|----------|--------------|
| Okta | Use the user name as the unique field, and switch on creating, updating and deactivating users. Suspending somebody in Okta sends nothing, so deactivate them |
| Microsoft Entra | Map `objectId` to `externalId`, which never changes. Without that, SnapLLM finds the person by the user name or email address. Switch off groups under the mappings. Entra sends changes at intervals, not immediately |

| What the provider reports | In SnapLLM |
|---------------------------|------------|
| Account deactivated | Sessions end, personal keys and batches stop, and signing in is refused |
| Account active again | The person can sign in again. Then personal keys and batches continue |
| Account deleted | Sessions end, personal keys and batches stop until a sign-in works again. The provider refuses it |
| Account created or changed | Nothing. Who may sign in, and as what, is only decided by the settings above |

- **SCIM only takes access away.** The token cannot give anybody access or a role, and works for nothing else. Whoever has it can
  see the reported accounts, and can end the access of people. Make a new token if it may have leaked; the old one ends at once.
- **Named keys are not affected,** since they belong to no person. Delete those of somebody who leaves yourself.
- **How a person is found:** by the permanent id (`externalId` is the same as `sub` or `oid` of the sign-in), otherwise by the
  user name, or by an email address that the provider has confirmed. Once found, the account stays connected, also if it is
  renamed. Use the permanent id if people can change their user name themselves.
- **Check the list of people.** It says *No account reported* for those whose account SnapLLM has not found. Nothing happens in
  SnapLLM when they leave.
- **Another provider address** in the settings turns SCIM off and forgets the accounts. Make a new token then.
- SnapLLM keeps the name, user name, email addresses and id of each reported account in `sign_on.json`, up to 10,000 and
  8 MB in all. Limit the
  provider to the people who use SnapLLM. **Turn off** deletes them.
- The [audit log](#audit-log) has `scim.access_ended` and `scim.access_restored`. Blocking by hand is separate, and stays.

The endpoints are `/Users`, `/ServiceProviderConfig`, `/ResourceTypes` and `/Schemas` below `/scim/v2`, as RFC 7644 describes.
Filters compare with `eq`, joined with `and`. Sorting, bulk requests and groups are not supported.

| Method | Endpoint | Description |
|--------|----------|-------------|
| POST | `/api/v1/sign-on/scim` | Make a token. The one before ends (admin) |
| DELETE | `/api/v1/sign-on/scim` | Stop, and forget the accounts (admin) |

### Personal API Keys

People who sign in can make their own keys, for example for an editor or a script. They are off at first. An admin allows
them with **Personal API keys** on the **Single Sign-On** page, or with `personal_key_days` (0 to 365) in
`/api/v1/sign-on`. People then see the page **My API Keys**.

A personal key is another way to be its owner:

- Requests, tokens, costs, documents and batches count for the person. More keys do not give more tokens.
- It only uses models. The key of an admin or operator has the role `user` and the limits of everybody, so a key in an
  editor cannot change the server. For more, an admin makes a [named key](#named-api-keys-and-usage).
- It cannot make, renew or delete keys. That needs a sign-in in the browser.
- It can [end, and be tied to addresses](#keys-that-end-and-where-they-work), like named keys.

**When personal keys stop**

| What happens | The keys |
|--------------|----------|
| The person does not sign in for `personal_key_days` | Stop until the next sign-in |
| The provider lets the person sign in, but the rules do not | Stop until a sign-in works again. Open sessions of the person end too |
| An admin changes who may sign in, the roles or the team | Stop until each owner has signed in again |
| An admin changes the address of the provider | Stop for good, because everybody is a new person then. Delete them on the **API Keys** page |
| The person is blocked, gets the role `viewer`, or the provider reports a deactivated account | Stop until that is changed back |
| Single sign-on or personal keys are switched off | Stop until they are switched on again |
| An admin turns off one key, or it is deleted or has expired | Only this key stops |

[Batches](#batches) that were made with a personal key follow it: they wait while it has stopped, and end when it is deleted.

SnapLLM asks the provider only when somebody signs in. **Without [SCIM](#when-somebody-leaves-scim), somebody who leaves the
company keeps their keys for up to `personal_key_days`.** Block them on the **Single Sign-On** page to end it at once.

Admins see the personal keys of all people on the **API Keys** page. They can turn them on or off and delete them, but not
renew them, since they could then act in the name of somebody else. Nothing is kept of a deleted personal key except its
entries in the [audit log](#audit-log), as `personal_key.create`, `personal_key.renew` and `personal_key.delete`.

| Method | Endpoint | Description |
|--------|----------|-------------|
| GET, POST | `/api/v1/me/keys` | List your keys, or create one: `name`, `expires_at`, `allowed_networks` |
| POST | `/api/v1/me/keys/{id}/renew` | Get a new secret: `keep_old_seconds`, `expires_at` |
| DELETE | `/api/v1/me/keys/{id}` | Delete a key |

These endpoints work only with the session of the browser. A person can have 10 keys and make 20 changes per minute.

### Monitoring

`GET /api/v1/metrics` returns counters for [Prometheus](https://prometheus.io). Create a
key with the role `viewer` for it. [docs/monitoring](docs/monitoring) has a configuration
and alerts to start from.

| Metric | Meaning |
|--------|---------|
| `snapllm_http_requests_total` | Requests by `method`, `endpoint` and `status` |
| `snapllm_errors_total` | Requests to models that failed, without refused ones |
| `snapllm_first_token_seconds`, `snapllm_chat_seconds` | Histograms by `model`: time to the first token, and for the whole reply. Waiting for a free place is not included |
| `snapllm_inferences_active`, `_waiting`, `_limit` | Requests that local models work on, that wait, and the maximum |
| `snapllm_model_requests_total`, `_input_tokens_total`, `_cached_tokens_total`, `_output_tokens_total`, `_cost_dollars_total` | Use by `model` |
| `snapllm_model_in_progress`, `snapllm_model_loaded` | Current state by `model` |
| `snapllm_gpu_memory_bytes` | Memory by `gpu`, `name` and `state` (`free` or `used`). Missing without a GPU, if the GPU does not tell, and with CUDA and ROCm until a model is loaded. On a Mac, only SnapLLM itself is counted |
| `snapllm_server_up`, `_paused`, `_chats` | Connected servers, by `server` |
| `snapllm_provider_month_cost_dollars`, `_budget_dollars` | Cloud providers, by `server` |
| `snapllm_team_month_tokens`, `_token_limit`, `_cost_dollars`, `_budget_dollars` | Use and limits of [teams](#teams) this month, by `team` |
| `snapllm_guardrail_findings_total` | Masked values and refused requests of the [guardrails](#guardrails), by `rule` and `action` |
| `snapllm_saved_reply_requests_total`, `_tokens_total`, `_cost_dollars_total`, `_bytes` | [Saved answers](#saved-answers): requests by `result` (`hit` or `miss`), what they saved, and their memory |
| `snapllm_build_info`, `snapllm_uptime_seconds` | Version, and time since the start |

Counters start at 0 when the server starts, which Prometheus expects. They contain no
prompts and no names of API keys; use `/api/v1/usage` for the use per key. `/health` needs
no key and only tells whether the server runs.

### Traces

A trace shows for one request how long it took, which models were tried, and why the first one did not
answer. SnapLLM sends traces to every tool that reads [OpenTelemetry](https://opentelemetry.io) over HTTP
with JSON (OTLP/HTTP), such as Jaeger, Grafana Tempo or the OpenTelemetry Collector. Set it up on the page
**Metrics**, or:

```bash
curl -X POST http://localhost:6930/api/v1/traces \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"enabled": true, "url": "http://localhost:4318"}'
```

```mermaid
sequenceDiagram
    participant App
    participant Snap as SnapLLM
    participant Other as Connected server
    participant Tool as Monitoring tool
    App->>Snap: Chat, with or without traceparent
    Snap->>Other: Chat with traceparent
    Other-->>Snap: Reply
    Snap-->>App: Reply
    Note over Snap: Every 5 seconds, away from the requests
    Snap->>Tool: POST /v1/traces
```

| Field | Meaning |
|-------|---------|
| `enabled` | Off at first |
| `url` | `/v1/traces` is added if there is no path. It cannot have a `?`: enter keys as headers. The port is usually 4318; 4317 is for gRPC, which SnapLLM does not use |
| `percent` | How many of 100 requests are recorded, 1 to 100. 100 if left out |
| `headers` | For tools that need a key, such as `{"Authorization": "Bearer ..."}`. At most 10, stored encrypted. Only their names are shown. Needed again when the address changes to another server |

- **Each request to a model** is a span such as `POST /v1/chat/completions` with the status, the request ID, and
  the IDs of the API key and team. Each model that was tried is a span below it, such as `chat qwen3`, with
  tokens, costs, the time to the first token (for streams) and the kind of error. The names follow the
  [conventions for AI models](https://github.com/open-telemetry/semantic-conventions-genai), which can still change.
- **Not in a trace:** prompts, replies, API keys, texts of errors, and addresses of clients. Requests with a wrong key
  are not recorded. Names of models and servers are in it, and **they leave your network** if the tool is outside.
- **Across programs:** if an app sends the header [`traceparent`](https://www.w3.org/TR/trace-context/), the request
  becomes part of its trace, and the app decides whether it is recorded, not `percent`. SnapLLM sends the header
  on to connected servers, but not to cloud providers.
- **If the tool is away,** requests do not wait. Up to 2,000 traces are kept in memory and tried again after 5
  seconds, then less often, up to every 2 minutes, or as long as the tool asks for, at most 5 minutes. When there are
  more, or more than 20,000 spans, the oldest are lost. A stop sends up to
  200 that are left, if the tool answers at once.
- **`GET /api/v1/traces`** shows how many were sent, wait or were lost, and the last `problem`.
  **`POST /api/v1/traces/test`** sends a test.
- Outside your network, `https://` is needed. Environment variables such as `OTEL_EXPORTER_OTLP_ENDPOINT` are not
  used, because they are often set for other programs.

### Guardrails

Guardrails look for secrets and personal data in a request before a model gets it. Only admins can see and
change them, on the page **Guardrails** or here:

```bash
curl -X POST http://localhost:6930/api/v1/guardrails \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"applies_to": "cloud", "rules": {"secrets": "mask", "cards": "block", "words": "mask"}, "words": ["Project Falcon"]}'
```

| Rule | Finds |
|------|-------|
| `secrets` | Keys of well-known services such as OpenAI, Anthropic, GitHub, AWS, Google, Slack and Stripe, SnapLLM keys, private keys, JSON Web Tokens, and passwords in addresses such as `postgres://user:password@host` |
| `cards` | Payment card numbers with a valid check digit |
| `ibans` | Bank account numbers (IBAN) with the right length and a valid check number |
| `us_ssn` | US social security numbers, written as 123-45-6789 |
| `emails` | Email addresses |
| `words` | Up to 200 words and phrases of your own, in capital or small letters |

Each rule is `off`, `mask` or `block`; all are off at first. `mask` replaces a value with a text such as
`[email address 1 removed]`. The same value has the same number in the whole request. `block` refuses the
request with status 400 and names the kind of data, not the value. Only what a request has is changed.

| `applies_to` | Models |
|--------------|--------|
| `cloud` | Models of cloud providers. Another server in your network gets the full text, and is told not to pass it on to the cloud |
| `servers` | All models on other servers |
| `all` | Also models on this server. This includes contexts, documents, and prompts for pictures |

- **Everything in a request is checked:** all messages, system prompts, tools with their arguments and
  results, embeddings and ranking. A value that a JSON schema or a required tool call
  would make the model write always refuses the request. The parts of a document are checked together.
- **Routes** go on to the next model if one may not get the request. With a local model at the end, a chat
  with a card number is answered there.
- **`POST /api/v1/guardrails/test`** with a `text` shows what a model in the cloud would get. No model sees it.
- **Metrics** count masked values and refused requests: `snapllm_guardrail_findings_total`. The values
  are not stored or logged. Your own words are in `guardrails.json`, which only the server can read, and not
  in the audit log.
- If `guardrails.json` cannot be read, nothing is sent to other servers until it is repaired.
- **Speed:** a request with 32 KB of text takes 0.7 ms longer (all rules on, 20 words, Apple M6, December 2026).

**Guardrails help against mistakes. They do not find everything:** not names, phone numbers or most passwords,
not values that somebody hides on purpose, and not values that are split over several messages. They do not
check pictures, recordings, replies of models, or contexts that were read before the rules were turned on. Collections keep the
full text of documents; only what a model gets of them is checked.

### Alerts

SnapLLM looks for problems every 30 seconds. It shows them on the **Alerts** page and sends them
to webhooks. Only admins can see and change this.

```bash
curl -X POST http://localhost:6930/api/v1/alerts/webhooks \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"name": "Ops", "url": "https://hooks.slack.com/services/...", "format": "slack"}'
```

| Topic | Type | When |
|-------|------|------|
| `limits` | `limit.warning` | 80% of a token limit or cloud budget is used. `POST /api/v1/alerts` with `warn_at_percent` changes this |
| `limits` | `limit.refused` | This much is used, and a chat with a cloud model was refused because it could cost more than the rest |
| `limits` | `limit.reached` | All of it is used |
| `limits` | `key.more` | More than 20 other keys end at the same time |
| `limits` | `key.expiring`, `key.expired` | An API key ends within a week or a day, or has ended |
| `limits` | `limit.more` | More than 20 at once: how many others there are |
| `servers` | `server.offline`, `server.online` | A connected server has not answered for a minute, or answers again |
| `errors` | `requests.failing` | 10 requests to models failed within 10 minutes. Refused requests and full queues do not count. At most once per hour |
| `security` | `access.many_wrong_keys` | An address sent more than 20 wrong API keys in a minute. At most once in 10 minutes |
| `servers` | `certificate.expiring`, `certificate.expired` | The [certificate](#https) of SnapLLM expires within 14 or 2 days, or has expired. Later if it only lasts for weeks |
| `security` | `audit.not_forwarded`, `audit.forwarded` | [Copies of the audit log](#copies-in-another-place) could not be sent for 5 minutes, or are sent again |
| `security` | `access.key_from_wrong_address` | An API key was used from an address where it is not allowed. At most once an hour for each key |

```mermaid
sequenceDiagram
    participant Snap as SnapLLM
    participant Hook as Webhook
    Snap->>Snap: Look at limits, servers and errors
    Note over Snap: Only what is new since the last look
    Snap->>Hook: POST with a signature
    alt Answer 2xx
        Hook-->>Snap: Done
    else No answer, 408, 429 or 5xx
        Snap->>Hook: Again after 10 s, 30 s, 2 min, 10 min, then every 30 min
    end
```

- **Limits** are those of API keys, [teams](#teams), people who sign in, and cloud providers. Each is
  reported once per day or month, also after a restart.
- **Cloud providers** are only checked every 10 minutes, or 30 seconds after a chat that got no answer.
- **`format`** is `json` (if left out), `slack`, `discord` or `microsoft_teams`. For Microsoft Teams,
  use the address of a Teams workflow that posts to a channel when it gets a webhook request.
- **`topics`** chooses what a webhook gets; without it, everything.
- **`POST /api/v1/alerts/webhooks/{id}/test`** sends a test and returns the `problem`, if there is one.
- An alert is tried for 24 hours, so it can arrive twice or late. Up to 100 wait for each webhook, only
  in memory: a restart loses them. The Alerts page still shows the latest 50.
- Alerts contain names of API keys, teams and servers, email addresses of people who are near their
  limit, and the address that sent wrong keys. They never contain prompts, replies or keys. **Messages
  leave your network** if the webhook is outside, also while cloud providers are off.

Messages with the format `json` follow [Standard Webhooks](https://www.standardwebhooks.com), which has
libraries for many languages:

```json
{"type": "limit.warning", "timestamp": "2026-12-28T17:53:47Z", "data": {
  "message": "The team 'Support' used 80% of its cloud budget for this month: $40.00 of $50.00.",
  "scope": "team", "id": "team_1a2b3c4d5e6f7a8b", "name": "Support", "unit": "usd",
  "period": "month", "period_start": "2026-12-01", "used": 40.0, "limit": 50.0, "percent": 80}}
```

Check the signature, so that nobody else can send you alerts. The key is `signing_secret`, which is
shown once when the webhook is created. `new_signing_secret: true` replaces it.

```python
import base64, hashlib, hmac, time

def is_from_snapllm(headers, body: bytes, secret: str) -> bool:
    sent = headers["webhook-timestamp"]
    text = f"{headers['webhook-id']}.{sent}.".encode() + body
    key = base64.b64decode(secret.removeprefix("whsec_"))
    expected = "v1," + base64.b64encode(hmac.new(key, text, hashlib.sha256).digest()).decode()
    return abs(time.time() - int(sent)) < 300 and hmac.compare_digest(headers["webhook-signature"], expected)
```

The same `webhook-id` means the same alert. **Safety:** addresses often contain a secret, so they are
stored encrypted, and only their host is shown and recorded. Outside your network, `https://` is needed.
Redirects are not followed, and link-local and cloud metadata addresses are refused.

### Audit Log

The server records who changed what: settings, API keys, routes, loaded models,
contexts, single sign-on and restarts, also when the change was refused. So is who signs in
and out, and who used which tool. Wrong API keys are recorded
too: the first one from an address in each minute, and when there are too many.

```bash
curl "http://localhost:6930/api/v1/audit?limit=50" \
  -H "Authorization: Bearer $SNAPLLM_API_KEY"
```

```json
{"status": "success", "entries": [{
  "time": "2026-01-30T09:12:44Z", "action": "key.create", "target": "Website chatbot",
  "actor": "admin", "actor_name": "Admin", "address": "127.0.0.1",
  "request_id": "req_5f0c...", "status": 201}]}
```

- Newest first; `limit` is 1 to 1000, by default 100. It needs the role `viewer` or higher.
- The web UI shows it on the **Audit Log** page.
- **Search** with `text` (person, target, address or request id), `action` (`key.create`, or `key` for all that begin with
  `key.`), `result` (`done`, `refused` or `failed`), and `from` and `to` (days in UTC such as `2026-01-31`, or
  times such as `2026-01-31T08:00:00Z`).
- **Export** with `format=csv`. Without `limit` it has all entries that fit.
- A `status` of 400 or above means that the change was refused.
- For teams, the limits that were sent are part of `target`. For single sign-on, `target` has
  the role, team, limits and rules.
- Behind a proxy, `address` is the address of the proxy.
- The log is kept in `audit.log` next to the config file, one JSON object per line. At
  5 MB a new file is started, and the four before it are kept. It contains no keys,
  prompts or replies.
- **Everyday use is a log of its own,** `tool_calls.log`, so that nobody without the role `admin` can push out the entries about
  changes. It has used tools, wrong keys, refused requests, and what people do with their own documents, keys and sessions. The page and the API show both.
  Times have whole seconds, so entries of the two logs from the same second may not be in their exact order.
- **In `tool_calls.log`, one person or key gets at most 20 refused requests and 120 changes per minute,** and wrong keys
  100 for all addresses together. After that comes one entry `access.not_listed`. The requests themselves are answered as always.
- The changes of operators to models and routes are always recorded. To keep that log safe too, each operator can make 60 per minute. More get status 429.

**Has the log been changed?** Each entry has a number and a checksum, made with the
[encryption key](#other-servers) of this computer. **Check for tampering** on the Audit Log page, or this request, looks at all entries:

```bash
curl http://localhost:6930/api/v1/audit/check -H "Authorization: Bearer $SNAPLLM_API_KEY"
```

`intact` is `false` if there are problems, and `null` if the encryption key cannot be read. Each has the number of `entries`, and the time of the last good entry before it (`after`):

| `kind` | Meaning |
|---|---|
| `changed` | Not as SnapLLM wrote it, or cut off by a crash. After a new encryption key, all older entries |
| `missing` | Removed, or not written because the disk was full. After a crash, SnapLLM may not know of the last ones any more |
| `order` | Copied or moved |
| `restarted` | The numbers begin again, so the log before may have been removed |
| `start` | `audit.log.state`, which says where the log begins, is missing or was changed |
| `unprotected` | Without a checksum. An earlier version of SnapLLM or another program wrote it |

- Entries from before this feature are counted as `earlier`. Nobody can tell whether they were changed.
- Do not delete `audit.log.state`, and copy it together with the log.
- **Whoever can read the encryption key can also write entries that look right.** Keep it apart from the log with
  `SNAPLLM_ENCRYPTION_KEY_FILE` if others can open the config folder.
- **Two things need a second place.** Somebody can replace the log as a whole, state included, and it then looks new. And after a
  crash of SnapLLM, the end can be cut off unnoticed. So send [copies](#copies-in-another-place) to another computer, or note `protected_since`
  and `last_number` there: the first must stay the same, and the second must never be smaller. The log of everyday use
  has its own numbers.

#### Copies in Another Place

SnapLLM can send each new entry to a program that collects logs. Whoever changes the log on this computer then cannot hide it there. Set it up on
the page **Audit Log**, or:

```bash
curl -X POST http://localhost:6930/api/v1/audit/forwarding \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"enabled": true, "format": "splunk", "url": "https://splunk.example.com:8088",
       "headers": {"Authorization": "Splunk token-of-the-collector"}}'
```

| `format` | For | Path, if the address has none | Usual header |
|---|---|---|---|
| `opentelemetry` | OpenTelemetry Collector and others with OTLP over HTTP and JSON. Grafana Loki 3 with the path `/otlp/v1/logs` | `/v1/logs` | `Authorization: Bearer ...` |
| `splunk` | HTTP Event Collector of Splunk | `/services/collector/event` | `Authorization: Splunk ...` |
| `elasticsearch` | Elasticsearch, OpenSearch. The path is the index; `/_bulk` is added | `/logs-snapllm-default` | `Authorization: ApiKey ...` |
| `json` | Vector, Fluent Bit, Logstash or your own program. A list of entries | | |

```mermaid
sequenceDiagram
    participant Admin
    participant Snap as SnapLLM
    participant Log as audit.log
    participant Place as Other place
    Admin->>Snap: Change a key
    Snap->>Log: Entry 42, with a checksum
    Snap-->>Admin: Done
    Note over Snap: Within about a second
    Snap->>Place: Entry 42
    Place-->>Snap: Stored
    Snap->>Snap: Write down that 42 has arrived
    Note over Snap,Place: Without an answer: again after 5 seconds,<br/>then less often, up to every 2 minutes
```

- **Nothing is lost while the other place is away** or SnapLLM restarts: entries wait in the log. It keeps five files of 5 MB, and only what is
  older than that is gone. An [alert](#alerts) tells after 5 minutes.
- **An entry can arrive twice,** for example after a broken connection. `log` (`changes` or `tools`), `series` and `number` are then the same. Elasticsearch
  stores it once. **A gap in the numbers** means that entries were changed or removed before they were sent; they count as `lost`.
- **It begins with the next entry** after the setup. For older ones, use `format=csv`. While it is off, entries wait too, and are sent when it is on again.
- **When it is turned off, goes to another address or gets other headers,** the old place gets the entry `audit_forwarding.end` first, with who did it. If the settings were
  changed in the file or restored from a backup, the log has `audit_forwarding.changed_outside` after the next start.
- **Refused:** SnapLLM tries again also after a wrong token (401, 403) or address (404), until the settings are right. Only if the other place accepts some entries
  and refuses others are the refused ones given up, and count as `lost`. Loki, for example, refuses entries that are older than its limit. To find out, SnapLLM may send
  `audit_forwarding.probe`.
- **What is sent:** the same as in the log, with the name of the person or key, the name of this computer, and the version of SnapLLM. No keys, prompts or
  replies. In Elasticsearch, fields have the names of the Elastic Common Schema, such as `event.action` and `user.name`.
- **Headers** are stored encrypted and only their names are shown. They are needed again when the address changes to another server. **Use a token
  that can only add entries,** in Elasticsearch one with the privileges `create_doc` and `auto_configure` for the index: with more rights, somebody on this computer could delete the copies.
- **`GET /api/v1/audit/forwarding`** shows how many were `sent`, are `waiting` or `lost`, and the last `problem`. Prometheus gets the same as
  `snapllm_audit_entries_...`. **`POST /api/v1/audit/forwarding/test`** sends a test.
- **Let the other place notice silence.** Somebody who controls this computer can stop SnapLLM or cut the connection.
- Tested with simulated servers. Reports about real ones are welcome.

After 20 wrong keys in a minute, an address gets status 429 for further wrong keys. A
correct key always works, so nobody can lock out users who share an address.

---

## Model Routes

A route is a name that apps can use in place of a model. To change the model behind it,
change the route; the apps stay as they are. Create routes on the **Routes** page, or
with the admin key:

```bash
curl -X POST http://localhost:6930/api/v1/routes \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"name": "best", "models": ["qwen3-8b", "gemma3-1b"]}'
```

| Setting | Meaning |
|---------|---------|
| `name` | The name apps send as `model`. With `*` at the end it matches every name that starts this way, such as `claude-*` |
| `models` | 1 to 50 model names, first choice first. They need not be loaded yet |
| `mode` | Who answers: `order` (default), `overflow`, `share`, `cheapest`, `fastest` or `split`; see below |
| `shares` | Only with `split`: percent of the new conversations for each model, in the order of `models`. Whole numbers, together 100 |
| `previous_name` | The current name of the route, to rename it |

| Mode | Who answers |
|------|-------------|
| `order` | The first model in the list that works |
| `overflow` | The first model until its server is full, then the next one |
| `share` | The model that already has the conversation in memory, unless its server is full. Otherwise the least busy one |
| `cheapest` | The model with the lowest price for this request, from the prices of your [cloud providers](#cloud-providers). Models of your own cost nothing. Of equal ones, as with `share` |
| `fastest` | The model with the quickest replies lately, unless its server is full |
| `split` | Each model gets its share of the new conversations; see [Trying a New Model](#trying-a-new-model) |

- **Put only models into a `cheapest` or `fastest` route that are good enough for the task.** SnapLLM does not judge
  how good an answer is.
- **`cheapest`** estimates the price from the length of the request and a reply of up to 500 tokens, and chooses the lowest one
  also when that server is full. If a model answered the conversation before, its price for cached input counts. This is an
  estimate, and the bill of the provider can differ. Prices of an own computer, such as electricity, are not known.
- **`fastest`** compares how long a reply of 200 tokens takes, with the wait for its first word. SnapLLM measures each chat
  and forgets the times at a restart. A new model gets one try. One of about 20 new conversations goes to a model that was not
  used for ten minutes, because it may be faster now. After three errors in a row a model comes last until it works again. A conversation stays where it is if that is at most
  half as slow again. Embeddings, ranking and speech are not compared by speed, and go where `share` would send them.
- Routes do not load models. Models that are not loaded are skipped.
- A server is full when it answers as many chats as its `parallel` setting says. For
  models on this computer that is Max Active Inferences in Settings, which they share.
- SnapLLM knows only its own chats, not those that others send to the same server.
- Conversations are recognised for 30 minutes after the last message, by a hash of
  their text. The text itself is not kept for this.
- In `/v1/chat/completions` and `/v1/messages`, if a model fails before it has written
  anything, the next one is tried. Models that could not be reached, were busy or had a
  server error get one more try after a second. If all fail, the error is that of the
  first one. A streamed reply that breaks off is not continued by another model.
- `model` in the reply, and the usage report, name the model that answered.
- A loaded model with the requested name comes before a route. Of several matching
  patterns, the longest is used.
- A named API key that may use a route may use the route's models through it, even if
  it may not use them directly.
- `/v1/models` also lists the routes, except the ones with `*` or without a loaded model.

`GET /api/v1/routes` lists the routes with `active_model`, the model that would answer
a new chat now, and the `usual_cost` and `usual_seconds` of each model, and `DELETE /api/v1/routes/{name}` deletes one. Routes are kept in `routes.json`
next to the server's config file.

---

### Trying a New Model

With the mode `split` (**By percent** on the **Routes** page), you try a new model with a small part of the real
traffic before you switch:

```bash
curl -X POST http://localhost:6930/api/v1/routes \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"name": "support", "models": ["qwen3-8b", "qwen3.5-9b"], "mode": "split", "shares": [90, 10]}'
```

`model` in each reply names the model that answered. The **Usage** page shows the requests, tokens and cost of each model, and the
**Routes** page how fast it is. Then raise its share step by step, or set it to 0.

- **Shares count new conversations, not messages.** A conversation stays with the model that began it, and longer
  conversations make more requests. Shares are spread evenly: of ten new conversations, about one goes to a share of 10%.
- **A conversation is recognised by its questions, visible replies and tool calls,** for 30 minutes after the last message and until a
  restart. System messages and tools may change. After that time, or if an app changes earlier messages, the next message may
  go to another model. SnapLLM remembers about the latest 50,000 chats.
- **Conversations that are already running** when you change the mode to `split` stay with their model, if it has a share.
- **A model with 0% answers only if the others cannot.** Conversations that it began move to another model with their next message.
- **If a model fails,** another one answers, the one with the largest share first. While a server is paused after errors, its share
  goes to the others in proportion. The same happens with models that are not loaded, or that a key may not use.
- **A full server still gets its share,** and chats wait there. Use `share` if load matters more than exact parts.
- **[Saved answers](#saved-answers)** come only from the model whose turn it is. In other modes, a saved answer of any model of the route
  will do.
- Requests without a conversation, such as `/v1/completions`, ranking and speech, are split one by one. For completions in an editor, `share` is
  the better mode: it stays with a model while you type.

## Other Servers

SnapLLM can pass chats on to other programs that run models: vLLM, SGLang, Ollama, a
second SnapLLM, or anything else with the OpenAI endpoints `/v1/models` and
`/v1/chat/completions`. Connect them on the **Servers** page, or:

```bash
curl -X POST http://localhost:6930/api/v1/servers \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"name": "gpu-box", "url": "http://192.168.1.20:8000", "api_key": "key-of-that-server"}'
```

A model of this server is then called `gpu-box/its-name`. Use that name in
`/v1/chat/completions`, `/v1/messages`, `/v1/embeddings`, `/v1/rerank`, [`/v1/audio`](#speech-api),
[routes](#model-routes) and the allowed models
of an API key. A route with `gpu-box/big-model` first and a loaded model second keeps
working when the other computer is off.

- **Limits and usage** count as for loaded models. If a server does not report tokens,
  they are estimated.
- **Privacy:** a chat leaves this computer only if the request names a model of another
  server or a route with one. API keys without a list of allowed models can use them.
- **Tools:** SnapLLM describes them to the model and reads the calls from the reply, as
  for loaded models. The other server gets them as text and needs no tool settings.
- **Settings** such as `temperature` are passed on only if the request has them.
  Otherwise the server's own defaults apply.
- **Pictures** in chats are passed on. If a model cannot see them, its server says so, and a route tries the next one.
- **Not supported yet:** creating pictures, `/api/v1/generate`, batches and contexts on other
  servers.

`parallel` is the number of chats a server can answer at the same time, 8 if left out.
Routes with the mode `share` or `overflow` use it to decide who gets the next chat. It is
not a hard limit: if all servers are full, chats are still sent.

After three failed chats in a row, routes prefer other servers for 30 seconds, and up to
5 minutes if it goes on. A server that says it is busy is left alone for as long as it
asks, at most a minute. If no other server is left, it is used anyway.

Every 30 seconds SnapLLM asks each server for its models. A server that cannot be
reached is skipped until it answers again. `POST /api/v1/servers/{name}/check` asks at
once, `GET /api/v1/servers` lists the servers, and `DELETE /api/v1/servers/{name}`
removes one. To change a server, send it again without `api_key` to keep the saved
key; a new address needs the key again. Use `previous_name` to rename it.

**Addresses:** `http://` works for this computer and private networks, including VPNs
such as Tailscale. Chats and keys are not encrypted on `http://`, so use it only in a
network you trust. Servers on the internet need `https://`. The downloads and Docker images
support it; [your own build](#https-in-your-own-build) needs OpenSSL 3. In Docker, a server on
the same computer is at `http://host.docker.internal:<port>`, not `localhost`. Public
internet addresses must be connected as [cloud providers](#cloud-providers).

**Stored keys:** the servers are stored in `servers.json` next to the config file. Their
API keys are encrypted with the key in `encryption_key` in the same folder, which SnapLLM
creates and only its owner can read. This protects the keys if `servers.json` is copied or
shared on its own, but not from someone who can read the whole folder. To keep the
encryption key elsewhere, for example as a Docker secret, create it and name its file:

```bash
openssl rand -hex 32 > /safe/place/snapllm_key
chmod 600 /safe/place/snapllm_key
export SNAPLLM_ENCRYPTION_KEY_FILE=/safe/place/snapllm_key
```

Set it before the first start: the [audit log](#audit-log) uses the key from its first entry. With another or a lost encryption key, enter the API
keys of the servers again. Files of earlier builds with readable keys are encrypted at the
first start.

**Slow servers:** `timeout_seconds` is how long a server may stay silent, and other signs of life without text do not count.
Checks take at most 15 seconds. When the client has gone, the request to the other server ends too. If an error message of
a server repeats your API key, SnapLLM shows `***` instead.

## Cloud Providers

SnapLLM can also use paid models of providers with an OpenAI-compatible API, such as
OpenAI, OpenRouter, Mistral, Groq, Together or Anthropic. **This is off by default, and no
provider is contacted until you allow it.** Three things are needed:

1. Switch on **Allow Cloud Providers** in Settings (`cloud_providers` in
   `POST /api/v1/config`).
2. Connect the provider on the **Servers** page, and choose its models and their prices.
3. Allow cloud providers for each named API key that may use them (`allow_cloud`). The
   admin key may always use them.

```bash
curl -X POST http://localhost:6930/api/v1/servers \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"name": "openrouter", "url": "https://openrouter.ai/api/v1", "cloud": true,
       "api_key": "key-of-your-account", "monthly_budget": 20,
       "cloud_models": [{"name": "maker/model", "input_price": 0.3,
                         "cached_price": 0.03, "output_price": 1.2}]}'
```

The model is then called `openrouter/maker/model`, in chats and in routes. A route can
have a local model first and a cloud model as reserve.

- **Prices** are in US dollars per million tokens. Copy them from the provider's price
  list. Without `cached_price`, cached input costs as much as other input. OpenRouter
  reports its prices, so the Servers page fills them in; they are not updated later.
- **Only chosen models** can be used. `offered_models` in `GET /api/v1/servers` lists what
  the provider has.
- **Budgets** are per calendar month, for a provider (`monthly_budget`) and for an API key
  (`cost_per_month`). Before a chat starts, its highest likely cost is set aside. If that
  does not fit, the answer is 429, or the next model of the route is used. A lower
  `max_tokens` sets less aside.
- **Costs are calculated** from your prices and the reported tokens, and estimated if the
  provider reports none. The provider's bill decides, so also set a limit in your account
  there.
- **Renaming a provider** starts its monthly count again, because usage is kept by name.
- **What is sent:** the messages, the model name, the token limit, `temperature` and
  `top_p`. Names of API keys and of your computers are not sent.
- **https is needed.** The downloads and Docker images support it;
  [your own build](#https-in-your-own-build) needs OpenSSL 3.

### Chats That Must Not Leave the Network

A named API key without `allow_cloud` cannot reach a provider, whatever model or route it
names; a route then uses only its other models. With any key, the header
`X-SnapLLM-Local-Only: 1` does the same for one request. SnapLLM passes it on to other
SnapLLM servers. A server of another kind in your network could itself forward chats to
the internet, and SnapLLM cannot detect that.

## Backup and Restore

A backup is one file with the settings, named API keys, routes, servers and tool servers with their keys,
single sign-on, webhooks, the addresses for traces and copies of the audit log, usage, and the key for documents and contexts. It is encrypted with a passphrase of at least 12 characters. **Without the
passphrase it cannot be opened by anyone.** Create and restore backups in Settings, or:

```bash
snapllm --backup snapllm.snapbackup     # Asks for a passphrase
snapllm --restore snapllm.snapbackup    # Takes effect when the server starts again
```

In scripts, pass the passphrase on standard input: `snapllm --backup FILE < passphrase.txt`.
Over HTTP, with the admin key:

```bash
curl -X POST http://localhost:6930/api/v1/backup \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"passphrase": "several random words"}' -o snapllm.snapbackup
```

`POST /api/v1/backup/check` with `backup` (the text of the file) and `passphrase` shows
what is in a backup. `POST /api/v1/backup/restore` restores it; `parts` can limit it to
some of `settings`, `keys`, `routes`, `servers`, `sign_on`, `usage`, `alerts`, `guardrails`, `traces`, `audit_forwarding` and `document_keys`.

- **Not in a backup:** models, contexts, documents, the audit log, the admin API key and the
  encryption key.
- **Documents and contexts:** the backup has only their key, because they can be large. Also copy
  the folders `documents` and `contexts` of the workspace, with any program; their files are
  encrypted. On another computer, put the folders in its workspace, restore the backup, and
  restart. Restoring adds the key, so documents that are there already can still be read.
- **Kept when restoring:** the address, port and folders of the computer, so a backup also
  works on another one.
- **Deleted and renewed keys:** named API keys that were deleted after the backup work again if you
  restore `keys`. Keys that were renewed since then have their old secret again, and an end or allowed addresses
  that were set since then are gone. If a key leaked, renew it once more after restoring.
- **Blocked people:** `sign_on` also brings back the list of people as it was, so someone who
  was blocked after the backup may sign in again.
- **Checked first:** a backup that is damaged or that this version cannot read replaces
  nothing. The restore happens when the server starts, before it reads its files. If it is
  interrupted, the next start continues it.
- **Going back:** the replaced files are kept in `before-restore-<time>` next to the config
  file. To undo a restore, stop SnapLLM and copy them back. Delete the folder when you no
  longer need it.

Before you update SnapLLM or go back to an older version, read
[Upgrading and going back](docs/UPGRADING.md).

## Several Chats at the Same Time

Chats with the same loaded model are computed together, which is much faster than one
after the other. Two values in Settings, or in `runtime` of `POST /api/v1/config`, control
this:

| Setting | Default | Meaning |
|---|---|---|
| `parallel_chats` | 4 | Chats with a model that are answered at the same time, 1 to 16 |
| `batch_parallel` | 2 | Requests of [batches](#batches) that are answered at the same time, 1 to 32 |
| `chat_memory` | 1 | Conversations of full size (`chat_context_size`) that fit into memory, 1 to 16 |

All conversations with a model share this memory. A chat needs room for its prompt and
`max_tokens`, and waits until there is enough. If chats wait too long, lower `max_tokens`
or raise `chat_memory`, which uses more GPU memory. If the config file has no
`chat_memory`, it is the number of inference slots (`max_active_inferences`).

Finished conversations stay in memory until the room is needed, so a follow-up only reads
the new message. A conversation is reused only by the API key that started it. Without
API keys, or with the admin key, all chats count as the same person's.

Hybrid and recurrent models, such as Qwen3.5, Qwen4, LFM2 and Mamba, keep one state for the whole
text, which cannot go back to any point. For these, SnapLLM keeps up to three bookmarks per
conversation: shortly before each of the last two replies, and where chats with the same beginning
differ. The next message goes on from the closest one. Chats share the same system prompt from the
third one on, because the second shows where they differ. Bookmarks use the places of finished
conversations, so fewer of those stay in memory than with other models: about 4 instead of 12.

The same question can now and then get a slightly different reply, even with `temperature`
0, because results are rounded differently depending on what is computed together.

### Saved Answers

Programs often send exactly the same request again, for example in tests or when many users press the
same button. SnapLLM can then send the answer of the first time, without a model. It is off at first.
Switch it on in Settings with "Reuse Answers to the Same Request", or here:

```bash
curl -X POST http://localhost:6930/api/v1/config \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"runtime": {"save_replies": true, "saved_replies_minutes": 60, "saved_replies_mb": 64}}'
```

This is for `/v1/chat/completions`, `/v1/completions`, `/v1/responses` and `/v1/messages`, also as streams.

- **The same request** means the same API key, model, messages, tools and settings. One other letter
  makes it a new one. With documents, the passages that were found have to be the same too.
- **A saved answer repeats itself,** also with a high `temperature`. For a new one, send the header
  `Cache-Control: no-cache`; it takes the place of the saved one. "Answer again" in the chat does this.
  With `no-store`, SnapLLM neither uses nor keeps an answer.
- **How to see it:** the reply has `"saved_reply": true` in `/v1/chat/completions`, and the header
  `X-SnapLLM-Saved-Reply: true` in all three if it is not a stream. The tokens in `usage` are those of the first time.
- **Limits:** a saved answer counts as a request, but not as tokens or costs. Whoever has used up a limit for requests
  or tokens gets no saved answers either. With a used-up budget they still work, because they cost nothing.
- **Routes** look for a saved answer of any of their models first, also if that model is busy or paused.
- **Guardrails** and permissions are checked first. What is refused now is also not given from memory.
- **Memory only:** answers are not written to the disk, and a restart deletes them. When the memory is full, those
  that were not used for the longest time go first. One answer may use an eighth of it, and at most 1 MB.
- **Deleted early** when a model with this name is loaded or unloaded, the chat memory precision changes, or a connected server is changed or removed.
  If a connected server exchanges a model itself, old answers stay until their time is over.
- **Not saved:** errors, empty answers, streams that the app did not read to the end, and answers that a provider's
  filter ended.
- `GET /api/v1/saved-replies` shows requests, tokens and costs that were saved since the start, and `DELETE` empties
  the memory (admin key).

A connected SnapLLM has saved answers of its own. It sees only the key that you entered for it, so people who use
the same connection share them there. The wish for a new answer is passed on.

### Writing Repeated Text Faster

Many answers repeat a part of the conversation: changed code, quotes from a document, or JSON with
the same fields again and again. SnapLLM looks up what came after the same words before, and lets
the model check up to 32 of these tokens in one step. What the model would not have written is taken
back, so a guess never decides what the answer says. This is known as speculative decoding with
prompt lookup. It needs no second model, and extra memory only for the hybrid models below.

- It is on by default, for `/v1/chat/completions` and `/v1/messages`. Switch it off in Settings with
  "Write Repeated Text Faster", or with `guess_ahead` in `runtime` of `POST /api/v1/config`.
- Answers that repeat nothing are written as fast as before: after wrong guesses, SnapLLM waits up to
  64 tokens before the next one. Chats at the same time share the 32 tokens.
- Tokens are counted as before, and wrong guesses are not counted.
- Hybrid models keep one state for the whole conversation and cannot simply take tokens back. For
  Qwen3.5 and Qwen4, SnapLLM sets up memory to go back up to 8 tokens, so it checks at most 8 per
  step. This takes about 100 MB with Qwen3.5 0.8B and 2B. When nothing repeats, one chat was up to 3%
  slower and four chats at once 5 to 7%. Switching the setting off avoids both from the next chat on.
- Other hybrid models, and recurrent ones such as Mamba, write one token at a time, as before.

Images, ingested contexts, `/api/v1/generate`, batches and vision run one at a time, or as
many as `max_active_inferences` allows. All chats with a model together count as one.

---

## OpenAI-Compatible API

### Chat Completions

```
POST /v1/chat/completions
```

#### Request

```json
{
  "model": "your-model-name",
  "messages": [
    {"role": "system", "content": "You are a helpful assistant."},
    {"role": "user", "content": "What is machine learning?"}
  ],
  "max_tokens": 512,
  "temperature": 0.7,
  "top_p": 0.9,
  "stream": false
}
```

#### Parameters

| Parameter | Type | Required | Default | Description |
|-----------|------|----------|---------|-------------|
| `model` | string | Yes | - | Model ID to use |
| `messages` | array | Yes | - | Array of message objects |
| `max_completion_tokens` | integer | No | 2000 | Maximum tokens to generate, including reasoning |
| `max_tokens` | integer | No | 2000 | Older name for `max_completion_tokens`, which wins if both are sent |
| `temperature` | float | No | 0.8 | Sampling temperature (0-2) |
| `top_p` | float | No | 0.95 | Nucleus sampling threshold |
| `stream` | boolean | No | false | Send the reply while it is written |
| `stop` | string or array | No | - | End the answer before any of these texts, at most 64. Reasoning and tool calls are not searched |
| `tools` | array | No | - | Functions the model may call, at most 64 |
| `tool_choice` | string or object | No | `auto` | `auto`, `none`, `required`, or one function |
| `parallel_tool_calls` | boolean | No | true | Allow several calls in one reply |
| `response_format` | object | No | - | Make sure that the answer is JSON, see [below](#json-answers) |

Message `content` can be a string or an array of parts: text, and [pictures](#pictures-in-chats) for models that can
see.

#### JSON Answers

With `response_format`, the model can only write text that fits. It is not just asked to.

```json
{
  "model": "your-model-name",
  "messages": [{"role": "user", "content": "Anna is 31 and lives in Rome."}],
  "response_format": {
    "type": "json_schema",
    "json_schema": {
      "name": "person",
      "strict": true,
      "schema": {
        "type": "object",
        "properties": {"name": {"type": "string"}, "age": {"type": "integer"}},
        "required": ["name", "age"],
        "additionalProperties": false
      }
    }
  }
}
```

- `{"type": "json_object"}` allows any JSON object.
- The form is guaranteed, not the content: a model can still write a wrong age.
- Check `finish_reason`: if it is `length`, the answer was cut off and is not complete JSON.
- The model answers without reasoning first. If you want it to explain, make that the first
  property. Properties are written in the order of the schema.
- Guaranteed are types, `properties`, `required`, `enum`, `const`, `items`, `anyOf`, `$ref` inside
  the schema, lengths up to 1000, and the formats `date`, `time`, `date-time` and `uuid`.
  Properties that the schema does not name are never written.
- Other rules, such as `pattern` or `minimum`: with `"strict": true` the request is refused with
  status 400. Without it, the model only reads them.
- Limits: 64 KB, 1000 parts, 32 levels, 100 properties in an object, 250 choices. Objects that can
  contain themselves must differ in their first property, for example by a `const`.
- With `tools`, the model either calls a tool or writes such an answer.
- For models on other servers the setting is passed on, and the result is up to that server.
  With `tools` it is not passed on; the model is only asked.

`"tool_choice": "required"` works the same way: a local model always calls one of the tools, with
arguments that fit their `parameters`. Rules that cannot be guaranteed are only shown to the model.

In the Anthropic API, use `output_config.format`, and `tool_choice` with the type `any` or `tool`.

#### Response

```json
{
  "id": "chatcmpl-abc123def456",
  "object": "chat.completion",
  "created": 1706123456,
  "model": "your-model-name",
  "choices": [
    {
      "index": 0,
      "message": {
        "role": "assistant",
        "content": "Machine learning is a subset of artificial intelligence..."
      },
      "finish_reason": "stop"
    }
  ],
  "usage": {
    "prompt_tokens": 25,
    "completion_tokens": 150,
    "total_tokens": 175,
    "tokens_per_second": 65.5
  }
}
```

### Tool Calling with the OpenAI API

Here, your program runs its own tools. For tools that are shared by many people and programs, see
[Tools from MCP Servers](#tools-from-mcp-servers).

Works with the OpenAI SDKs and apps built on them:

```python
tools = [{
    "type": "function",
    "function": {
        "name": "get_weather",
        "description": "Current weather of a city",
        "parameters": {
            "type": "object",
            "properties": {"city": {"type": "string"}},
            "required": ["city"]
        }
    }
}]
messages = [{"role": "user", "content": "What is the weather in Oslo?"}]
reply = client.chat.completions.create(model="qwen3-8b", messages=messages, tools=tools)

message = reply.choices[0].message
if message.tool_calls:                      # finish_reason is "tool_calls"
    messages.append(message)
    for call in message.tool_calls:
        arguments = json.loads(call.function.arguments)
        messages.append({"role": "tool", "tool_call_id": call.id,
                         "content": get_weather(**arguments)})
    reply = client.chat.completions.create(model="qwen3-8b", messages=messages, tools=tools)
```

- Whether a tool is called is up to the model. `required`, or naming a function, tells
  it to call one but cannot force it, so check `tool_calls`. Small models often fail.
- Arguments are always a JSON object, but are not checked against `parameters`.
- With `"stream": true`, each call arrives complete in one chunk.
- With `tools`, reasoning is returned as `reasoning_content`, apart from `content`. To
  turn it off, send `"chat_template_kwargs": {"enable_thinking": false}`.
- The old `functions` and `function_call` fields are not supported.

### Responses API

`/v1/responses` is the newer chat format of OpenAI, which its SDKs and some apps prefer. It works
with the same models, routes, keys, limits and budgets as `/v1/chat/completions`.

```python
response = client.responses.create(
    model="your-model-name",
    instructions="Answer in one sentence.",
    input="What is the capital of Austria?",
)
print(response.output_text)
```

Streaming, function tools, `text.format` with a JSON schema, and the helpers `responses.stream()` and
`responses.parse()` of the Python SDK work. The reasoning of a model is an item of its own, before
the answer. `"reasoning": {"effort": "none"}` or `"minimal"` switches it off; other values make no
difference to local models.

**What is different from OpenAI**

- **Chats are not stored.** Send the whole conversation in `input` with each request, as in the
  example below. `previous_response_id`, `conversation` and `background` are refused instead of
  being answered without the earlier messages. The reply always has `"store": false`.
- Tools that only OpenAI can run, such as `web_search` or `file_search`, are left out, so the model
  does not know about them. The `tools` of the reply shows which ones it got. For your own
  documents, use [`collection`](#document-search).
- Text and [pictures](#pictures-in-chats), but no other files, and no pictures by `file_id`.
- Without `max_output_tokens`, an answer ends after 4,096 tokens. The `status` is `incomplete` if an
  answer was cut off.
- If a streamed answer fails, the last event is `response.failed` with the reason.

A conversation with a tool:

```python
conversation = [{"role": "user", "content": "What is the weather in Vienna?"}]
tools = [{"type": "function", "name": "get_weather", "description": "Weather of a city",
          "parameters": {"type": "object", "properties": {"city": {"type": "string"}},
                         "required": ["city"]}}]

response = client.responses.create(model="your-model-name", input=conversation, tools=tools)
conversation += response.output
for item in response.output:
    if item.type == "function_call":
        conversation.append({"type": "function_call_output", "call_id": item.call_id,
                             "output": "Sunny, 24 degrees"})
response = client.responses.create(model="your-model-name", input=conversation, tools=tools)
```

This was tested with openai-python 2.48 and Qwen3 0.6B, and not yet with apps such as Codex.

### List Models

```
GET /v1/models
```

#### Response

```json
{
  "object": "list",
  "data": [
    {
      "id": "llama3",
      "object": "model",
      "created": 1706123456,
      "owned_by": "local"
    },
    {
      "id": "gemma",
      "object": "model",
      "created": 1706123456,
      "owned_by": "local"
    }
  ]
}
```

---

## Pictures in Chats

Models that can see answer questions about pictures in normal chats. This works in `/v1/chat/completions`,
`/v1/responses` and `/v1/messages`, with a [vision model](#vision-api-multimodal) on this computer or a model of a
[connected server](#other-servers). In the web UI, add pictures to a chat with the button, by pasting, or by dropping them.

```python
import base64

picture = base64.b64encode(open("receipt.jpg", "rb").read()).decode()
reply = client.chat.completions.create(
    model="gemma-vision",
    messages=[{"role": "user", "content": [
        {"type": "text", "text": "What is the total?"},
        {"type": "image_url", "image_url": {"url": f"data:image/jpeg;base64,{picture}"}},
    ]}],
)
print(reply.choices[0].message.content)
```

| API | Part with a picture |
|-----|---------------------|
| `/v1/chat/completions` | `{"type": "image_url", "image_url": {"url": "data:image/png;base64,..."}}` |
| `/v1/responses` | `{"type": "input_image", "image_url": "data:image/png;base64,..."}` |
| `/v1/messages` | `{"type": "image", "source": {"type": "base64", "media_type": "image/png", "data": "..."}}`, also in results of tools |

```mermaid
sequenceDiagram
    participant App
    participant SnapLLM
    participant Local as Vision model here
    participant Server as Connected server
    App->>SnapLLM: Chat with text and pictures
    SnapLLM->>SnapLLM: Check key, limits, format and number of pictures
    SnapLLM->>SnapLLM: Leave out text models on this computer
    alt A local vision model answers
        SnapLLM->>Local: Chat with decoded pictures
        Local-->>SnapLLM: Answer
    else A model of a connected server answers
        SnapLLM->>Server: The same chat in the format of OpenAI
        Server-->>SnapLLM: Answer
    end
    SnapLLM-->>App: Answer in the format of the request
```

- **Only the picture itself, no addresses.** SnapLLM does not load `https://...` for a client, because this would let
  the client reach what only the server can reach.
- **Formats:** PNG, JPEG and GIF. WebP only works with connected servers. The web UI turns every picture into a JPEG
  of at most 1536 pixels per side.
- **Limits:** 16 pictures in a request. For a model on this computer, one picture can have 4096 × 4096 pixels, and all
  together 64 million. JPEG files can have 100 scans; cameras write about 10. The size limit for requests applies too.
- **Which model answers:** text models on this computer are skipped if a chat has a picture. If no other model is
  left, the error 422 says so. SnapLLM does not know which models of other servers can see.
- **Speed:** a model on this computer reads the whole chat and its pictures again for each message, and answers one
  request at a time. If a chat gets longer than `ctx_size`, its oldest messages are left out.
- **JSON answers and tools** work as in other chats.
- **Budgets:** before a request, a picture counts as 5,000 tokens or one cent, whichever is more. Afterwards the tokens that
  the provider reports count.
- **Guardrails** check the text of a chat, but not what a picture shows.
- **Storage:** the server keeps no pictures. The web UI keeps them until the page is closed.

---

## Tools from MCP Servers

Models can work with files, calendars or databases through servers that offer tools over the
[Model Context Protocol](https://modelcontextprotocol.io) (MCP). An admin connects such a server and chooses which of its
tools may be used. People then use them in the chat page, and programs such as Claude Code at one address, `/mcp`.

```mermaid
sequenceDiagram
    actor You
    participant UI as Chat page
    participant Snap as SnapLLM
    participant Model
    participant Tools as Tool server

    You->>UI: "What is on my list?"
    UI->>Snap: Chat with the allowed tools
    Snap->>Model: Chat
    Model-->>UI: Wants to use files__read with list.txt
    UI->>You: Shows the tool and what is sent
    You->>UI: Allow once
    UI->>Snap: Use the tool
    Snap->>Snap: Check key, team, limits, guardrails and whether the tool has changed
    Snap->>Tools: Call, with the key of the tool server
    Tools-->>UI: Result
    UI->>Snap: Chat with the result
    Model-->>You: Answer
```

**Connect a server** on the page **Tools**, or with the admin key:

```bash
curl -X POST http://localhost:6930/api/v1/tool-servers \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" -H "Content-Type: application/json" \
  -d '{"name": "files", "url": "http://127.0.0.1:8080/mcp"}'
```

| Setting | Meaning |
|---------|---------|
| `name` | 1 to 32 letters, digits and dashes. Models know a tool as `files__read` |
| `url` | The full address. `http://` works only on this computer and in private networks |
| `api_key` | Sent as `Authorization: Bearer`. Stored encrypted and never returned. Left out, the saved key stays |
| `internet` | `true` allows an address on the internet, which needs `https://`; `false` if left out |
| `enabled` | `false` keeps the settings without using the tools |
| `previous_name` | To give a server another name |

**Allow tools.** At first, no tool can be used. The reply lists them with a `fingerprint` of what each one says:

```bash
curl -X POST http://localhost:6930/api/v1/tool-servers/files/tools \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" -H "Content-Type: application/json" \
  -d '{"allow": {"read": "0f3c5a7be1d24c68a9b0c1d2e3f40516"}, "forbid": ["delete"]}'
```

SnapLLM saves the description and the parameters that you allowed. If the server changes them later, the tool pauses
until an admin has looked at it and allows it again, because a description can also give a model instructions.

**Allow people and programs.** Admins may use all allowed tools. Other API keys, teams and people who sign in need
`tool_servers` in their limits: a list of names, or `["*"]` for all. Empty means none. A key in a team can only use tools that both
allow.

**In the chat page,** switch on "Use tools" above the message. Nothing runs before you allow it, one call at a time. The model needs to
be good at tool calls: in our trial, Qwen3.5 2B was. The page sends all allowed tools with each message, so allow only what you need.

**In other programs,** use the address `/mcp` with a named API key:

```bash
claude mcp add --transport http snapllm http://localhost:6930/mcp \
  --header "Authorization: Bearer $SNAPLLM_API_KEY"
```

These programs decide themselves whether they ask you before a call. `/mcp` supports the versions 2026-07-28, 2025-11-25
and 2025-06-18 of the protocol, without sessions and streams. `GET /api/v1/tools` and `POST /api/v1/tools/call` with
`{"name": "files__read", "arguments": {}}` do the same without MCP.

**What SnapLLM checks for each call:**

- Permissions of the key and its team, and `requests_per_minute`. Tools use no tokens.
- [Guardrails](#guardrails) for what is sent. Results are checked when a model gets them.
- The list of tools, if it is older than 5 minutes. If the server cannot be reached, the tool is not used.
- At most 8 calls at the same time for each key, and 32 in all. A call may take 60 seconds, and its result can have 4 MB.
- The [audit log](#audit-log) records who used which tool, but not what was sent or returned. These entries have
  files of their own, so many calls do not push out the entries about changes.

**Good to know:**

- **Allow only servers that you trust.** SnapLLM cannot check what a tool really does. A result can contain text that
  talks a model into another call, so read what is sent before you allow it.
- Many MCP servers are programs that a chat app starts on the same computer (`stdio`). They need a bridge to HTTP.
- One server can have up to 500 tools, whose descriptions together have at most 2 MB. A chat in the UI sends up to 64.
- Tools that ask back, and signing in with OAuth, are not supported.
- A call that failed is not repeated, because the tool may already have done something.
- The settings are in `tool_servers.json` next to the config file, and in [backups](#backup-and-restore).
- We tested with the official reference server and the official TypeScript client, not yet with Claude Code or paid services.

## Batches

A batch answers many requests from one file in the background, in the format of the
[Batch API of OpenAI](https://platform.openai.com/docs/guides/batch). In the web UI, use **Batch Processing > Large files
in the background**: choose a text file with one question on each line, and download the answers as a table later.

Programs upload a file with one request on each line:

```json
{"custom_id": "q-1", "method": "POST", "url": "/v1/chat/completions", "body": {"model": "llama3", "messages": [{"role": "user", "content": "What is the capital of Austria?"}]}}
{"custom_id": "q-2", "method": "POST", "url": "/v1/chat/completions", "body": {"model": "fast", "messages": [{"role": "user", "content": "What is 2 + 2?"}]}}
```

```bash
curl http://localhost:6930/v1/files -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -F purpose=batch -F file=@questions.jsonl
curl http://localhost:6930/v1/batches -H "Authorization: Bearer $SNAPLLM_API_KEY" -H "Content-Type: application/json" \
  -d '{"input_file_id": "file-...", "endpoint": "/v1/chat/completions", "completion_window": "24h"}'
curl http://localhost:6930/v1/batches/batch_... -H "Authorization: Bearer $SNAPLLM_API_KEY"
curl http://localhost:6930/v1/files/file-.../content -H "Authorization: Bearer $SNAPLLM_API_KEY"   # output_file_id
```

`endpoint` is one of `/v1/chat/completions`, `/v1/completions`, `/v1/responses`, `/v1/embeddings`, `/v1/messages` and
`/v1/rerank`, and all requests of a file use the same one. `output_file_id` has the answers and `error_file_id` what
did not work, both in the order of the requests. Models, routes and connected servers work as in other requests.

### When Requests Are Sent

- **Chats go first.** A batch starts no new request to a local model while somebody else waits for one, and it leaves
  one of the places (`parallel_chats`) free. A request that already runs is finished, so a chat with a different
  model can wait for it. Requests to connected servers do not wait for local models.
- **Two requests at the same time** by default. Change this with *Background Requests at the Same Time* in Settings
  (`batch_parallel`, 1 to 32). Batches take turns, so a large one does not hold up the others.
- **The rights of this moment count.** Role, models, limits, budgets and guardrails are checked for each request, not only at
  the start. If a limit is reached, the key is switched off or a model is not loaded, the batch waits, and
  `waiting_for` says why. If the key is deleted, the batch ends.
- **After errors:** status 429, 503 and 529 wait and try again. After 502 and 504, the model gets a pause that grows from
  10 seconds to 5 minutes. A request is given up after three attempts while others with its model work, or after
  20 in all. So a server that is down for a while costs no answers. Other errors go to the error file at once.
- **After `completion_window`** (`24h`, or `7d`, which OpenAI does not have), requests without an answer get the error
  `batch_expired`. Finished answers stay available.
- **A restart** keeps all finished answers: each one is saved as soon as it is there. Requests that were running are sent
  again from the beginning, and what they had written before counts for usage and costs too. After a power cut, the last
  answers may be missing on the disk; those requests are sent again as well.
- **One SnapLLM for each workspace.** If a second one uses the same workspace, only the first works on batches.
  The other answers these endpoints with status 503.

### Limits and Privacy

| | |
|---|---|
| Requests in a batch | 50,000 |
| Size of a file | 32 MB |
| Answers of a batch | 128 MB; later requests get the error `output_too_long` |
| Files of a key | 500, with 1 GB in all. When this is reached, delete some before the next file or batch |
| Batches of a key | 20 in progress, 500 in all; then the oldest finished one is removed from the list |
| Kept | Files for 30 days, or until you delete them. The list of finished batches for 30 days |

- Files, requests and answers are encrypted on disk, in `batches` in the workspace. They are not part of a backup.
- Only the key or person that uploaded a file can read it. Admins see the batches of everybody with `?all=true`,
  with their names and progress, and can stop them, but cannot read their files.
- With the header `X-SnapLLM-Local-Only: 1` when the batch starts, none of its requests goes to a cloud provider.
- `DELETE /v1/batches/{id}` deletes a batch that has ended, with its answers and its input file. OpenAI does not have this.
- `stream` cannot be used. The Files API has only the purpose `batch`.

---

## Anthropic/Claude Code API

SnapLLM fully implements the Anthropic Messages API, enabling use with Claude Code and the Anthropic SDK.

### Completions for Editors

`/v1/completions` goes on with a text. Code editors use it for suggestions while you type. With `suffix`,
the model writes what belongs between the two texts:

```bash
curl http://localhost:6930/v1/completions \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"model": "coder", "prompt": "def add(a, b):\n    return ", "suffix": "\n\nprint(add(1, 2))", "max_tokens": 32, "temperature": 0}'
```

- **Models:** any chat model can go on with a text. Filling a gap needs a model that learned it, such as
  Qwen2.5-Coder. Others refuse `suffix` with status 400,
  or with an `error` event if you asked for a stream; a route then goes on to its next model.
- **The text goes to the model as it is,** without a chat template. Editors that write the marks of a
  model into `prompt` themselves can do so. Marks in a request with `suffix` count as normal text.
- **Fast while typing:** what did not change before the cursor stays in memory, and several
  requests are computed together. The text after the cursor is read again with every letter. For each
  API key, only the latest texts with a gap stay, so typing does not push out the chats of others. In a route that shares
  work, a text of 64 bytes or more stays on its server while you type.
- **Requests that nobody waits for end,** with and without `stream`. Editors give up many of them.
- **Settings:** `max_tokens` (16 if left out, as with OpenAI), `temperature`, `top_p`, `top_k`, `repeat_penalty`,
  `stop` and `stream`. One `prompt` and one answer per request. `echo` and `logprobs` are not supported.
- Routes, connected servers, limits, guardrails and [saved answers](#saved-answers) work as for chats. Many
  cloud providers do not have this endpoint any more, and answer with an error.

### Embeddings

An embedding is a list of numbers that stands for the meaning of a text. Texts with a similar
meaning get similar numbers, so a program can find the parts of your documents that fit a question.

```http
POST /v1/embeddings
```

Load a model that was made for this, such as `nomic-embed-text`, `bge-m3` or `Qwen3-Embedding`, like
any other model. SnapLLM reads in the file what it is for. It cannot chat and does not become the
active model.

```python
from openai import OpenAI

client = OpenAI(base_url="http://localhost:6930/v1", api_key="your-key")
reply = client.embeddings.create(
    model="nomic-embed-text",
    input=["search_document: Vienna is the capital of Austria."],
)
print(len(reply.data[0].embedding))
```

| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `model` | string | Yes | An embedding model, `server/model`, or a route |
| `input` | string or array | Yes | One text, or up to 2048 with at most 8 MB together |
| `dimensions` | integer | No | Shorten the vectors. Only useful if the model was trained for it |
| `encoding_format` | string | No | `float` (default), or `base64`, which is smaller and faster |

- **Follow the instructions of your model.** Many expect a word before the text, such as
  `search_document: ` and `search_query: ` for nomic. SnapLLM does not add it.
- Vectors of local models have length 1, so the dot product is the similarity.
- A text that is longer than the model can read is refused, not cut off; the message says which
  one and how many tokens fit. The most is 8192 tokens, or 32768 for models like Qwen3-Embedding.
- Token numbers instead of text are refused. In LangChain, set `check_embedding_ctx_length=False`.
- Vectors of different models cannot be compared. A [route](#model-routes) therefore only works here
  if all of its models have the same name after the server, such as `a/bge-m3` and `b/bge-m3`.
- Limits, usage and costs count the tokens of the texts.
- For models of other servers, SnapLLM needs `/v1/embeddings` there and passes the request on. It
  does not know which of their models make embeddings, so they are listed as text models.
- To search documents without writing a program, see [Document Search](#document-search).

### Ranking

A ranking model reads a question together with each text, and says how well the text answers it.
Programs use it to sort the results of a search. It is slower than comparing embeddings, so give
it only the best results of the search.

```http
POST /v1/rerank
```

Load a model that was made for this, such as `bge-reranker-v2-m3` or `Qwen3-Reranker`.

```bash
curl http://localhost:6930/v1/rerank \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" -H "Content-Type: application/json" \
  -d '{"model": "bge-reranker-v2-m3", "query": "What is the capital of Austria?",
       "documents": ["Graz is a city.", "Vienna is the capital of Austria."]}'
```

| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `model` | string | Yes | A ranking model, `server/model`, or a route |
| `query` | string | Yes | A question or words, at most 64 KB |
| `documents` | array | Yes | Up to 1000 texts with at most 8 MB together. Also as `{"text": "..."}` |
| `top_n` | integer | No | Return only the best ones |
| `max_tokens_per_doc` | integer | No | Cut off longer texts. Without it, a text that is too long is refused |
| `return_documents` | boolean | No | Return the texts as well (default: false) |

- `results` has the best texts first. `index` is the place of the text in the request, from 0.
- The format is that of Cohere, Jina and vLLM. Clients of Cohere can use `/v2/rerank`.
- `relevance_score` is from 0 to 1 for local models. Other servers may use other numbers, and
  scores of different models cannot be compared.
- Texts are never treated as markup of the model, so a document cannot add instructions that way.
- Some files on the internet were converted without the layer for ranking, and would return
  meaningless scores. SnapLLM refuses them.
- The question is read again with every text, and counts for limits and usage each time.
- [Document Search](#document-search) does not use ranking. In our test, the right passage was
  not among the five that a chat gets more often, and a search took 0.2 to 0.7 seconds longer.

### Messages API

```
POST /v1/messages
```

#### Basic Request

```json
{
  "model": "your-model-name",
  "max_tokens": 1024,
  "messages": [
    {"role": "user", "content": "Explain quantum computing."}
  ]
}
```

#### With System Prompt

```json
{
  "model": "your-model-name",
  "max_tokens": 1024,
  "system": "You are a physics professor specializing in quantum mechanics.",
  "messages": [
    {"role": "user", "content": "Explain quantum computing."}
  ]
}
```

#### Response

```json
{
  "id": "msg_abc123def456",
  "type": "message",
  "role": "assistant",
  "content": [
    {
      "type": "text",
      "text": "Quantum computing harnesses the principles of quantum mechanics..."
    }
  ],
  "model": "your-model-name",
  "stop_reason": "end_turn",
  "usage": {
    "input_tokens": 25,
    "output_tokens": 150
  }
}
```

`stop_reason` is `max_tokens` if the reply reached a limit. `system` and tool results
can be a string or an array of text blocks. Reasoning models answer directly unless the
request enables `thinking`. With `"stream": true`, text, thinking and tool calls are sent
as separate blocks, as in the Anthropic API.

### Tool Calling (Function Calling)

SnapLLM supports Anthropic-style tool calling for building agentic applications.

#### Request with Tools

```json
{
  "model": "your-model-name",
  "max_tokens": 4096,
  "tools": [
    {
      "name": "get_weather",
      "description": "Get the current weather for a location",
      "input_schema": {
        "type": "object",
        "properties": {
          "location": {
            "type": "string",
            "description": "City name, e.g., 'San Francisco, CA'"
          },
          "unit": {
            "type": "string",
            "enum": ["celsius", "fahrenheit"],
            "description": "Temperature unit"
          }
        },
        "required": ["location"]
      }
    },
    {
      "name": "search_web",
      "description": "Search the web for information",
      "input_schema": {
        "type": "object",
        "properties": {
          "query": {
            "type": "string",
            "description": "Search query"
          }
        },
        "required": ["query"]
      }
    }
  ],
  "messages": [
    {"role": "user", "content": "What's the weather in Tokyo and search for best restaurants there?"}
  ]
}
```

#### Response with Tool Use

```json
{
  "id": "msg_abc123",
  "type": "message",
  "role": "assistant",
  "content": [
    {
      "type": "text",
      "text": "I'll help you with that. Let me check the weather and search for restaurants in Tokyo."
    },
    {
      "type": "tool_use",
      "id": "toolu_weather_001",
      "name": "get_weather",
      "input": {
        "location": "Tokyo, Japan",
        "unit": "celsius"
      }
    },
    {
      "type": "tool_use",
      "id": "toolu_search_001",
      "name": "search_web",
      "input": {
        "query": "best restaurants in Tokyo 2024"
      }
    }
  ],
  "stop_reason": "tool_use",
  "usage": {
    "input_tokens": 150,
    "output_tokens": 85
  }
}
```

#### Sending Tool Results

```json
{
  "model": "your-model-name",
  "max_tokens": 4096,
  "messages": [
    {"role": "user", "content": "What's the weather in Tokyo?"},
    {
      "role": "assistant",
      "content": [
        {"type": "text", "text": "Let me check the weather."},
        {"type": "tool_use", "id": "toolu_001", "name": "get_weather", "input": {"location": "Tokyo"}}
      ]
    },
    {
      "role": "user",
      "content": [
        {
          "type": "tool_result",
          "tool_use_id": "toolu_001",
          "content": "Currently 22°C, partly cloudy with 60% humidity"
        }
      ]
    }
  ]
}
```

### Extended Thinking

Enable step-by-step reasoning before the final response:

#### Request with Thinking

```json
{
  "model": "your-model-name",
  "max_tokens": 8192,
  "thinking": {
    "type": "enabled",
    "budget_tokens": 2048
  },
  "messages": [
    {"role": "user", "content": "Solve this step by step: If a train travels 120 km in 2 hours, what is its average speed?"}
  ]
}
```

#### Response with Thinking

```json
{
  "id": "msg_abc123",
  "type": "message",
  "role": "assistant",
  "content": [
    {
      "type": "thinking",
      "thinking": "Let me solve this step by step:\n\n1. Given information:\n   - Distance = 120 km\n   - Time = 2 hours\n\n2. Formula for average speed:\n   Speed = Distance / Time\n\n3. Calculation:\n   Speed = 120 km / 2 hours\n   Speed = 60 km/h"
    },
    {
      "type": "text",
      "text": "The train's average speed is **60 km/h**.\n\nTo calculate this, I used the formula: Speed = Distance ÷ Time\n\n120 km ÷ 2 hours = 60 km/h"
    }
  ],
  "stop_reason": "end_turn",
  "usage": {
    "input_tokens": 30,
    "output_tokens": 120
  }
}
```

### Streaming (Messages API)

```json
{
  "model": "your-model-name",
  "max_tokens": 1024,
  "stream": true,
  "messages": [
    {"role": "user", "content": "Write a haiku about coding."}
  ]
}
```

#### Streaming Events

```
event: message_start
data: {"type":"message_start","message":{"id":"msg_abc123","type":"message","role":"assistant","content":[],"model":"your-model-name"}}

event: content_block_start
data: {"type":"content_block_start","index":0,"content_block":{"type":"text","text":""}}

event: content_block_delta
data: {"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"Lines"}}

event: content_block_delta
data: {"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":" of"}}

event: content_block_delta
data: {"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":" code"}}

event: content_block_stop
data: {"type":"content_block_stop","index":0}

event: message_delta
data: {"type":"message_delta","delta":{"stop_reason":"end_turn"},"usage":{"output_tokens":25}}

event: message_stop
data: {"type":"message_stop"}
```

---

## Model Management API

### Downloading Models

SnapLLM downloads GGUF models from Hugging Face into the models folder. In the web UI, use the Dashboard or **Get a model** on the Models
page. With the API, as `operator` or `admin`:

```bash
H="Authorization: Bearer $SNAPLLM_API_KEY"; A=http://localhost:6930/api/v1/model-downloads
curl -H "$H" "$A/search?query=qwen3"                          # Models
curl -H "$H" "$A/files?repository=Qwen/Qwen3-4B-GGUF"         # Their files, with sizes
curl -H "$H" -H "Content-Type: application/json" $A \
  -d '{"repository": "Qwen/Qwen3-4B-GGUF", "file": "Qwen3-4B-Q4_K_M.gguf"}'
curl -H "$H" $A                                               # Progress
curl -H "$H" -X DELETE $A/download_...                        # Cancel
```

- **Checked:** a file gets its name only when its size and SHA-256 checksum are as Hugging Face says. Files without a checksum are not offered.
  This shows that the file is complete and unchanged, not that its makers can be trusted. Use models of makers you know.
- **Interrupted:** a download goes on where it was, also after a restart. Until it is complete, its file ends in `.part`.
- **Nothing is replaced:** if there is another file with the same name, the download is refused. This happens with second files such as
  `mmproj-F16.gguf`, which many models call the same. Rename the old one first.
- **Large models in several files** count as one. At least 1 GB of the disk stays free.
- **Not possible:** private models. Download those in a browser.
- **Privacy:** Hugging Face gets what you search for and which files you download, but no name or key, except for
  [models with conditions](#models-with-conditions). Nothing is sent before somebody searches or downloads.

`SNAPLLM_MODEL_DOWNLOADS=off` turns this off. `SNAPLLM_HUGGING_FACE_URL=https://models.example.com` uses a copy of Hugging Face in your
network instead; large files may then come from there or from Hugging Face. Starts and cancellations are in the [audit log](#audit-log).

#### Start With a Model

One command starts SnapLLM, downloads a model from Hugging Face, and loads it:

```bash
snapllm --server -hf Qwen/Qwen3-4B-GGUF:Q4_K_M
```

With Docker:

```bash
docker run -d --name snapllm -p 127.0.0.1:6930:6930 \
  -v snapllm-models:/models -v snapllm-data:/workspace -v snapllm-config:/app/.config/snapllm \
  -e SNAPLLM_HF_MODEL=Qwen/Qwen3-4B-GGUF:Q4_K_M \
  maheshvaikri/snapllm:latest
```

- **After the colon** comes the kind of file, such as `Q4_K_M`, or the name of a file. Without it, SnapLLM takes the file that fits this
  computer best. `hf.co/` or `https://huggingface.co/` before the name is fine too.
- **The server answers at once.** The log and the Models page show the progress, and the log tells the name of the model when it is ready.
- **The next start** uses the file that is there, without the internet.
- **If something goes wrong,** such as a wrong name or too little space, the server goes on without the model, and the log says why.
- Pictures and speech need a second file. Load such models in the web UI.
- `--hf-model` is the same as `-hf`. It also works with `--daemon`.

A link such as `http://localhost:6930/models?get=Qwen/Qwen3-4B-GGUF` opens the files of a model in the web UI. Nothing is downloaded before
somebody clicks.

#### Models With Conditions

The makers of some models, such as Gemma and Llama, want you to accept conditions on Hugging Face first. To download these:

1. Accept the conditions on the page of the model, with a free Hugging Face account. Some makers look at each request first.
2. As an admin, save a [token of the type "Read"](https://huggingface.co/settings/tokens) of this account, when SnapLLM asks for it or under
   Server Settings. This is needed only once.

```bash
curl -H "$H" -H "Content-Type: application/json" $A/token -d '{"token": "hf_..."}'
curl -H "$H" -X DELETE $A/token
```

- **Where the token goes:** only to Hugging Face, when it is saved and for files of models with conditions. Searches, other models, and the
  servers from which Hugging Face sends large files do not get it.
- **Where it is kept:** encrypted in `hugging_face.json` next to the settings. No page, log or backup has it. After restoring a backup on another
  computer, save it again.
- **Who uses it:** operators cannot see the token, but can download every model whose conditions this account has accepted.
- **With a copy of Hugging Face** in your network, the token goes there instead. Its address must begin with `https://`, and after the address
  changes, the token has to be saved again.

#### Models for This Computer

SnapLLM suggests up to three chat models: the best one that runs well, a faster one, and a better one that is slower. For models found on
Hugging Face, it shows the same for each file and marks the best one.

```bash
curl -H "$H" "$A/suggestions"                            # Needs no internet
```

| What it looks at | How |
|---|---|
| Graphics card | Name and memory. For NVIDIA cards, the driver also tells how fast their memory is |
| Memory | Of the computer, or what its container may use |
| Speed of the memory | Measured once after a start, which takes about 0.1 seconds |
| Disk | Files that are larger than the free space are not suggested |
| Earlier chats | Their real speed corrects the estimates until the next restart |

To write a token, a computer reads the whole model once. So the speed is about the speed of the memory divided by the size of the model. Models with
`A3B` or similar in their name only read a part of themselves and are faster.

- **The speeds are estimates** for one chat. Long conversations are slower. Measured on 1 January 2027 on an Apple M6 (16 GB), with two chats of
  160 tokens each: Qwen3.5 4B (Q4_K_M) wrote 38 tokens/s on the GPU (estimates: 27 to 32) and 26 on the processor (estimate: 25). Granite 4.0 Tiny,
  which reads about a seventh of itself, wrote 83 (estimate: 74).
- **Suggested means:** at least 8 tokens per second, and enough memory for a conversation and for other programs. A model that fits only partly
  on the graphics card must reach 25.
- **Dedicated cards of other makers** do not tell how fast they are. SnapLLM then expects a slow one, until a chat shows more.
- **The suggested models** are in `src/model_advice.cpp`. `node scripts/check_suggested_models.mjs` compares them with Hugging Face.
- If this version does not know a kind of model, it says so and offers no download.

#### Downloads in Docker

Compose mounts the models folder read-only, so the web UI shows links instead. To allow downloads, start with `SNAPLLM_MODELS_ACCESS=rw`.
On Linux, the user of the container (number 999) must be allowed to write into the folder. This makes that user its owner:

```bash
sudo chown 999 models
```

Compose does this by itself for `./workspace` and `./config`, in the service `snapllm-folders`. It never changes your models folder. If SnapLLM
cannot write to its workspace or settings, the web UI shows a warning on every page, and `GET /api/v1/config` has the folders in `cannot_write`.

### Load Model

```
POST /api/v1/models/load
```

#### Request

```json
{
  "model_id": "llama3",
  "file_path": "D:/Models/llama-3-8b-instruct.Q5_K_M.gguf",
  "model_type": "auto",
  "gpu_layers": -1
}
```

| Parameter | Type | Required | Default | Description |
|-----------|------|----------|---------|-------------|
| `model_id` | string | Yes | - | Unique identifier for the model |
| `file_path` | string | Yes | - | Absolute path to GGUF file |
| `model_type` | string | No | "auto" | "auto", "llm", "vision", "diffusion" |
| `ctx_size` | integer | No | 8192 | Only for vision models: tokens of a chat with its pictures and the answer |
| `gpu_layers` | integer | No | -1 | Layers on GPU (-1 = all) |
| `mmproj_path` | string | No | - | Second file of a vision or [speech](#speech-api) model. With a speech model, leave `model_type` out |

#### Response

```json
{
  "status": "success",
  "message": "Model loaded: llama3",
  "model": "llama3",
  "model_type": "Text LLM",
  "load_time_ms": 2500.5,
  "active": true
}
```

### Switch Model

```
POST /api/v1/models/switch
```

Selecting an already-loaded model avoids an unnecessary weight reload. Runtime
latency depends on hardware, model residency, and memory pressure.

#### Request

```json
{
  "model_id": "gemma"
}
```

#### Response

```json
{
  "status": "success",
  "message": "Switched to model: gemma",
  "model": "gemma",
  "switch_time_ms": 0.02
}
```

### List Models (Extended)

```
GET /api/v1/models
```

#### Response

```json
{
  "models": [
    {
      "id": "llama3",
      "name": "Llama 3 8B Instruct",
      "type": "llm",
      "quantization": "Q5_K_M",
      "size_gb": 5.5,
      "active": false,
      "loaded_at": "2024-01-27T10:30:00Z"
    },
    {
      "id": "gemma",
      "name": "Gemma 2 9B",
      "type": "llm",
      "quantization": "Q5_K_M",
      "size_gb": 6.5,
      "active": true,
      "loaded_at": "2024-01-27T10:32:00Z"
    }
  ],
  "active_model": "gemma",
  "total_loaded": 2
}
```

### Unload Model

```
POST /api/v1/models/unload
```

#### Request

```json
{
  "model_id": "llama3"
}
```

#### Response

```json
{
  "status": "success",
  "message": "Model unloaded: llama3"
}
```

### Cache Statistics

```
GET /api/v1/models/cache/stats
```

#### Response

```json
{
  "stats": {
    "total_models_loaded": 3,
    "gpu_memory_used_mb": 4500,
    "cpu_memory_used_mb": 2000,
    "cache_hits": 150,
    "cache_misses": 5,
    "hit_rate": 0.97
  }
}
```

---

## Document Search

Collections hold documents that can be searched, and that chats can use. In the web UI, open
**Documents**, create a collection and drop your files into it; then choose it in a chat under
"Answer from". Programs can do the same:

```bash
B=http://localhost:6930
J='Content-Type: application/json'   # With an API key, also add -H "Authorization: Bearer ..."
curl -H "$J" $B/api/v1/collections -d '{"name": "Contracts", "embedding_model": "nomic-embed-text"}'
# The reply has the id, such as col_3f2a...
curl -H "$J" $B/api/v1/collections/col_3f2a.../documents \
  -d '{"name": "miller.txt", "text": "The contract with Miller ends in May."}'
curl -H "$J" $B/api/v1/collections/col_3f2a.../search -d '{"question": "When does it end?", "limit": 5}'
curl -H "$J" $B/v1/chat/completions -d '{"model": "my-model", "collection": "col_3f2a...",
  "messages": [{"role": "user", "content": "When does the contract with Miller end?"}]}'
```

The server needs an [embedding model](#embeddings), such as nomic-embed-text for English or
Qwen3-Embedding for other languages. It can stay loaded next to the chat model.

**How it works**

- A document is cut into passages of up to 1,000 bytes, between paragraphs or sentences where
  possible. If the model reads only shorter texts, the passages get smaller.
- A search compares the question with all passages, by meaning and by words, and combines both
  rankings. So it finds "guarantee" for "warranty", and also an invoice number.
- A chat gets the five best passages together with the last question; a short question is searched
  together with the one before it. The reply has them as `sources`, when streaming in the first
  chunk. `collection` works in `/v1/chat/completions` only.
- For nomic, Qwen3-Embedding, E5, EmbeddingGemma, mxbai and Arctic models, SnapLLM adds the words
  that they expect before a document or question. It knows them by the name of the model or file.
- The text of files is read by the web UI in the browser; the server takes only text. It never opens
  PDF or Word files. A form feed (`\f`) between pages makes their numbers known.

**Who sees what**

- A collection belongs to the API key or person that created it. Others cannot see that it exists,
  except for admins. Everybody who may use models can search a **shared** one; only its owner and
  admins can change it.
- A key also needs the permission to use the embedding model. Tokens for reading documents and for
  searching count for its limits and usage.
- The audit log records changes with ids, without names of documents.
- Documents, their names and vectors are saved encrypted in the workspace (`documents/`), with a key
  in `document_keys.json` next to the config file. That key is encrypted with the encryption key of
  the computer. This protects copies of the workspace, but not from someone who can read the files of
  the user that runs SnapLLM. A changed or exchanged file is not opened.
- **Without the key, nobody can read the documents.** Make a [backup](#backup-and-restore), which
  contains it. If the key is missing, SnapLLM deletes nothing, and admins see how many collections
  cannot be opened.
- With an embedding model on another server, documents and questions are sent there. With a chat
  model on another server, the passages for each question are.

**Limits**

- 8 MB of text for each document; 10,000 documents and 50,000 passages for each collection; 100
  collections and 200,000 passages for each owner.
- A collection works only with the model that read its documents. If another model gets its name,
  the answer is 409.
- Scanned pages have no text. Turn them into text first, with a program that has OCR.
- A document can contain instructions for the model. SnapLLM tells the model not to follow them, but
  this is no guarantee, so be careful with documents from strangers if the model can call tools.
- Answers can be wrong although the passages are right, above all with very small models. Check the
  passages.

## Context API (vPID L2)

To search many files, see [Document Search](#document-search). A context is one text that the
model has read completely.

The Context API pre-computes KV caches and uses hash-indexed context lookup.
Only the lookup is expected O(1); generation still depends on the query and
cached context.

Contexts are saved in the workspace (`contexts/`) and survive a restart. They
work only with the model file and model ID they were made with. The saved data is
derived from the document, so protect the workspace like the document itself.

### Ingest Context

```
POST /api/v1/contexts/ingest
```

#### Request

```json
{
  "content": "Your large document text here...",
  "model_id": "llama3",
  "name": "company-handbook",
  "ttl_seconds": 86400
}
```

| Parameter | Type | Required | Default | Description |
|-----------|------|----------|---------|-------------|
| `content` | string | Yes | - | Document text to ingest |
| `model_id` | string | Yes | - | Model to use for KV computation |
| `name` | string | No | auto | Human-readable name |
| `ttl_seconds` | integer | No | 0 | Delete after this many seconds; 0 keeps it until deleted |

The document, the question and the answer share the Conversation Size from
Settings (`chat_context_size`, default 8192 tokens, at most 32768 or the model's
own limit). Longer documents are rejected with `context_too_long`. Ingesting the
same text again for the same model returns the existing context.

#### Response

```json
{
  "status": "success",
  "context_id": "ctx_abc123def456",
  "token_count": 5000,
  "storage_size_mb": 125.5,
  "tier": "hot",
  "reused": false,
  "saved": true,
  "ingest_time_ms": 1500.5
}
```

`saved` is `false` if the context could not be written to disk. It then works
only until the server stops.

Saved contexts are encrypted, with their names, with the same key as
[documents](#backup-and-restore). A file that was changed or belongs to another context is not
opened. `GET /api/v1/contexts` returns `unreadable` if some could not be opened at the start.

**Upgrading:** SnapLLM 1.18.1 and earlier saved contexts readable. They are encrypted in the
background after the first start and can be used meanwhile. This needs free disk space for the
largest one. Earlier versions do not find encrypted contexts, so ingest the documents again after
going back to one. Encrypting replaces the readable files, but does not erase what a disk or an
old copy still has of them.

### Query Context

```
POST /api/v1/contexts/{context_id}/query
```

#### Request

```json
{
  "query": "What is the vacation policy?",
  "max_tokens": 256
}
```

#### Response

```json
{
  "status": "success",
  "context_id": "ctx_abc123def456",
  "response": "According to the handbook, employees receive 20 days of paid vacation...",
  "finish_reason": "stop",
  "cut_off_by": null,
  "cache_hit": true,
  "usage": {
    "context_tokens": 5000,
    "query_tokens": 8,
    "generated_tokens": 45
  },
  "latency_ms": 15.2
}
```

For an incomplete answer, `finish_reason` is `length` and `cut_off_by` is
`max_tokens` or `context_size`. Status 409 means the context's model is not
loaded (or a different file is loaded under its ID). Send
`"chat_template_kwargs": {"enable_thinking": false}` to skip reasoning.

With `"stream": true` the answer arrives as server-sent events. The last one before
`[DONE]` is the same object as above, with the whole answer:

```
data: {"content": "According to"}
data: {"content": " the handbook"}
data: {"status": "success", "response": "According to the handbook...", "finish_reason": "stop", ...}
data: [DONE]
```

An error after streaming has started is sent as
`data: {"error": {"message": "...", "type": "context_query_error", "code": 400}}`.

### List Contexts

```
GET /api/v1/contexts
GET /api/v1/contexts?tier=hot
GET /api/v1/contexts?model_id=llama3
```

### Promote/Demote Context

```
POST /api/v1/contexts/{context_id}/promote
POST /api/v1/contexts/{context_id}/demote
```

#### Request

```json
{
  "tier": "hot"  // or "warm" or "cold"
}
```

`hot` (used recently) and `warm` (loaded from disk) contexts are in memory; `cold`
ones are only on disk and are loaded when queried. Loaded contexts use at most
2 GB; beyond that, the ones not used for longest become cold.

### Delete Context

```
DELETE /api/v1/contexts/{context_id}
```

### Context Statistics

```
GET /api/v1/contexts/stats
```

#### Response

```json
{
  "stats": {
    "total_contexts": 5,
    "hot_contexts": 2,
    "warm_contexts": 1,
    "cold_contexts": 2,
    "total_memory_mb": 150.5,
    "cache_hits": 100,
    "cache_misses": 5,
    "hit_rate": 0.95,
    "avg_query_latency_ms": 12.3
  },
  "chat_sessions": [
    {"model_id": "qwen3-8b", "token_count": 1234, "context_size": 8192, "in_use": false}
  ]
}
```

`stats` covers ingested documents only. `chat_sessions` lists the chats that are kept in
memory, often several per model. While `in_use` is true, a reply is being written.

---

## Vision API (Multimodal)

### Load Vision Model

Vision models require both a main model and a multimodal projector (mmproj) file.

```
POST /api/v1/models/load
```

```json
{
  "model_id": "gemma-vision",
  "file_path": "D:/Models/gemma-3-4b-it-Q5_K_M.gguf",
  "model_type": "vision",
  "mmproj_path": "D:/Models/mmproj-gemma-3-4b-F16.gguf"
}
```

A vision model can be used in [chats](#pictures-in-chats), with and without pictures. One vision model can be loaded at
a time, and its name must differ from those of loaded text models.

### Vision Generation

This asks one question without a conversation. Apps made for OpenAI or Anthropic use [chats](#pictures-in-chats)
instead.

```
POST /api/v1/vision/generate
```

#### Request

```json
{
  "prompt": "Describe this image in detail.",
  "images": ["<base64-encoded-image-data>"],
  "max_tokens": 512
}
```

#### Response

```json
{
  "status": "success",
  "response": "The image shows a beautiful sunset over a mountain range...",
  "model": "gemma-vision",
  "generation_time_s": 2.5,
  "tokens_per_second": 57.5
}
```

### Supported Vision Models

| Model | Status | Notes |
|-------|--------|-------|
| Gemma 3 4B/27B | ✅ Supported | Requires mmproj file |
| Qwen2.5-Omni | ✅ Supported | Requires mmproj file |
| LLaVA | ✅ Supported | Requires mmproj file |
| Janus Pro | ❌ Not supported | Projector type not in llama.cpp |

---

## Image Generation API

### Pictures for OpenAI Apps

Apps and SDKs made for OpenAI can create pictures with an image model on this computer:

```python
from openai import OpenAI
import base64

client = OpenAI(base_url="http://localhost:6930/v1", api_key="...")
reply = client.images.generate(model="sd15", prompt="A lighthouse at dawn", size="512x512")
open("lighthouse.png", "wb").write(base64.b64decode(reply.data[0].b64_json))
```

- **Model:** load a Stable Diffusion, SDXL, SD3 or FLUX model first. If an app always asks for the same model of OpenAI,
  create a [route](#model-routes) with that name. Models on other servers cannot be used here.
- **Size:** `auto` takes what suits the model. Other sizes must be multiples of 64; FLUX and SD3 also take
  multiples of 16. `n` can be 1 to 10. All pictures of a request can have 16 million pixels together.
- **Quality:** `low`, `medium`, `high`, `xhigh` and `max` stand for 10 to 50 steps. Files with `turbo`, `lightning`,
  `schnell`, `lcm` or `hyper` in their name get 2 to 8. More steps take longer.
- **Format:** `output_format` can be `png` or `jpeg`. The reply contains the pictures, and the server keeps none. With
  `response_format` set to `url`, it saves them and sends addresses. Opening these needs an API key too.
- **More than OpenAI has:** `negative_prompt`, `steps`, `cfg_scale` and `seed`. The reply has the `seed`; the next
  pictures of a request count on from it.
- Not supported: `stream`, transparent backgrounds, WebP, and changing existing pictures.
- When the client closes the connection, the picture that is being made is still finished, and the next ones are not started.
- Limits for API keys count a request with several pictures as one request.
- If there is not enough memory for a size, the reply is an error 500 that says so.

A prompt can have at most 8,000 bytes. Only its first 1,200 tokens (often about 5,000 characters) are used, and each
`BREAK` fills up a block of 75 tokens. `<lora:name:1>` in a prompt is normal text.

### Generate Image

```
POST /api/v1/diffusion/generate
```

#### Request

```json
{
  "prompt": "A futuristic city at sunset, cyberpunk style, highly detailed",
  "negative_prompt": "blurry, low quality, distorted",
  "width": 512,
  "height": 512,
  "steps": 20,
  "cfg_scale": 7.0,
  "seed": -1
}
```

| Parameter | Type | Default | Description |
|-----------|------|---------|-------------|
| `prompt` | string | - | Image description |
| `negative_prompt` | string | "" | What to avoid |
| `width` | integer | 512 | Image width |
| `height` | integer | 512 | Image height |
| `steps` | integer | 20 | Sampling steps |
| `cfg_scale` | float | 7.0 | Classifier-free guidance |
| `seed` | integer | -1 | Random seed (-1 = random) |

#### Response

```json
{
  "status": "success",
  "images": ["http://localhost:6930/api/v1/images/chatcmpl-123.png"],
  "seed": 42,
  "generation_time_s": 8.5
}
```

---

## Speech API

SnapLLM writes down recordings and reads texts aloud, in the format of OpenAI. The page **Speech** does both without
a program, and can record with the microphone.

| Model | What it does | Files |
|-------|--------------|-------|
| Qwen3-ASR | Speech to text, many languages | [0.6B](https://huggingface.co/ggml-org/Qwen3-ASR-0.6B-GGUF) |
| Soprano | Text to speech, English, very fast | [1.1 80M](https://huggingface.co/ggml-org/Soprano-1.1-80M-GGUF) |
| Qwen3-TTS | Text to speech, ten languages | [1.7B Base](https://huggingface.co/ggml-org/Qwen3-TTS-12Hz-1.7B-Base-GGUF) |

These sizes were tested. Each model has two files. Load both together; SnapLLM reads in them what the model is for:

```bash
curl -X POST http://localhost:6930/api/v1/models/load \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" -H "Content-Type: application/json" \
  -d '{"model_id": "qwen3-asr", "file_path": "/models/Qwen3-ASR-0.6B-Q8_0.gguf",
       "mmproj_path": "/models/mmproj-Qwen3-ASR-0.6B-Q8_0.gguf"}'
```

Other speech models are refused. A speech model does not become the active model and cannot chat.

### Speech to Text

```http
POST /v1/audio/transcriptions
```

```python
from openai import OpenAI

client = OpenAI(base_url="http://localhost:6930/v1", api_key="your-key")
with open("meeting.mp3", "rb") as recording:
    print(client.audio.transcriptions.create(model="qwen3-asr", file=recording).text)
```

The request is a form (`multipart/form-data`):

| Field | Required | Description |
|-------|----------|-------------|
| `file` | Yes | WAV, MP3 or FLAC, up to 60 minutes. The whole request can have 32 MB |
| `model` | Yes | A model that listens, `server/model`, or a route |
| `language` | No | What is spoken, such as `en` or `de`. Without it the model finds out |
| `prompt` | No | Names and rare words that occur, to help with their spelling |
| `response_format` | No | `json` (default), `text`, `srt`, `vtt` or `verbose_json` |
| `temperature` | No | 0 to 1 (default: 0) |
| `stream` | No | `true` sends the text while it is written. Only with `json` and `text` |

- **Times:** `srt`, `vtt` and `verbose_json` have the start and end of each part of up to 10 seconds, not of each word.
- **Streaming:** events `transcript.text.delta`, and `transcript.text.done` with the whole text at the end.
  Models of connected servers send the text in one piece.
- **Other formats** such as M4A: the page Speech converts what the browser can play. In a program, convert it first,
  for example with `ffmpeg -i in.m4a -ar 16000 -ac 1 out.mp3`.
- **Silence** is left out, because models invent text for it. Models also make mistakes: check names and numbers.
- `/v1/audio/translations` is not supported.

### Text to Speech

```http
POST /v1/audio/speech
```

```bash
curl http://localhost:6930/v1/audio/speech \
  -H "Authorization: Bearer $SNAPLLM_API_KEY" -H "Content-Type: application/json" \
  -d '{"model": "soprano", "input": "The train leaves at seven."}' -o train.wav
```

| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `model` | string | Yes | A model that speaks, `server/model`, or a route |
| `input` | string | Yes | What to say, at most 4096 characters |
| `response_format` | string | No | `wav` (default) or `pcm`. Connected servers can offer `mp3`, `opus`, `aac` and `flac` |
| `language` | string | No | Such as `de`. Not in the API of OpenAI. Without it, the letters decide; Latin letters count as English |
| `voice`, `speed`, `instructions` | | No | Only for connected servers. Models on this computer have one voice |

- **The format must be named in apps that expect MP3.** OpenAI sends MP3 if a request has no `response_format`;
  models on this computer send WAV.
- `pcm` has 16-bit samples, one channel, and the rate in the header `Content-Type`.
- The sound comes in one piece when it is complete.
- Tell listeners that a computer made the voice.

### Limits and Privacy

- SnapLLM does not save recordings, texts or sounds. The header `X-SnapLLM-Model` names the model that was used.
- **Limits and usage** count tokens, as for chats. A long recording keeps other work waiting, like a long chat.
- **[Guardrails](#guardrails)** check `prompt`, `input` and `instructions`. They cannot check what is said in a
  recording, or the text that a model writes down.
- **[Connected servers](#other-servers)** need the same endpoints. They get the whole file. For subtitles, they
  must offer `verbose_json`. Models of cloud providers are not used, because SnapLLM could not count their costs.
- **Microphone:** browsers allow it only on `localhost` or with `https://`.
- Tested on Apple Silicon and with simulated servers, not yet on NVIDIA GPUs.

---

## Streaming

### OpenAI Format Streaming

```bash
curl -X POST http://localhost:6930/v1/chat/completions \
  -H "Content-Type: application/json" \
  -d '{
    "model": "llama3",
    "messages": [{"role": "user", "content": "Count to 5"}],
    "stream": true
  }'
```

Response (Server-Sent Events):
```
data: {"id":"chatcmpl-123","object":"chat.completion.chunk","created":1234567890,"model":"llama3","choices":[{"index":0,"delta":{"role":"assistant"},"finish_reason":null}]}

data: {"id":"chatcmpl-123","object":"chat.completion.chunk","created":1234567890,"model":"llama3","choices":[{"index":0,"delta":{"content":"1"},"finish_reason":null}]}

data: {"id":"chatcmpl-123","object":"chat.completion.chunk","created":1234567890,"model":"llama3","choices":[{"index":0,"delta":{"content":", "},"finish_reason":null}]}

data: {"id":"chatcmpl-123","object":"chat.completion.chunk","created":1234567890,"model":"llama3","choices":[{"index":0,"delta":{"content":"2"},"finish_reason":null}]}

data: [DONE]
```

### Anthropic Format Streaming

See the [Anthropic Streaming section](#streaming-messages-api) above.

---

## Error Handling

### Limits for Requests

These limits keep one program from using all memory or making everybody else wait. Normal use does not reach them.

| Limit | Value | Otherwise |
|---|---|---|
| Nested lists and objects | 128 levels | 400 |
| Values in a request | 200,000 | 400 |
| Fields in one object | 5,000 | 400 |
| Requests of one key that are not finished | 48, not for the admin key | 429 |
| A streamed reply that the client does not read | 30 seconds at once, 60 seconds in all | The stream ends |

A request also ends when its client closes the connection, and gives its place to the next one.

**Special tokens in messages are text.** If a message or a document contains something like `<|im_start|>system`, the model
reads these characters. It does not start a new message, so nobody can put words into the system prompt this way.

### Error Response Format

```json
{
  "error": {
    "type": "invalid_request_error",
    "message": "Missing 'messages' array in request body",
    "code": 400
  }
}
```

`code` is the HTTP status. Every response has an `X-Request-Id` header, which the OpenAI
SDKs show as `_request_id`. For errors with status 500, look for it in the server's output
to find the cause.

### Common Error Codes

| Code | HTTP Status | Description |
|------|-------------|-------------|
| `model_not_found` | 404 | Requested model is not loaded |
| `invalid_request` | 400 | Malformed request body |
| `context_not_found` | 404 | Context ID doesn't exist |
| `file_not_found` | 400 | Model file path doesn't exist |
| `out_of_memory` | 500 | Insufficient GPU/CPU memory |
| `generation_failed` | 500 | Error during text generation |

---

## SDK Integration

### Python (OpenAI SDK)

```python
from openai import OpenAI

client = OpenAI(
    base_url="http://localhost:6930/v1",
    api_key="snapllm"
)

# Non-streaming
response = client.chat.completions.create(
    model="llama3",
    messages=[
        {"role": "system", "content": "You are a helpful assistant."},
        {"role": "user", "content": "Hello!"}
    ],
    max_tokens=256
)
print(response.choices[0].message.content)

# Streaming
stream = client.chat.completions.create(
    model="llama3",
    messages=[{"role": "user", "content": "Count to 10"}],
    stream=True
)
for chunk in stream:
    if chunk.choices[0].delta.content:
        print(chunk.choices[0].delta.content, end="", flush=True)
```

### Python (Anthropic SDK)

```python
import anthropic

client = anthropic.Anthropic(
    base_url="http://localhost:6930",
    api_key="snapllm"
)

# Non-streaming
response = client.messages.create(
    model="llama3",
    max_tokens=1024,
    messages=[{"role": "user", "content": "Hello!"}]
)
print(response.content[0].text)

# Streaming
with client.messages.stream(
    model="llama3",
    max_tokens=1024,
    messages=[{"role": "user", "content": "Count to 10"}]
) as stream:
    for text in stream.text_stream:
        print(text, end="", flush=True)

# Tool calling
response = client.messages.create(
    model="llama3",
    max_tokens=1024,
    tools=[{
        "name": "get_weather",
        "description": "Get weather for a location",
        "input_schema": {
            "type": "object",
            "properties": {
                "location": {"type": "string"}
            },
            "required": ["location"]
        }
    }],
    messages=[{"role": "user", "content": "What's the weather in Paris?"}]
)
```

### JavaScript/TypeScript (OpenAI SDK)

```typescript
import OpenAI from 'openai';

const client = new OpenAI({
  baseURL: 'http://localhost:6930/v1',
  apiKey: 'snapllm'
});

// Non-streaming
const response = await client.chat.completions.create({
  model: 'llama3',
  messages: [{ role: 'user', content: 'Hello!' }]
});
console.log(response.choices[0].message.content);

// Streaming
const stream = await client.chat.completions.create({
  model: 'llama3',
  messages: [{ role: 'user', content: 'Count to 10' }],
  stream: true
});
for await (const chunk of stream) {
  process.stdout.write(chunk.choices[0]?.delta?.content || '');
}
```

### cURL

```bash
# Chat completion
curl -X POST http://localhost:6930/v1/chat/completions \
  -H "Content-Type: application/json" \
  -d '{
    "model": "llama3",
    "messages": [{"role": "user", "content": "Hello!"}]
  }'

# Anthropic format
curl -X POST http://localhost:6930/v1/messages \
  -H "Content-Type: application/json" \
  -d '{
    "model": "llama3",
    "max_tokens": 1024,
    "messages": [{"role": "user", "content": "Hello!"}]
  }'
```

---

## Build with CUDA

For GPUs of NVIDIA. Install the CUDA Toolkit 12, or let the script load only the needed parts of 12.6 into a folder of your choice. It works on Linux,
and on Windows in Git Bash:

```bash
bash scripts/get_cuda.sh build "$HOME/cuda"
export CUDACXX="$HOME/cuda/bin/nvcc"
cmake -S . -B build_cuda -DSNAPLLM_CUDA=ON -DCUDAToolkit_ROOT="$HOME/cuda" -DCMAKE_BUILD_TYPE=Release
cmake --build build_cuda -j 4
```

- **GPU generations:** a normal build is made for the GPUs in this computer. With `-DGGML_NATIVE=OFF` it is made for all of them, which takes much longer.
  `-DCMAKE_CUDA_ARCHITECTURES=86-real` chooses one, here RTX 30.
- **Without a driver** the program does not start on Linux. On Windows it starts and uses the CPU.
- The downloads contain no files of NVIDIA. `get_cuda.sh` and `get_cuda.ps1` load them at the first start. Reasons: [ADR 031](docs/adr/031-cuda-downloads.md).
- **Try the downloads without a release:** on GitHub, open Actions, NVIDIA test build, Run workflow, and choose the branch. It builds the same files as a release,
  for Windows and Linux and for all GPU generations, and publishes nothing. The page of the run shows their size and how long they took. The files are at its
  bottom for 7 days, for people who are signed in, with `test` and the commit in their names. The button appears once the workflow is on `main`.

## Publishing the Downloads

A release tag such as `v1.20.0` starts `.github/workflows/release.yml`. It builds the downloads, which takes more than two hours with CUDA, signs them
and creates the release.

If all downloads were built but publishing failed, correct the cause on `main`. Then start Release under Actions on `main`, with the tag and the number
of the failed run. It publishes the downloads of that run, and only if they carry its signature for the commit of the tag. GitHub keeps them for one day.

## Publishing the Docker Images

A release tag such as `v1.20.0` starts `.github/workflows/docker-publish.yml`. It publishes the CPU image as `<version>` and `latest`, and
the NVIDIA image as `<version>-cuda` and `cuda`. The protected GitHub environment `docker-publish` needs the secrets `DOCKERHUB_USERNAME` and
`DOCKERHUB_TOKEN`.

[docker/README.md](docker/README.md) is also the page on Docker Hub, and the workflow puts it there after the images. The token must be allowed to
read, write and delete for this; otherwise the run shows a warning, and you can paste the file there yourself. Links must be complete addresses,
because Docker Hub does not know the other files. To correct the page between releases, change the
file on `main` and start Update the Docker Hub page under Actions. CI runs the first command and the Compose file of the page.

## Build with Vulkan

For GPUs of AMD and Intel. It cannot be combined with CUDA in one program.

```bash
# Linux: headers of the Vulkan SDK 1.4.357 or later, the loader, Python 3, and CMake 3.22.1
sudo apt-get install libvulkan-dev python3
cmake -S . -B build_vulkan -DSNAPLLM_CUDA=OFF -DSNAPLLM_VULKAN=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build_vulkan -j
```

- If the headers of the Linux distribution are older, name others with `-DVulkan_INCLUDE_DIR=/path/to/Vulkan-Headers/include`.
  `scripts/get_vulkan.sh` shows what the downloads are built with.
- **Windows:** install the [Vulkan SDK](https://vulkan.lunarg.com) first.
- **macOS:** only for tests, with the Vulkan SDK. This switches Metal off, which is faster.
- The build loads the source code of the shader compiler from GitHub and checks its checksums.
- To see which GPU is used, look for `ggml_vulkan` and `[GPU]` in the output of the server.

## Build with ROCm

For GPUs of AMD on Linux, with ROCm 6.3 or later and CMake 3.21. It cannot be combined with CUDA or Vulkan in one program.

```bash
rocminfo | grep gfx   # The kind of your GPU, such as gfx1100
export HIPCXX="$(hipconfig -l)/clang" HIP_PATH="$(hipconfig -R)"
cmake -S . -B build_rocm -DSNAPLLM_CUDA=OFF -DSNAPLLM_ROCM=ON -DGPU_TARGETS=gfx1100 -DCMAKE_BUILD_TYPE=Release
cmake --build build_rocm -j
```

- The packages `hipblas-dev` and `rocblas-dev` are needed too.
- Your account must be in the group `render` to use the GPU.
- `HIP_VISIBLE_DEVICES=0` chooses one GPU.
- Some GPUs that ROCm does not know work with the program for a similar one, for example `HSA_OVERRIDE_GFX_VERSION=10.3.0` for a gfx1031.
- `Dockerfile.rocm` builds for eight kinds of GPU. `--build-arg GPU_TARGETS=gfx1100` builds for one, which is much faster.
- With Docker, set `SNAPLLM_RENDER_GROUP` as shown in `docker-compose.rocm.yml`.

## Best Practices

### 1. Model Management

```python
# Load models at startup, switch during runtime
# DON'T: Load/unload models for each request
# DO: Load once, then select resident models without reloading

# Good pattern
load_model("general", "path/to/general.gguf")
load_model("coding", "path/to/coding.gguf")

# During runtime
switch_model("coding")
response = chat("coding", ...)
switch_model("general")
response = chat("general", ...)
```

### 2. Context Caching

```python
# For RAG/document Q&A, ingest once, query many times
# DON'T: Send full document with each query
# DO: Use the context API to reuse pre-computed context state

# Good pattern
context_id = ingest_context(large_document, "llama3")

# Hash-indexed context lookup; generation cost remains workload-dependent
answer1 = query_context(context_id, "Question 1")
answer2 = query_context(context_id, "Question 2")
answer3 = query_context(context_id, "Question 3")
```

### 3. Streaming

```python
# For user-facing applications, always use streaming
# This provides better perceived latency

response = client.chat.completions.create(
    model="llama3",
    messages=[...],
    stream=True  # Always for user-facing
)
```

### 4. Error Handling

```python
import requests

def safe_chat(model, messages):
    try:
        response = requests.post(
            "http://localhost:6930/v1/chat/completions",
            json={"model": model, "messages": messages},
            timeout=60
        )
        response.raise_for_status()
        return response.json()
    except requests.exceptions.Timeout:
        return {"error": "Request timed out"}
    except requests.exceptions.HTTPError as e:
        return {"error": str(e)}
```

### 5. Memory Management

```python
# Monitor memory usage
stats = requests.get("http://localhost:6930/api/v1/models/cache/stats").json()

if stats["gpu_memory_used_mb"] > 5000:
    # Unload least-used models
    unload_model("rarely-used-model")

# Demote cold contexts to free memory
demote_context(context_id, "cold")
```

---

## API Endpoints Summary

| Endpoint | Method | Description |
|----------|--------|-------------|
| `/health` | GET | Health check |
| `/v1/models` | GET | List models (OpenAI format) |
| `/v1/chat/completions` | POST | Chat completion (OpenAI) |
| `/v1/responses` | POST | Chat in the newer format of OpenAI |
| `/v1/completions` | POST | Go on with a text or fill a gap |
| `/v1/embeddings` | POST | Texts as vectors (OpenAI) |
| `/v1/rerank`, `/v2/rerank` | POST | Texts sorted by how well they answer a question (Cohere, Jina) |
| `/v1/messages` | POST | Messages API (Anthropic) |
| `/v1/files` | GET, POST | List or upload files for batches; `/v1/files/{id}` and `/content` for one |
| `/v1/batches` | GET, POST | List or start batches; `/v1/batches/{id}` (GET, DELETE) and `/cancel` for one |
| `/api/v1/models` | GET | List models (extended) |
| `/api/v1/models/load` | POST | Load a model |
| `/api/v1/models/switch` | POST | Switch active model |
| `/api/v1/models/unload` | POST | Unload a model |
| `/api/v1/models/cache/stats` | GET | Cache statistics |
| `/api/v1/backup` | POST | Encrypted backup |
| `/api/v1/backup/check` | POST | Show what is in a backup |
| `/api/v1/backup/restore` | POST | Restore a backup at the next start |
| `/api/v1/generate` | POST | Text generation |
| `/api/v1/vision/generate` | POST | Vision/multimodal |
| `/api/v1/diffusion/generate` | POST | Image generation |
| `/v1/audio/transcriptions` | POST | Speech to text (OpenAI) |
| `/v1/audio/speech` | POST | Text to speech (OpenAI) |
| `/api/v1/contexts/ingest` | POST | Ingest context |
| `/api/v1/contexts` | GET | List contexts |
| `/api/v1/contexts/{id}/query` | POST | Query context |
| `/api/v1/contexts/{id}` | DELETE | Delete context |
| `/api/v1/contexts/{id}/promote` | POST | Promote tier |
| `/api/v1/contexts/{id}/demote` | POST | Demote tier |
| `/api/v1/contexts/stats` | GET | Context statistics |

---

<p align="center">
  <strong>Happy building!</strong>
</p>
