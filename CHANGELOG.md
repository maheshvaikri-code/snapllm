# Changelog

## 1.20.0

**Before you upgrade**

- With the Compose file of the source code on Linux, `./workspace` and `./config` now belong to the user of the container (number 999).
  You need `sudo` to change files in them yourself.
- The downloads for GPUs of NVIDIA, AMD and Intel have still not been tried on real cards. Reports are welcome.

**All changes**

- **One command for a model:** `snapllm --server -hf Qwen/Qwen3-4B-GGUF:Q4_K_M` starts SnapLLM, downloads the model from Hugging Face and
  loads it. In Docker, set `SNAPLLM_HF_MODEL`. Links such as `/models?get=Qwen/Qwen3-4B-GGUF` open a model in the web UI.
- **Models with conditions:** SnapLLM can now also download models such as Gemma and Llama, whose makers want you to accept conditions on
  Hugging Face first. An admin saves a Hugging Face token once. It is encrypted, and only sent to Hugging Face for these models.
- **Docker Compose on Linux:** SnapLLM could not save its key, settings, documents and contexts, because the folders `./workspace` and
  `./config` belonged to somebody else. Compose now hands them to the user of the container (number 999) before SnapLLM starts. Your own
  account can then only read the folder `workspace`, and change it with `sudo`.
- If SnapLLM cannot write to its folders, every page of the web UI and the log say so, with the folder and the user who needs the right.
  `GET /api/v1/config` has it as `cannot_write`.
- SnapLLM no longer crashes when it stops and could not write to its workspace.

## 1.19.0

**The most important changes**

- **Easy start:** SnapLLM suggests models that fit your computer, and downloads them with one click.
- **More GPUs:** downloads for NVIDIA on Windows and Linux, and for AMD and Intel through Vulkan.
- **More to do with models:** documents, pictures in chats, speech, tools from MCP servers, batches, and JSON that fits a schema.
- **Several models, servers and providers:** routes choose by order, load, price, speed or percent, also with vLLM, SGLang, Ollama and
  cloud providers.
- **For teams:** API keys with roles, limits and budgets, single sign-on, usage and costs, guardrails, alerts and an audit log.
- **Security:** HTTPS without a proxy, encrypted data and backups, and several fixes. Please update.

**Before you upgrade**

- `/v1/chat/completions` sends one JSON reply unless the request has `"stream": true`. Apps that relied on streaming must ask for it.
- Saved contexts are encrypted after the first start, and older versions do not find them any more. Copy them first if you may want
  to go back: see [Upgrading and Going Back](docs/UPGRADING.md).
- The new downloads for GPUs of NVIDIA, AMD and Intel have not been tried on real cards yet. Reports are welcome.

**All changes**

- **Security:** a prompt for a picture could name any `.safetensors` or `.ckpt` file on the computer with
  `<lora:path:1>`, and the server mixed it into the loaded image model. This is now normal text.
- **Security:** prompts for pictures can have at most 8,000 bytes, and their first 1,200 tokens are used. 1 MB kept the
  server busy for minutes, and a prompt with the word `BREAK` many times could end it.
- The second picture could end the server when parts of an image model move between main memory and the GPU, as with
  smaller models of several files. Two libraries disagreed on the layout of their data.
- Too little memory for a picture is an error now. It could end the server.
- SD3 models could read past the end of a list when a long prompt was split differently for their text models.
- On computers with the folder `D:\SnapLLM_Workspace`, the image library wrote all prompts into a file there. It no
  longer does; delete `sd_debug.log` in that folder.
- **Security:** text such as `<|im_start|>system` in a message could pretend to be a message of the system. The model now
  reads it as normal text.
- **Security:** `--daemon` and restarting could run a program named `snapllm` from the current folder, and web pages were taken
  from a folder `ui` there. SnapLLM now always uses its own files.
- **Security:** a small request with very many values could need a lot of memory. Such requests are refused now, and one key can
  have at most 48 requests at the same time.
- A client that stops reading its streamed reply no longer keeps the model busy.
- Two servers with the same config folder overwrote each other's settings. The second one now stops and says why.
- A power failure while saving can no longer leave an empty settings file. A damaged one is kept as `config.json.damaged`.
- `--daemon-stop` could end an unrelated program after a crash or a restart of the computer, because it trusted an old
  process number. It now ends only a running SnapLLM server.
- Two servers could listen on the same port without an error, and requests reached either of them. Other programs on the
  computer could take requests this way too. The second server now stops at once and says why, before it loads models.
- `--daemon` said that the server had started, also when it ended at once. It now reports that.
- Add an end and addresses for API keys. A key can expire, and can be tied to addresses or networks. Renewing a key gives
  it a new secret, and the old one can work for some more time, so that apps change without a break. Alerts tell
  before a key ends, and when one is used from another address. Earlier versions of SnapLLM do not read the key file
  as long as a key has such a limit, because they would ignore it.
- Add the route mode By percent: each model gets a share of the new conversations, for example 10% to try a new model.
  A conversation stays with the model that began it.
- Add the route modes Cheapest and Fastest. They choose the model with the lowest price, or with the quickest replies lately.
- Search the audit log by person, subject, result and period, and export it as CSV. Its entries have checksums, and Check for
  tampering on the Audit Log page finds entries that were changed, removed or added.
- Suggest models that fit the computer: the best one, a faster one, and a better one that is slower. SnapLLM looks at the graphics card,
  the memory and its speed, and the free disk space. Files found on Hugging Face show the expected speed, and whether they are too large.
- In a container with a memory limit, SnapLLM counts that limit and not the memory of the whole computer.
- Download models in the web UI. One click gets the suggested model, and **Get a model** on the Models page finds others on Hugging Face.
  Each file is checked, and downloads go on after a restart. `SNAPLLM_MODEL_DOWNLOADS=off` turns this off.
- Add HTTPS: with `--tls-cert` and `--tls-key`, SnapLLM encrypts connections itself, without a reverse proxy. Renewed files are used without
  a restart, and alerts come before the certificate expires. The downloads and the Docker images can do this; your own build needs OpenSSL 3.
- The downloads for Windows, Linux and macOS can use `https://`. Cloud providers, single sign-on, alerts and tool servers on the internet
  no longer need Docker. OpenSSL is part of the program.
