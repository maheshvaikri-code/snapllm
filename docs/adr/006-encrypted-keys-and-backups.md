# ADR 006: Encrypted keys and backups

## Decision

API keys of other servers are encrypted with XChaCha20-Poly1305. The encryption key is a
private file in the config folder, or a file named by `SNAPLLM_ENCRYPTION_KEY_FILE`.

A backup is one file, encrypted with a key that Argon2id derives from a passphrase (64 MB,
3 passes). A restore is checked and put aside by the running program, and carried out at
the next start, before any file is read.

The algorithms come from Monocypher, which is included as source code.

## Reasons

- **A library, not our own cryptography.** Most builds have no OpenSSL. Monocypher is
  two files, was audited in 2020, and works on every system that SnapLLM supports. The tests
  check it against the published values of the algorithms.
- **No keychain for now.** Keychains differ on each system, are missing in containers, and
  on macOS ask again after each update of an unsigned program. A file can be a Docker
  secret or be on another disk.
- **What this does not protect.** Whoever can read both files can decrypt the keys. By
  default they are in the same folder, so encryption helps when `servers.json` is copied
  alone. The documents say so.
- **A key belongs to its address.** The address is part of the encryption, so changing it
  in the file cannot send the key to another server.
- **Lost encryption keys do not lose settings.** Servers stay in the list and ask for their
  key again. An existing key file is never replaced.
- **Restoring at the start.** Running parts of the server hold these files in memory and
  would overwrite restored ones. At the start there is one place to do it, it can be
  repeated after a power failure, and the command line works the same way.
- **The backup holds the keys themselves,** not their encrypted form, because another
  computer has another encryption key.
- **The admin key is left out.** Restoring it would lock out whoever restores. Host, port
  and folders stay, because a wrong address can prevent the server from starting.
