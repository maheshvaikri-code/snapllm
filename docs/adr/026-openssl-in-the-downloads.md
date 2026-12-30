# ADR 026: The downloads contain OpenSSL

## Decision

The downloads for Windows, Linux and macOS use `https://`. OpenSSL is linked into the program. `external/openssl/build.cmake` builds it
from the official source, with a fixed version and checksum. The desktop app finds out whether the server on its computer speaks
`http://` or `https://`.

## Reasons

- **Works everywhere.** Windows has no OpenSSL, macOS only a private one, and Linux distributions have different versions.
- **A version with long-term support.** 3.5 gets security updates until April 2030.
- **Our own build, not a package manager.** The same script works on the three systems, for GitHub and on your own computer.
- **No settings file, no plug-ins.** An OpenSSL that is linked in would still read a settings file from a fixed folder, and load plug-ins it names. If others can
  write to that folder, they can run code in SnapLLM. Both are left out.
- **The certificates of the computer.** Windows and macOS have functions for them. On Linux, SnapLLM looks where the common distributions keep them,
  unless `SSL_CERT_FILE` or `SSL_CERT_DIR` say where.
- **Checked, not assumed.** `scripts/check_https_build.py` fails if a program needs another library or cannot connect to a real site. A release
  stops if there is a newer OpenSSL 3.5.
- **The native part of the desktop app asks the port.** A page only learns that a connection failed. It took a server with a certificate for one
  that hangs, and would have replaced it by one without encryption. The app now never stops a server on its own, also not one that is loading models or
  is busy, and does not start one with a certificate again after a crash.

## Limits

- A security update of OpenSSL reaches the downloads only with a new release of SnapLLM.
- The build for NVIDIA downloads runs on computers of the maintainer and does not include it yet.
- The desktop app connects only to port 6930 of its own computer, and starts servers without a certificate.
- The separate `snapllm-ui` container still uses `http://`.