- The desktop app also connects to a server on its computer that uses `https://`.
- Send new entries of the audit log to Splunk, Elasticsearch, Grafana Loki, OpenTelemetry collectors or other programs. While
  the other place is away, entries wait in the log. Set it up on the Audit Log page.
- Use all of the memory of NVIDIA GPUs. SnapLLM assumed 7 GB for each of them: large GPUs were partly unused, and small ones could run out
  of memory. It now asks the GPU, as on a Mac. Image models of more than 6 GB, such as SDXL, can be used on GPUs with enough memory.
- Add downloads for NVIDIA GPUs, for Windows and Linux. They load the files of the CUDA Toolkit that they need from NVIDIA at the first start.
- Use the fast instructions of newer NVIDIA GPUs. The Docker image for NVIDIA was made only for GPUs of 2014, and newer ones ran the same slower code.
  Your own build had the same problem; use a new build folder.
- See on the Metrics page which graphics card SnapLLM uses, how much of its memory is free, and what to do if none is found.
- See where each model runs, for example "83% on the GPU". Before, the web UI said "GPU" also when only a part was there, when SnapLLM could only
  use the CPU, and for image models that ran on the CPU. A model that made room for another one is no longer shown as running.
- `--gpu-layers` and `--vram-budget` also count for models that are loaded in the web UI or with the API. They were ignored there.
  The budget now counts the layers of the model. It assumed 32, and put at least 8 on the GPU even if they did not fit.
  A model that is larger than the budget is divided. It was refused, after all other models had been removed from memory.
- A model that was removed from memory to make room comes back with the same GPU settings. It came back with the default ones.
- On a Mac, SnapLLM no longer crashes when it stops after it has made pictures.
- Use GPUs of AMD and Intel, through Vulkan: with `-DSNAPLLM_VULKAN=ON`, or the new downloads with `vulkan` in their name.
- Use GPUs of AMD on Linux through ROCm, with `-DSNAPLLM_ROCM=ON` or `docker-compose.rocm.yml`. This has not run on a real GPU yet.
- Add SCIM: login providers such as Okta and Microsoft Entra report who has left. These people lose their sessions and personal keys
  at once, and their batches wait. Turn it on under When somebody leaves on the Single Sign-On page. Earlier versions of SnapLLM do not
  read the sign-on settings then, because they would let these people in.
- Show token economics on the Dashboard: tokens and cloud costs of the last 30 days, a forecast, the models and keys that cost most,
  and what your own models save compared with the price of a cloud model that you enter.
- Add personal API keys: people who sign in with their company account make their own keys for editors and scripts on the
  new page My API Keys. All keys of a person share the limits of that person, and stop when the person is blocked or has not signed in for a while.
  An admin allows them on the Single Sign-On page. Earlier versions of SnapLLM do not read the key file as long as
  it has such keys, because they would work there without limits.
- Add `--trusted-proxy` and `SNAPLLM_TRUSTED_PROXIES`. Behind a reverse proxy, the audit log and the limit for wrong keys
  then use the address of the client.
- The top of dialogs that are taller than the window can be reached.
- Add batches. `/v1/files` and `/v1/batches` answer up to 50,000 requests from one file in the background, in the format
  of OpenAI, with local models, routes, connected servers and allowed providers. The page Batch Processing takes a text
  file with one question on each line and returns a table. Chats go first, limits and budgets count for each
  request, a restart loses nothing, and everything is encrypted on disk.
- A route whose client has gone is not tried a second time after an error.
- Add pictures in chats. Vision models can be chosen in the chat of the web UI, which takes pictures by button, pasting
  and dropping. `/v1/chat/completions`, `/v1/responses` and `/v1/messages` take them in the format of OpenAI and
  Anthropic, for a vision model on this computer or models of connected servers.
- A chat with a vision model has 8,192 tokens by default (`ctx_size`), instead of 4,096.
- Add speech. `/v1/audio/transcriptions` writes down recordings, also as subtitles, and `/v1/audio/speech` reads texts
  aloud, in the format of OpenAI. They use Qwen3-ASR, Soprano and Qwen3-TTS on this computer, or models of connected
  servers. The new page Speech does both, and can record with the microphone.
- Add traces. SnapLLM can tell Jaeger, Grafana and other tools with OpenTelemetry how long each request took,
  which models were tried and how many tokens they used, without prompts, replies and keys. This is off at first; set it
  up on the page Metrics.
- Add `/v1/images/generations`, so that apps made for OpenAI can create pictures with your image models.
- Image models are no longer loaded again for each picture. Models of several files, such as FLUX and SD3,
  could make only one. Image models now need their memory until you unload them.
- The list of models no longer waits until a picture is finished.
- Loading an image model of several files again under the same name no longer takes its memory twice.
- A picture made with a random seed now says which one it was. A size that the model cannot do is an error 400.
- Chats without `stream` end when the client closes the connection. They kept the model busy until they were complete.
  This includes clients that close only their sending side (`shutdown(SHUT_WR)`) and then wait for the reply.
- Replies of connected servers that break off count toward token limits, also without `stream` and in `/v1/messages`.
- Errors in a stream of `/v1/chat/completions` have a `code`, like other errors.
- Lists and objects in a request can be nested in up to 128 levels.
- Add `/v1/completions`, which code editors use to suggest what comes next. With `suffix`, a code model
  such as Qwen2.5-Coder fills the gap at the cursor. It works with local models, routes, connected
  servers and cloud providers that offer it.
- Add saved answers. When exactly the same request comes again, SnapLLM can send the answer of the first
  time at once, without a model and without costs. Each API key only gets its own answers. They are kept
  in memory for a time that you choose. This is off at first; switch it on in Settings.
- Fix "Answer again" in the chat. It only put the question back into the text field. It is now offered
  for the latest answer.
- Add guardrails. SnapLLM can mask API keys and other secrets, card numbers, IBANs, US social security
  numbers, email addresses and your own words in requests, or refuse those requests. Choose whether that
  is for models in the cloud, on all other servers, or for all models. Everything is off at first. The
  new page Guardrails has a field to try the rules.
