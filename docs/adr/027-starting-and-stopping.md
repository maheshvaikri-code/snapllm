# ADR 027: One server for each port, and a lock for the background server

## Decision

- A server has its port alone. It checks the port before it loads models, and stops with a message if somebody else uses it.
- The background server (`--daemon`) locks the file with its process number for as long as it runs. `--daemon-stop` and
  `--daemon-status` believe the number only while the file is locked.

## Reasons

- **Requests went to the wrong server.** The HTTP library lets several programs share a port (`SO_REUSEPORT`, and `SO_REUSEADDR`
  on Windows). A second server started without an error, and an old version could go on answering. Another program of the same
  user could also have received chats and API keys.
- **A process number is not enough.** After a crash the file stays, and the system gives the number to another program.
  `--daemon-stop` ended that program. The system removes a lock together with the process, however it ends.
- **Asking the port too.** On macOS, a server on `127.0.0.1` can take the port from one on `0.0.0.0`, so SnapLLM also tries to connect.
  `localhost` has two addresses there and on Linux, and both are asked. SnapLLM asks again right before it listens.
- **Before the settings.** A server that is refused must not change the settings of the running one, for example with a waiting restore.
- **Ready, not only begun.** `--daemon` waits until the new server has checked its settings, because nobody sees its messages.
- **Waiting for old versions.** Linux keeps the port of versions up to 1.18.1 for a minute after they end. If the port is taken but
  connections are refused, SnapLLM waits for up to 65 seconds.
- **Files of versions up to 1.18.1** have no lock. Their number counts only if that program is called SnapLLM.

## Limits

- Two servers that start at the same time both load their models before one of them is refused.
- On Windows, servers on `localhost` and `127.0.0.1` can have the same port, because `localhost` can be `::1`.
- A program that starts later can still listen on `127.0.0.1` in front of a server on `0.0.0.0` on macOS, if it asks for it.
- On network drives without locks, the program's name decides, as with old files.
- Servers started with `--server`, systemd, launchd or Docker have no such file; those tools stop them.
