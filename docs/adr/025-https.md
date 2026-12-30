# ADR 025: SnapLLM answers https:// itself

## Decision

With `--tls-cert` and `--tls-key`, SnapLLM answers only `https://`, with OpenSSL and TLS 1.2 or later. It reads the files again every
5 seconds and uses renewed ones for new connections. A server that others can reach then needs no `SNAPLLM_NETWORK_GUARD`.

## Reasons

- **A reverse proxy is too much for many.** Without one, API keys and chats crossed the network readable. A proxy still works as before.
- **Never unencrypted by mistake.** If only one file is named, a file is wrong, an option or variable is empty, or the build has no OpenSSL, SnapLLM does not start. It has no second
  port for `http://`: an app that uses it would have sent its key before being sent to the other address.
- **Reading instead of a signal.** Files are compared by content, because certbot changes symbolic links and Windows has no signals.
  Certificate and key are written one after the other, so a problem counts only when it is seen twice.
- **Chosen for each connection.** The function of the HTTP library for new certificates keeps the old intermediate ones. Let's Encrypt changes these, and
  clients would then refuse the connection.
- **No certificate made by SnapLLM.** Browsers warn about those, and people get used to ignoring the warning. mkcert does it properly.
- **Tried before it is used.** OpenSSL refuses weak keys only in a connection, so each pair is tried first. An expired certificate does not
  replace a valid one, and SnapLLM does not restart from the web UI while the files are bad.
- **No admin key without asking.** The Compose file lets the web UI on the same computer have it. A certificate says that others can connect, so it ends then.
- **The web UI under each name.** A page may call the server if it comes from the same address and the certificate has its name. Other pages,
  also those of the same domain, need `--cors-origin`.
- **No HSTS header.** It would apply to all ports of the name, also to other programs on `localhost`.
- **Keys with a passphrase are refused.** The passphrase would have to be stored next to the key.

## Limits

- The separate `snapllm-ui` container uses `http://` and does not work with such a server.
- For the downloads and the desktop app, see [ADR 026](026-openssl-in-the-downloads.md).
- Clients are recognised by their API key, not by a certificate of their own.