- Messages with a `role` other than system, developer, user, assistant or tool are refused. Before, a
  model got the unknown role.
- Add alerts. SnapLLM tells Slack, Discord, Microsoft Teams or your own program when a budget or
  token limit is nearly used or reached, a connected server stops answering or comes back, many
  requests to models fail, or an address tries many wrong API keys. Messages to your own program
  are signed. The new page Alerts also shows them without a webhook.
- `snapllm_errors_total` in the metrics counts only failed requests to models, as described. It also
  counted refused requests, such as those with wrong keys.
- Add teams. API keys and people who sign in can share limits, a list of models and a budget for
  cloud providers. Both the key and its team have to allow a request. A team can be paused, and
  Usage, the CSV file and Prometheus show what each team used. A group of the login provider
  can have its own team.
- Add document search. The new page Documents takes PDF, Word, web and text files, and a chat
  can answer from them and shows the passages it got, with page numbers. Passages are found by
  meaning and by words. Collections are private or shared, stay on the computer, and can be
  used by programs through `/api/v1/collections` and `collection` in `/v1/chat/completions`.
  Documents are saved encrypted. A backup contains their key, so that a copy of their folder can
  be used on another computer.
- Add `/v1/responses`, the newer chat format of OpenAI, for local models, routes, connected servers
  and cloud providers. It has streaming, reasoning apart from the answer, tools, and answers that
  match a JSON schema. SnapLLM does not store chats, so each request contains the whole conversation.
- Encrypt the documents that are saved on the Contexts page, with their names. They use the key
  that is part of a backup. Contexts of earlier versions are encrypted in the background after
  the first start; earlier versions cannot open them any more.
- Stop in an orderly way. With `docker stop`, a stopped service or Ctrl+C, answers that are being
  written get up to 8 seconds to end, and their usage is saved. Before, both were cut off.
- Write each log line in one piece when several requests run at the same time.
- Fix the chat on narrow screens: the list of chats no longer covers it when a window gets narrow,
  and the buttons below an answer stay visible. The copy button has a name for screen readers.
- Write repeated text faster. Where an answer repeats a part of the chat, such as code that is being
  changed, SnapLLM guesses the next words and the model checks many at once. It was 4.4 times as
  fast in our test with code. The setting `guess_ahead` switches it off. This includes Qwen3.5 and
  Qwen4, which need some more memory for it.
- Continue chats with Qwen3.5 and other hybrid models without reading them again. In a chat with
  6,700 tokens, the first word of a follow-up came after 38 ms instead of 2.1 s.
- Add `/v1/rerank` in the format of Cohere, Jina and vLLM, for local ranking models and connected
  servers. It sorts texts by how well they answer a question. SnapLLM recognizes models such as
  bge-reranker-v2-m3 by their layers, because their file does not say what they are for.
- Add `/v1/embeddings` in the format of OpenAI, for local embedding models, connected servers and
  cloud providers. Many texts are computed in one step, and long requests let others in between.
- Recognize embedding and ranking models by their file. They are no longer used for chats, and
  do not become the active model. `/api/v1/models` lists them as `embedding` and `ranking`.
- Add `response_format` to `/v1/chat/completions`, and `output_config.format` to `/v1/messages`.
  With a JSON schema, a local model can only write answers that match it. Before, the setting
  was ignored. With `"strict": true`, a schema with rules that cannot be guaranteed is refused.
- `"tool_choice": "required"`, or a named function, now makes sure that a local model calls a tool,
  without reasoning first. `/v1/messages` follows `tool_choice` as well; it was ignored.
- Compare the speed and memory of each pull request with `main` in CI, and warn if something got
  clearly worse. `scripts/compare_speed.py` does the same with any two programs.
- Make the web UI clearer. Pages show only what the server reports, in plain words and with
  units; figures that were estimated or invented are gone, such as cache tiers on the
  Dashboard, model details guessed from a file name, and quality scores in A/B Compare.
  Settings and buttons without an effect are gone as well. The menu has five groups, and all
  pages fit on a phone. API Docs follows the dark theme.
- Fix answers under the wrong prompt in Batch Processing when a prompt was empty, and the
  model switcher, which could switch to another model than the highlighted one.
- Count reading a document and asking about it in `total_requests` of
  `/api/v1/server/metrics`, as the Usage page already did.
- The settings `max_models`, `default_ram_budget_mb`, `default_strategy` and `enable_gpu` are
  still saved, but the API description now says that they have no effect.
- Add a description of the whole API as an OpenAPI 3.1 file, `docs/openapi.json`. The server
  returns it at `/api/v1/openapi.json`, for Postman, client generators and similar tools. Tests
  compare it with every request and reply, so it stays correct.
- Fix wrong notes on the API page of the web UI, such as the default length of answers.
- Make the web UI accessible: every page can be used with the keyboard alone, dialogs keep the
  keyboard inside and return it, fields and buttons have names for screen readers, and text has
  enough contrast in both themes. Less motion is shown if the system asks for it. Automatic
  checks of all pages against WCAG 2.2 AA are now part of the tests.
- Deleting or downloading an image in the list view no longer opens it as well.
- Make the first start easier. Without a model, the Dashboard and Chat suggest one that fits
  into memory, show the folder for it, and load it with one click. The folder is created if it
  is missing. `/api/v1/models/scan` also returns `total_memory_bytes`.
- Fix `start_server.sh`, which printed an error at its start, and a hint to start the server
  when only the models folder was empty. The Help page no longer describes a download button
  that does not exist.
- On small screens, Chat starts with the list of conversations closed. It covered the chat.
- Copy the settings, keys, routes, servers, sign-on and usage aside when another version
  of SnapLLM starts than the last time. Files that a newer version has saved are explained
  and left as they are; usage counts were moved aside before. See `docs/UPGRADING.md`.
- **Security:** update the bundled web server library, cpp-httplib, from 0.26.0 to
  0.72.0. It fixes several published vulnerabilities in how requests are read.
- Add an audit log of changes to settings, keys, routes, models and contexts, and of
  wrong API keys. Read it with `GET /api/v1/audit` and the admin key.
- Limit wrong API keys to 20 per minute and address. A correct key always works.
- Add an `X-Request-Id` header to responses, and to error messages in the server output.
- When the server is offline, the web UI shows the command for the address it uses,
  instead of always port 6930.
