# Security Policy

## Supported versions

Security fixes are developed on the default branch and included in the next
release. Only the latest released version is supported after a fix ships.

## Reporting a vulnerability

Please do not open a public issue for a suspected vulnerability. Use
[GitHub private vulnerability reporting](https://github.com/maheshvaikri-code/snapllm/security/advisories/new)
and include:

- the affected version or commit;
- the operating system and build configuration;
- a minimal reproduction;
- the security impact and any known preconditions; and
- whether the issue is already being exploited or publicly discussed.

Do not include real API keys, private model data, or other credentials. We will
acknowledge the report through the advisory and coordinate disclosure after a
fix is available. If private reporting is unavailable, open a public issue that
contains no exploit details and asks a maintainer to establish a private
channel.

## Deployment baseline

SnapLLM is local-first and listens on loopback by default.

- A non-loopback bind requires `SNAPLLM_API_KEY` with 32–4096 visible ASCII
  characters. Supply it only through the process environment.
- Without `SNAPLLM_API_KEY`, SnapLLM may create an admin key, and keeps it in a file that only its owner can read. The log
  names this file but does not show the key.
- **Model downloads:** admins and operators can download models from Hugging Face. Files are checked against its checksums, and nothing
  comes from other servers. Turn it off with `SNAPLLM_MODEL_DOWNLOADS=off`. A model file is data that a large library reads, so use
  models of makers you trust.
- **Hugging Face token:** optional, for models with conditions. Only admins can save it. It is encrypted, never shown or logged, and sent only
  to Hugging Face for files of such models. Use a token of the type "Read". Operators can download every model that this account may have.
- **Shared computers:** signing out deletes the chats, pictures and agents that the web UI keeps in the browser.
- Connections are not encrypted unless you give SnapLLM a certificate with `--tls-cert` and `--tls-key`
  (TLS 1.2 or later), or use a reverse proxy with HTTPS. Only its owner should be able to read the key file.
- Non-loopback binds without a certificate also require `SNAPLLM_NETWORK_GUARD=reverse-proxy`, which
  asserts that a proxy enforces connection, request-rate, and per-client
  limits. Containers published exclusively on host loopback may instead use
  `loopback-port-publish`; this value is not valid for a public host mapping.
- With `SNAPLLM_SHARE_LOCAL_KEY=1`, which only the Compose file sets, the web UI gets a
  generated admin key without asking for it. Anyone who can connect can get it too, so remove
  the setting before others can reach the server. A key from `SNAPLLM_API_KEY` is never
  given away, nor any key by a server with a certificate. **Versions 1.17.41 to 1.18.0 gave the admin key to anyone who could reach a
  server with `SNAPLLM_NETWORK_GUARD=loopback-port-publish`, the default of the Docker
  images.** Update to 1.18.1 or later, and replace the key if others could connect. If you
  cannot update yet, set `SNAPLLM_NETWORK_GUARD=reverse-proxy`. See the
  [advisory](https://github.com/maheshvaikri-code/snapllm/security/advisories/GHSA-vvqh-pmjr-p6h8).
- Authenticate protected routes with `Authorization: Bearer <key>` or
  `X-API-Key: <key>`. The `/` and `/health` endpoints are intentionally public.
- Named API keys have a role: user, viewer, operator or admin. Give each person and app the
  lowest one that works. What a role does not include is refused. Only admins can change
  settings, keys and connected servers. An admin key can do everything the server's own
  admin key can.
- Named API keys can end at a time you choose, and can be tied to addresses or networks. If a key may have leaked, renew
  it and stop the old secret at once; its limits and usage stay. SnapLLM believes `X-Forwarded-For` only from proxies
  that you name with `SNAPLLM_TRUSTED_PROXIES`, and refuses keys that are tied to addresses if another proxy hides the
  client. The admin key has no end and works from everywhere, so use named keys for everything else.
- With single sign-on, the login provider decides who somebody is, and an admin decides who
  may sign in and with which role. Only confirmed email addresses count. SnapLLM uses the
  authorization code flow with PKCE. It relies on the `https://` connection to the provider
  instead of checking the signature of the ID token.
- Sessions are kept in memory only and end after 8 hours by default. The session cookie
  cannot be read by scripts and is not sent from other sites. A role that was taken away at
  the provider counts from the next sign-in; block the person to end access at once.
- Personal API keys are off until an admin allows them. They only use models, also those of admins, and cannot make other
  keys. They stop some days after the last sign-in of their owner, 30 to 365 in the web UI. **Until then they keep working
  for somebody who has lost their account at the provider,** so turn on SCIM, block the person in SnapLLM too, or choose a
  short time.
- With SCIM, the login provider reports accounts that are deactivated or deleted, and these people lose access at once. The token
  for it can only take access away. SnapLLM stores only its hash, and API keys do not work there. `sign_on.json` then has the
  names and email addresses of the reported accounts.
- `/api/v1/metrics` needs a key too. It contains names of models and servers, but no
  prompts and no names of API keys.
- Changes to the server and wrong API keys are recorded in `audit.log` next to the
  config file, readable by the owner only. Read it with `GET /api/v1/audit`.
- `GET /api/v1/audit/check` finds entries that were changed, removed or added by somebody without the encryption key. A log
  that was replaced as a whole looks new, and after a crash the end can be cut off unnoticed. So send
  copies to [another place](DEVELOPER_GUIDE.md#copies-in-another-place), or export it regularly.
- Copies of the audit log have names of people and keys, and addresses of clients. The headers with the token of the other place are
  stored encrypted, are not shown, and are never sent to another address. Give that token only the right to add entries.
- The web UI cannot be embedded in other sites and loads nothing from outside servers.
- Chats go to another server only if the request names one of its models, or a route
  with one. `http://` is allowed only for this computer and private networks; the
  public internet needs `https://` with a valid certificate. Link-local and cloud
  metadata addresses are refused, and redirects are not followed.
- Cloud providers are off by default and none is contacted until an admin allows them.
  Named API keys need a permission of their own to use them, and
  `X-SnapLLM-Local-Only: 1` keeps a single request in the network. A model server in the
  network that forwards chats to the internet by itself cannot be detected.
- API keys of other servers in `servers.json` and `tool_servers.json`, and the client secret for single sign-on in
  `sign_on.json`, are encrypted next to the config file and are never returned or logged. The encryption key is in `encryption_key` in the same
  folder, readable by the owner only, so someone who can read the whole folder can decrypt
  them. Set `SNAPLLM_ENCRYPTION_KEY_FILE` to keep it elsewhere.
- Documents with their vectors, and saved contexts, are encrypted in the workspace, including their
  names, and a changed or exchanged file is not opened. Contexts of version 1.18.1 and earlier are
  encrypted after the first start. The key is in `document_keys.json`, encrypted with the same
  encryption key, so the limits above apply to it too. A backup contains it.
- Backups are encrypted with a passphrase (Argon2id and XChaCha20-Poly1305). They contain
  the API keys of other servers, the client secret for single sign-on and the key for documents and contexts, so choose a passphrase that cannot be guessed.
- Browser access uses exact Origin allowlisting. Configure additional trusted
  origins with `--cors-origin` or `SNAPLLM_CORS_ORIGINS`; do not expose an
  untrusted origin.
- Requests are subject to Host validation and bounded payloads. Model and
  workspace paths must remain within their configured roots.
- Header and request reads use a short deadline to limit slow-client resource
  exhaustion. Remote deployments still require a protective reverse proxy
  with connection, request-rate, and per-client limits.
- Use HTTPS and network access controls for any remote deployment, with a certificate
  for SnapLLM or a reverse proxy.
- The downloads contain OpenSSL. Its security updates reach them with a new release of
  SnapLLM, so keep SnapLLM up to date.
- Run the container as its included unprivileged user, keep model mounts
  read-only, and do not publish the Compose port beyond loopback unless remote
  access is intentional.

API keys protect the SnapLLM listener; they do not make untrusted model files,
prompts, generated content, or host-mounted directories safe. Treat those as
untrusted inputs and grant the process only the filesystem access it needs.

Model-generated tool calls are untrusted data, not authorization. Applications
must allowlist tool names, validate arguments against strict schemas, and
require human approval before consequential, external, privileged, destructive,
or paid actions. Never dispatch generated names or arguments directly to a
shell, SQL interpreter, filesystem primitive, or network client.

Files and answers of [batches](DEVELOPER_GUIDE.md#batches) are encrypted in the workspace and can be read only with the
key that uploaded them, not by admins. The rights and limits of that key are checked again for each request.
Answers come from a model: treat them, and tables made of them, as untrusted.

The chat page asks a person before each call of a tool. Programs that use `/mcp` or `/api/v1/tools/call`
decide themselves, so give their API keys only the tool servers that they need. See
[Tools from MCP Servers](DEVELOPER_GUIDE.md#tools-from-mcp-servers).

## Where downloads come from

Releases since 1.19.0 have checksums, a list of everything inside (SBOM), and a signed
statement about the commit and workflow that built them. See
[Verify a download](README.md#verify-a-download). `external/libraries.json` lists the bundled
C and C++ libraries with their versions. CI fails if a listed version does not match, or if a
library is missing from the list.

## Public disclosure

Please allow maintainers time to investigate and release a fix before public
disclosure. Coordinated disclosure details will be recorded in the private
advisory and, after release, in the changelog or a public security advisory.
