# Upgrading and Going Back

SnapLLM keeps your settings, API keys, routes, servers, sign-on and usage in one folder, next
to `config.json`. The folder depends on the system:

| System | Folder |
|---|---|
| Linux, macOS | `~/.config/snapllm`, or `$XDG_CONFIG_HOME/snapllm` |
| Windows | `%APPDATA%\SnapLLM` |
| Docker Compose | `./config` next to `docker-compose.yml` |

Models and saved contexts are in the workspace folder. An upgrade does not copy them. Contexts that
1.18.1 or earlier saved are encrypted soon after the first start, and older versions do not find them
any more. If you may want to go back, also copy the folder `contexts` in the workspace while SnapLLM is stopped.

## Upgrading

1. Optional, but the safest: make a backup in Settings, or with
   `snapllm --backup snapllm.snapbackup`. Releases up to 1.18.1 do not have backups yet. There,
   copy the folder while SnapLLM is stopped.
2. Read the [changelog](https://github.com/maheshvaikri-code/snapllm/blob/main/CHANGELOG.md).
3. Stop SnapLLM, install the new version, and start it.

```mermaid
sequenceDiagram
    participant You
    participant New as New version
    participant Folder as Settings folder

    You->>New: Start
    New->>Folder: Which version ran last?
    Folder-->>New: Another one
    New->>Folder: Copy the settings to before-VERSION-TIME
    New->>Folder: Read the settings
    Note over New,Folder: Files of all earlier versions can be read
    New-->>You: Ready. The log names the copy
```

The copies are only made when another version starts, not at each start. The newest five are
kept. The admin API key, the encryption key, the audit log, models and saved documents are not
copied. If copying fails, for example because the disk is full, SnapLLM says so in the log,
starts anyway, and tries again at the next start.

## Going back

1. Stop SnapLLM.
2. Install the older version and start it. **Usually this is all you need to do.**
3. Look at the log. If it says that a file **was saved by a newer version**, stop SnapLLM and
   copy that file back from the folder `before-<new version>-<time>`. SnapLLM never changes
   such a file, so you can also just install the newer version again.

The copies show the state before the upgrade. Before you put them back, know that:

- API keys that were deleted or renewed since then work again with their old secret, and blocked people can sign in again
- personal keys that were deleted since then work again as well, unless their owner is blocked. After restoring a backup
  with SnapLLM, they wait until their owner has signed in. That is not so if you copy the files yourself
- usage since then is no longer counted, also not for budgets
- keys and routes that were created since then are gone

### Going back to 1.18.1 or earlier

These versions do not know named API keys, routes, other servers, single sign-on, usage or
backups. They ignore these files and leave them alone:

- **Saved contexts seem to be missing**, because they are encrypted now. The files stay as they are: the contexts are there again
  in the newer version. To use them in the old one, put back your copy of the folder `contexts`, or ingest the documents again.
- With an admin key, apps that use a named API key get the error 401.
- Without an admin key, which is only possible on your own computer, **the limits of named keys
  no longer apply**: every app there has full access.
- If you save settings there, the settings that only newer versions have go back to their
  defaults, such as `parallel_chats`.
- These versions do not write down that they ran. If you then start the same newer version as
  before, it makes no new copy.

Do not go back to 1.17.41 to 1.18.0 in Docker: they can
[give away the admin key](https://github.com/maheshvaikri-code/snapllm/security/advisories/GHSA-vvqh-pmjr-p6h8).
Use 1.18.1.

## Docker

Use a fixed version such as `1.20.0` instead of `latest`, so that an upgrade only happens when
you want it. To upgrade or go back, change the version in `docker-compose.yml` and run:

```bash
docker compose pull
docker compose up -d
```

Keep `/app/.config/snapllm` and `/workspace` on your computer, as the Compose file does.
Otherwise the settings and the copies are lost with the container.