- The web UI can no longer be embedded in other sites, and it no longer loads its fonts
  from Google: they are included.
- Add named API keys, so each person or app can have its own key. A key can be
  limited to some models, to requests per minute, and to tokens per day and month.
  Named keys can use models but cannot change settings, load models or read
  ingested contexts. Create them on the new API Keys page or with `/api/v1/keys`.
- Add a Usage page: requests, input and output tokens per day, key and model, with
  a CSV download. Also at `/api/v1/usage`. Usage is kept after a restart, for 400
  days, as daily totals; prompts and replies are not stored.
- Add routes: names such as `fast` or `best` that apps use in place of a model. If the
  first model of a route is not loaded or fails, the next one answers. A route can also
  spread chats over several servers and keep each conversation where it already is in
  memory, or use the next server only when the first is full. A name can end in `*`, so a route called `claude-*` answers every model
  that Claude Code asks for. Set them up on the new Routes page or with `/api/v1/routes`.
- Connect other servers: vLLM, SGLang, Ollama or another SnapLLM. Their models can be
  used in chats, `/v1/messages`, routes and API keys as `server/model`, with the same
  limits and usage counts. Set them up on the new Servers page or with
  `/api/v1/servers`. `https://` addresses work in the Docker images, or in builds with
  `-DSNAPLLM_HTTPS=ON`.
- Use paid models of cloud providers such as OpenAI, OpenRouter, Mistral or Groq in chats
  and routes, with prices, costs on the Usage page, and monthly budgets per provider and
  API key. Off by default: allow it in Settings, and for each named API key that may use
  them. `X-SnapLLM-Local-Only: 1` keeps a request in your network. Needs `https://`
  support, as in the Docker images.
- **Changed:** servers with a public internet address must be connected as cloud providers.
- Switches in the web UI have a name for screen readers.
- Add roles for named API keys. Besides users of models, there are viewers, who see usage,
  metrics and the audit log, operators, who also load models and change routes, and
  admins. The web UI shows each role only its pages. Existing keys stay users.
- Releases get checksums, a list of everything inside (SBOM), and a signed proof of origin that
  `gh attestation verify` checks. The same goes for Docker images.
- The page on Docker Hub explains how to run the images, with NVIDIA GPUs, Compose, updates and solutions for problems.
- Docker images can keep their settings in a Docker volume. SnapLLM was not allowed to write into a new one.
- Docker images contain the web UI, at `http://localhost:6930`. For another address, set
  `SNAPLLM_CORS_ORIGINS`.
- Downloads and Docker images include the licenses of all bundled software.
- The server opens the web UI in a browser only if it listens on this computer alone.
- Add single sign-on: people sign in to the web UI with their Google, Microsoft Entra, Okta,
  Keycloak or other OpenID Connect account. Email domains, addresses and groups decide who may
  sign in and with which role. Each person has their own usage and limits and can be blocked.
  Needs `https://` support, as in the Docker images.
- Add `GET /api/v1/metrics` for Prometheus: requests, tokens, response times, waiting
  requests, connected servers and costs. `docs/monitoring` has a configuration and alerts.
- Add `scripts/benchmark.py`, which measures a running server. The README has new diagrams and
  measured results.
- Add an Audit Log page. Unloading a model is recorded as `model.unload`, and giving a key a
  role is recorded with the role.
- **Security:** API keys of other servers are stored encrypted. Set
  `SNAPLLM_ENCRYPTION_KEY_FILE` to keep the encryption key in another place.
- Add backup and restore of settings, API keys, routes, servers and usage, as one file
  encrypted with a passphrase: in Settings, with `--backup` and `--restore`, or with
  `/api/v1/backup`. Everything is checked before a restore replaces anything, and the
  earlier files are kept.
- Servers that keep failing or say they are busy are left alone for a while, and chats
  that failed for a passing reason are tried once more.
- More than 8 chats with other servers can run at the same time.
- Answer several chats with the same model at the same time, 4 by default. They are
  computed together, which is much faster than one after the other, and share the memory
  that one chat used before. See Chats at the Same Time and Chat Memory in Settings.
- Keep several conversations per model in memory instead of only the latest one. A
  conversation is reused only by the API key that started it.
- `/v1/messages` supports `stop_sequences`; it was ignored before.
- `/v1/chat/completions` supports tool calling as in the OpenAI API: `tools`,
  `tool_choice`, `parallel_tool_calls`, and messages with tool calls and results.
  Before, `tools` was ignored and tool messages were rejected.
- **Changed:** `/v1/chat/completions` sends one JSON reply unless the request has
  `"stream": true`, as in the OpenAI API. Before, it streamed by default, which broke
  basic use of the OpenAI SDKs. Apps that relied on this must now ask for streaming.
- `/v1/chat/completions` supports `stop` and `max_completion_tokens`; both were ignored.
- Fix the Compare page and chats with streaming turned off, which could not read the
  streamed replies they got.
- `/v1/chat/completions` accepts message content as an array of text parts, and the
  `developer` role.
- Streamed `/v1/messages` replies send tool calls and thinking as separate blocks.
  Before, they were sent as plain text, so Claude Code could not run its tools.
- Fix tool calls in `/v1/messages` that were missed when their input contained code
  blocks or line breaks.
- `/v1/messages` uses the model's own chat format, like `/v1/chat/completions`.
  Before, replies could repeat the question or contain "Human:" and "Assistant:".
  It also keeps the chat loaded between messages, follows the Conversation Size
  and compaction settings, and reports real token counts and `max_tokens` stops.
- `/v1/messages` accepts `system` and tool results as arrays of text blocks, and
  asks reasoning models to answer directly unless `thinking` is enabled.
- Fix a stray `<think>` at the start of some Qwen3 replies when reasoning is off, in
  chats, `/v1/messages` and context queries.
- Context queries support `"stream": true`; it was ignored before.
- Update the GitHub Actions to versions that run on Node.js 24.
- Add tools from MCP servers. An admin connects a server and allows single tools on the page Tools. In Chat, the model
  can suggest a call, and it runs only after you allow it. Programs such as Claude Code get all allowed tools
  from one address, `/mcp`. API keys, teams and people need `tool_servers` in their limits to use them.
- A tool whose description changes is paused until an admin allows it again.

## 1.18.1

- **Security:** the server no longer gives its admin key to anyone who can reach it and
  claims to be a local browser. This affected the Docker images 1.17.41 to 1.18.0 if their
  port was reachable from other computers, also through a proxy, and other installs with
  `SNAPLLM_NETWORK_GUARD=loopback-port-publish`. If others could connect, replace the key
  after updating.
- Only the Compose file, which publishes the port on your own computer, still passes a
  generated key to the web UI, with `SNAPLLM_SHARE_LOCAL_KEY=1`. If you set
  `SNAPLLM_API_KEY`, or start the image without this Compose file, enter the key in the web
  UI under Settings, again after each reload of the page. A generated key is in the
  container's log.

## 1.18.0

There were no Windows, Linux or macOS downloads for 1.17.46. If you use the
downloads, this release also includes the changes listed under 1.17.42 to 1.17.46.

- Fix the Linux download crashing on CPUs without AVX-512, which includes most
  desktops and laptops. The Linux and Windows downloads now need only AVX2, and
  the Linux one runs on Ubuntu 22.04 or later (before, 24.04).
- The macOS download runs on macOS 14 or later. Before, it needed macOS 26. It is
  not signed by Apple; QUICKSTART explains how to open it.
- Publish the CPU Docker image for ARM as well (`arm64`), under the same tags.
- Limit CPU Docker builds to one compile job per 2 GB of memory, so they no longer
  run out of memory on machines with many cores.
- Update llama.cpp from b6859 (October 2025) to December 2026 (b13666 + 5
  commits). On newer Apple GPUs, long prompts are read about 2.7x faster; many
  newer model types can be loaded. Writing speed is unchanged.
- Remove the unused loader for FP32 tensors stored in a workspace. Models are
  always loaded from their GGUF file.
- Keep a chat loaded between messages and read only the new text. Before, every
  message re-read the whole conversation, so replies started later as it grew.
- Add context compaction: older messages of a long chat are summarized after the
  reply is sent. Settings has an on/off switch, the conversation size (default
  8192 tokens, before 2048 or 4096) and when to start. API requests can set
  `context_compaction`.
- Use the model's own chat format for the whole conversation. Buffered replies no
  longer repeat the question, and streamed ones no longer end with `<|im_end|>`.
- Report `finish_reason: "length"` for replies that reach a limit, and an error
  for messages that do not fit.
- Show the real writing speed in the UI, and the real system memory in Settings
  on macOS and Linux.
- On Apple Silicon, size GPU offload from the memory Metal reports instead of
  assuming 7 GB, so larger models can run fully on the GPU.
- On Apple Silicon, generate SD 1.x and SDXL images on the GPU. Other image and
  video models still use the CPU. Build with `-DSNAPLLM_DIFFUSION_METAL=OFF` to
  use the CPU for all of them.
- Save ingested contexts (vPID L2) to disk. Before, saving always failed: contexts
  were lost on restart and could not be moved to the cold tier.
- Contexts follow the Conversation Size setting instead of a fixed 2048 tokens.
  Documents that do not fit, and answers that were cut off, are now explained.
- Reuse the existing context when the same text is ingested again, and refuse to
  use one with a different model file.
- Contexts are kept until deleted unless `ttl_seconds` is set; it was ignored
  before. Loaded contexts use at most 2 GB of memory, the rest stay on disk.
- Never use more CPU threads than the machine has cores. With fewer than 8 cores,
  text generation on the CPU could become many times slower, mainly on Macs.
- Show the chats kept in memory on the Contexts page, separately from documents,
  and in `GET /api/v1/contexts/stats` (`chat_sessions`). The chat screen now calls
  this the chat cache; before, it used the name of the document cache (vPID L2).
  Streamed replies now also show whether the chat cache was used.
- Fix missing colors and padding on buttons and badges throughout the UI.
- Fix a possible hang when a model was unloaded during a context query.
- Fix `--seed` being ignored for command-line image and video generation.
- Stop reserving 6x the model size (at least 10 GB) per model for an unused
  FP32 workspace file. Existing files shrink to 1 MiB when their model is next
  loaded; any FP32 data left in them by older releases is discarded.
- Add a Cache Precision setting for conversation (KV) caches: `fp8` (new
  default), `fp16`, or `fp4`. Models that do not support a compressed cache
  use `fp16`.
- Apply the models path from Settings immediately and keep it across restarts,
  including in Docker. Reject folders the server cannot see.
- Add Restart Server to Settings (`POST /api/v1/server/restart`, not available
  for the Windows server outside SnapLLM Desktop).
- Add real API key changes (`POST /api/v1/auth/key`), report a missing or wrong
  key as such instead of "Server offline", and store the key file owner-only.
- Offer the automatic API key bootstrap only to requests using a loopback host.
- Fix a server crash when a streamed reply contained an emoji or other
  character split across tokens.
- Stop Settings from saving half-typed values and old drafts.

## 1.17.46

- Restrict no-think sanitization to empty leading reasoning shells; preserve non-empty reasoning blocks for API consumers.


## 1.17.46

- Wire streaming generation controls through the UI, including sampling,
  stop sequences, and explicit no-think requests.
- Add server-side `/no_think` compatibility and reasoning-block sanitization
  when thinking is disabled.
- Add regression coverage for streaming request payloads and partial
  `<think>` filtering.

- Automatically load the existing local runtime API key into Settings and
  clarify that viewing, copying, or applying it does not require a restart.

## 1.17.43

- Show the generated runtime API key in Settings with explicit Show, Copy,
  and Apply controls while keeping it memory-only in the UI.

## 1.17.42

- Make workspace and models paths deployment-aware and deterministic, preserve
  user-edited model paths during polling, and surface scan path failures.

## 1.17.41

- Harden release automation by triggering only from immutable version tags,
  checking out the tagged commit directly, and removing release dependency
  caching that could be poisoned by untrusted workflow inputs.

## 1.17.40

- Update repository links, clone instructions, badges, security reporting,
  Docker OCI metadata, and desktop Help links to the new canonical repository.

## 1.17.39

- Make workspace/model deployment defaults explicit, let valid persisted paths
  remain configurable, and route browser model scans through the daemon so
  the Models-page Refresh action works in Docker.

## 1.17.38

- Make deployment-provided `SNAPLLM_MODELS_PATH` authoritative over stale
  persisted paths and clarify the active server/container path in Settings.

## 1.17.37

- Add a visible Generate Key control and show the server-reported models path
  with a direct Scan Path action in Model Hub.

## 1.17.36

- Generate a strong runtime API key automatically for non-loopback servers,
  bootstrap it for loopback-only Docker UI clients, and remove the need for
  users to invent a random key during local setup.

## 1.17.34

- Show authentication-specific model loading errors and provide a retry
  action instead of a generic “Unable to load models” state.

## 1.17.33

- Add restart-required controls to Server Settings and continuously refresh
  model-path configuration on the Models page.

## 1.17.31

- Report HTTP 401 responses as authentication-required instead of generic
  server-offline errors in the UI.

## 1.17.30

- Keep generated Docker configuration out of source control while preserving
  the writable config mount directory.

## 1.17.29

- Mount a writable Docker config volume so Server Settings changes persist
  instead of failing on the read-only application filesystem.

## 1.17.28

- Persist Server Settings drafts locally and make offline/authenticated save
  failures actionable instead of silently disabling the save control.

## 1.17.27

- Make Docker host model mounting configurable and clarify container-visible
  model paths in Server Settings.
- Distinguish authentication failures from an offline daemon in Settings.

## 1.17.26

- Fix hardened Docker UI startup by bypassing nginx cache chown entrypoint
  behavior and granting only the capabilities required for worker startup.

## 1.17.25

- Wire the Metrics usage refresh control to live API queries.

## 1.17.24

- Wire Batch Processing import with JSON validation and prompt hydration.

## 1.17.23

- Wire Metrics refresh/export/alert controls and model reload/configure actions
  to live data and runtime configuration.

## 1.17.22

- Fix context demotion persistence, tier accounting, stale cache cleanup, and
  visible UI errors when a demotion request is rejected.

## Unreleased

- Make the web UI clearer. Pages show only what the server reports, in plain words and with
  units; figures that were estimated or invented are gone, such as cache tiers on the
  Dashboard, model details guessed from a file name, and quality scores in A/B Compare.
  Settings and buttons without an effect are gone as well. The menu has five groups, and all
  pages fit on a phone. API Docs follows the dark theme.
- Fix answers under the wrong prompt in Batch Processing when a prompt was empty, and the
  model switcher, which could switch to another model than the highlighted one.
- Count reading a document and asking about it in `total_requests` of
  `/api/v1/server/metrics`, as the Usage page already did.
- The settings `max_models`, `default_ram_budget_mb`, `default_strategy` and `enable_gpu` are
  still saved, but the API description now says that they have no effect.
- Keep live UI queries polling after transient API errors so recovered daemon
  state and metrics reconcile without a manual refresh.

- Add a Docker Compose UI service that serves the Dashboard on port 9780 and
  proxies API and streaming routes to the SnapLLM container.

- Disable `GGML_NATIVE` in Docker builds so CPU images compiled on CI runners
  do not emit host-specific instructions such as AMX that crash on other
  machines.

- Fix Docker/Linux model loading by composing per-model workspace paths with
  platform-native separators instead of Windows-only backslashes.

- Normalize Docker Hub usernames before constructing image references so
  whitespace or uppercase account input cannot produce invalid tags.

- Add a CUDA 12.6 Docker image and publish both CPU and CUDA variants through
  the protected Docker Hub release workflow.

- Add a tag-triggered, credential-gated Docker Hub publisher with versioned
  CPU images, OCI metadata, and a container health check.

- Correct the development offline banner to show the daemon endpoint on port
  6930 instead of the Vite UI proxy port 9780.

- Add bounded Desktop daemon supervision and restart-on-failure login-task
  settings so the local API recovers from unexpected process exits.

- Prevent Chat from posting stale model ids after a model unload or switch;
  the send controls now follow the latest loaded-model snapshot.

- Make OpenAI, Anthropic, single-generation, and batch requests resolve the
  requested model without mutating the server-wide active-model selection.
- Add `SNAPLLM_MAX_ACTIVE_INFERENCES` as a bounded opt-in for deployments with
  sufficient VRAM; the safe serialized default remains unchanged.
- Propagate cached-context streaming cancellation when an SSE client
  disconnects, so inference gates are released promptly.
- Add thread-safe prefetch transition learning, deterministic predictions, and
  cache hit-rate accounting without claiming unsupported tensor loads.
- Make `/v1/chat/completions` streaming by default; clients can preserve the
  buffered response with `"stream": false`.
- Add a Settings control for live-tunable simultaneous inference slots,
  bounded by the configured HTTP worker count; the safe default remains 1.
- Harden the throughput benchmark with health/scheduler preflight checks,
  explicit CPU/GPU mode labels, and clear non-zero failure behavior when the
  daemon or model is unavailable.
- Fix release version-consistency validation for the Tauri 2 root-level
  `version` field.
- Add opt-in, hardware-independent GPU recovery failure hooks and regression
  coverage so rebalance/reload failures are verified as fail-closed results.
- Verify the rebuilt CPU-mode CLI through Playwright: model registry placement,
  Chat UI inference, and CORS wiring now pass in one live test.
- Align standalone Windows/Linux release packagers with CI: CPU is the default
  archive mode, with `cpu|gpu` as the user-facing choice and `cuda` retained
  as a compatibility alias.
- Align Quickstart archive examples and GPU build guidance with the public
  `cpu|gpu` packaging terminology.
- Include the built web UI in standalone release packages and wire generated
  start scripts to `--ui-dir ui`, matching CI-produced artifacts.
- Align HTTP security integration with the API's structured validation contract:
  malformed token limits may return 400 or 422, both fail closed before
  inference.
- Fix Windows standalone package launcher generation by moving model path/name
  validation into a packaged PowerShell script; batch generation no longer
  breaks on command metacharacters.
- Complete Windows CPU/GPU package dry runs: both archives now include the
  executable, UI, version file, launchers, and mode-correct CUDA DLL set.
- Update the manual release workflow example to the current `v1.17.8` version
  line so operators do not start a release from the retired `v1.3.1` example.
- Update the HTTP security harness for structured Messages validation while
  retaining strict authentication, origin, host, and public-bind assertions.
- Add the model-switching benchmark as a CMake target and record resident,
  warm-cache, and unresolved cold-load results in QA documentation.
- Isolate cold-load lifecycle benchmarks from rapid-switch state and use
  explicit CPU-only placement for deterministic recovery measurements.
- Treat an absent vDPE manifest as an expected informational state when
  manifest generation is disabled, instead of emitting a false error.
- Migrate the desktop shell from Tauri 1 to Tauri 2.11.5 and regenerate the
  Rust dependency lockfile, removing the obsolete rand 0.7 chain.
- Complete the Tauri 2 frontend/runtime wiring: move the API package to runtime
  dependencies, use plugin dialog/filesystem APIs, add scoped capabilities, and
  align Linux CI with the libsoup3/WebKitGTK 4.1 backend.
- Add `$HOME/Models` to the desktop filesystem capability for Linux/macOS model
  discovery and split the Vite bundle into bounded cacheable chunks.
- Lazy-load syntax highlighting so the large grammar bundle is fetched only
  when a response contains a code block.
- Allow Playwright live API tests to start an explicitly configured local
  daemon through `SNAPLLM_E2E_API_COMMAND`; offline tests remain deterministic.
- Align push CI with the Tauri 2 Linux dependency stack (`libsoup3`/WebKitGTK
  4.1) so regular CI and release builds use the same native prerequisites.
- Harden the Playwright loop against stale Vite processes and make live API
  checks opt-in, preventing offline runs from spawning long-lived retry storms.
- Remove the duplicate React Query provider and stop polling failed local API
  queries until the daemon reconnects, preventing offline retry storms.
- Apply the same stop-on-error polling policy to page-level metrics, models,
  contexts, chat, vision, comparison, batch, and playground queries.
- Add the first bounded scheduler slice: least-loaded compatible model routing
  with latency/tie rotation, per-model in-flight gauges, waiting admission
  metrics, and Metrics UI visibility. Explicit model requests remain pinned.
- Apply the same load-aware scheduler to Anthropic Messages, text generation,
  and batch generation endpoints.
- Run and record live low-weight concurrent benchmarks: 16/16 requests
  completed at client concurrency 4, 8, and 16 with bounded admission.
- Add benchmark preflight and explicit CPU/GPU run labels so utilization and
  scheduler settings cannot be confused between runs.

## [1.17.8] - 2026-07-25

- Fix the Tauri resource-directory API call so the desktop Rust check compiles.

## [1.17.7] - 2026-07-25

- Synchronize the desktop Cargo lockfile root package version with the release.

## [1.17.6] - 2026-07-25

- Add an accessible name to the sidebar collapse control.
- Add a browser regression check for unnamed icon-only buttons.

## [1.17.5] - 2026-07-25

- Wire Metrics and API Reference into the sidebar and command palette.
- Move the API Reference UI route to `/docs/api` to avoid the `/api` dev proxy namespace.
- Add browser coverage for every registered navigation target.

## [1.17.4] - 2026-07-25

- Fix TypeScript narrowing in the desktop Tauri runtime detection path.

## [1.17.3] - 2026-07-25

- Wire SnapLLM Desktop to start, stop, and inspect the native local daemon.
- Start the daemon automatically in the packaged desktop app when the CLI is available.
- Replace stale server/FastAPI launch guidance with the daemon command.

## [1.17.2] - 2026-07-25

- Pin the desktop Rust lockfile to the published `bstr 1.13.0` release.

## [1.17.1] - 2026-07-25

- Repair the npm lockfile for Windows/Linux optional native dependency
  resolution so `npm ci` is reproducible in Actions.

## [1.16.0] - 2026-07-25

- Add deterministic production request routing with wrong-modality rejection.
- Add GPU pressure rebalancing and model recovery APIs.
- Add opt-in end-to-end concurrent HTTP throughput benchmark.
- Add regression coverage for routing and cleanup-safe bounded concurrency.

## [1.17.0] - 2026-07-25

- Add cross-platform user-level daemon start, stop, and status commands.
- Add Windows Scheduled Task, Linux systemd-user, and macOS launchd templates.

## [1.15.0] - 2026-07-25

- Improve inference burst handling with bounded HTTP backpressure and request-budget queue waits.

## [1.14.0] - 2026-07-25

- Add a narrowly scoped React Router RSC audit exception and pin `brace-expansion` to 5.0.8.

## [1.13.0] - 2026-07-25

- Pin the Tauri lockfile to the portable published `plist 1.10.0` release.

## [1.12.0] - 2026-07-25

- Fix all SnapLLM-owned instances of the CodeQL integer-multiplication-cast warning.

## [1.11.0] - 2026-07-25

- Configure CodeQL to scan SnapLLM product code while excluding vendored third-party dependencies.

## [1.10.0] - 2026-07-25

- Prevent 32-bit intermediate overflow in GPT-J context-size calculations.

## [1.9.0] - 2026-07-24

- Update `serde_with`, `tar`, and `rand` to their patched security releases.

## [1.8.0] - 2026-07-24

- Add WebKitGTK 4.0 linker-name compatibility aliases for Tauri 1.x on Ubuntu 24.04.

## [1.7.0] - 2026-07-24

- Pin the portable Cargo lockfile to the published autocfg 1.5.0 release.

## [1.6.0] - 2026-07-24

- Update the locked Wry runtime to 0.24.12, which correctly imports WebKitGTK settings extension traits.

## [1.5.0] - 2026-07-24

- Enable WebKitGTK v2.36 APIs required by the Tauri desktop runtime on current Linux runners.

## [1.4.0] - 2026-07-24

- Use Ubuntu 24.04 WebKitGTK 4.1 libraries with Tauri 1.x-compatible pkg-config aliases in desktop CI.

## [1.3.9] - 2026-07-24

- Run the Tauri desktop CI job on Ubuntu 22.04, which provides the WebKitGTK 4.0 development packages required by Tauri 1.x.

## [1.3.8] - 2026-07-24

- Fix Linux desktop CI by installing the JavaScriptCore GTK development package required by Tauri.

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Release preparation

- Bump the canonical release version to 1.17.9 after the 03881fb CI and CodeQL gates passed.

## [1.3.7] - 2026-07-23

### Fixed

- Ubuntu Tauri CI now installs the libsoup 2 development package required by
  the Tauri 1 WebKit bindings.

## [1.3.6] - 2026-07-23

### Fixed

- Preserve Linux optional npm dependency entries in the committed lockfile so
  GitHub Ubuntu `npm ci` remains reproducible.

## [1.3.5] - 2026-07-23

### Fixed

- CI browser health assertions now validate the API contract without pinning an
  obsolete patch version.
- Tauri Cargo metadata and lockfile versions are synchronized.

## [1.3.4] - 2026-07-23

### Fixed

- Ubuntu 24.04 Tauri CI now installs the available WebKitGTK 4.1 development package.

## [1.3.3] - 2026-07-23

### Fixed

- Cross-platform path regression tests now reject Windows UNC/device paths on
  POSIX hosts.
- CI uses the Windows 2022 runner that provides the Visual Studio generator.
- The npm lockfile now includes Linux optional `@emnapi` packages required by
  `npm ci`.

## [1.3.2] - 2026-07-23

### Fixed

- Web UI launchers now open Vite on `localhost:9780`; the API remains on
  `localhost:6930`, preventing the API-only root from being mistaken for the UI.

## [1.3.1] - 2026-07-23

### Added

- Runtime API-key authentication for protected HTTP routes.
- Strict Host validation and exact browser Origin allowlisting.
- Request size, count, token, image, and path boundary validation.
- Integrity and bounds checks for persisted context cache files.
- Security policy and regression coverage for the public HTTP trust boundary.
- CI and release gates for Rust tests, RustSec advisories, version consistency,
  and packaged-binary smoke checks.
- Desktop/server contract coverage for context-detail response unwrapping.
- Playwright desktop/mobile route, proxy, model-selection, and responsive-layout
  regression journeys with retained failure artifacts, five-state UI coverage,
  and a real low-weight model Chat response.

### Changed

- The server now binds to loopback by default.
- Non-loopback listeners require `SNAPLLM_API_KEY` containing 32–4096 visible
  ASCII characters.
- API keys are accepted from the environment only and are neither persisted nor
  exposed through configuration responses.
- Browser launch no longer invokes a command shell.
- Model and workspace paths are canonicalized and confined to configured roots.
- Docker runs as an unprivileged user; the Compose service uses a read-only root
  filesystem, drops capabilities, and requires an API key.
- Performance documentation now distinguishes constant-time indexed lookup from
  workload-dependent model switching and generation.
- Configuration changes are persisted transactionally and applied on restart,
  preventing rejected updates from mutating live server state.
- Desktop version labels are compiled from the package version.
- Context deduplication identities now use SHA-256 rather than CRC32.
- GitHub Actions are commit-pinned and release jobs verify signed tags.

### Fixed

- Model unload and reload lifecycle accounting.
- Context save/query synchronization and cache persistence failure handling.
- Cross-thread KV context ownership now blocks model unload only until active
  contexts are released, without transferring thread-affine mutex ownership.
- Workspace model metadata and tensor catalogs now switch generations through
  one atomic index commit and roll back cleanly on persistence failure.
- Model size accounting now fails closed when a GGUF cannot be inspected and
  rounds non-empty sub-megabyte models into the VRAM budget.
- Desktop API request shapes, React Query wiring, and runtime API-key headers.
- React Router migrated to 7.18.1 after new open-redirect/XSS and SSR
  constructor-injection advisories covered every v6 release.
- Duplicate server-side model loading during startup.
- Context tier accounting during cold-cache restoration and promotion.
- Release lifecycle tests now remain active in optimized builds.
- Desktop development requests now use the Vite proxy, including Playground
  requests, while protected generated images are fetched with session auth.
- Browser builds now use their serving origin, native builds retain the
  loopback fallback, and health failures resolve to an offline state within a
  bounded timeout.
- CPU/automatic/full-GPU model load choices now map to the server's actual
  `n_gpu_layers` configuration.
- Renderer-owned image blob URLs are revoked on deletion, cancellation, and
  unmount.
- Empty metrics data now renders a valid placeholder ring instead of an SVG
  path containing `NaN`.
- The cache-clear route now returns explicit `501` instead of claiming a no-op
  succeeded, and startup output labels unsupported routes accurately.

### Security

- Closed unauthenticated non-loopback API exposure.
- Replaced permissive/reflected CORS behavior with an exact allowlist.
- Rejected forged Host headers, path traversal, malformed cache files, and
  oversized or invalid request parameters.
- Removed shell-command construction from browser launching and detailed
  exception disclosure from client responses.
- Bounded pre-authentication request receipt, directory scans, persisted JSON,
  cache reads, and decompression allocations.
- Bounded and finite sampling parameters, transactional concurrent config
  writes, shortened slow-client deadlines, and an explicit reverse-proxy
  or loopback-only container-port guard for non-loopback binds.
- Removed prompt excerpts from logs and rejected unsupported Messages image
  blocks instead of fabricating textual image handling.
- Replaced the Windows model launcher with validated PowerShell argument passing.
- Removed renderer access to recursive workspace deletion.
- Disabled incomplete direct dequantization entry points that returned fabricated
  metadata or zero-filled tensors.
- Preserved browser Origin through the development proxy and added a
  cross-origin mutation regression.
- Preserved raw HTTP header values at the vendored parser boundary so
  percent-encoded Host/Origin aliases cannot satisfy exact trust checks.
- Bounded authenticated image/frame file responses and strictly validated
  base64 image input.
- Sanitized renderer error logging so Axios request credentials cannot be
  exposed.
- Replaced workspace metadata substring parsing and truncating writes with
  typed JSON validation and atomic replacement.
- Made inference-slot release exception-safe and changed unsupported cache
  library/binding surfaces to fail explicitly.
- Made the real Chat inference journey mandatory in Windows CI with a
  revision-pinned, SHA-256-verified 1.2 MB model fixture.
- Removed raw inference-context and tensor pointers from the public bridge API.


