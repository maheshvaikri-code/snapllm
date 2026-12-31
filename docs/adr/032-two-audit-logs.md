# ADR 032: Nobody can push changes out of the audit log

## Decision

The audit log keeps 25 MB. `audit.log` only has what admins do and what operators change. Everything that others can cause at will
goes to `tool_calls.log`: used tools, wrong keys, refused requests, and changes to one's own documents, keys and sessions. There, each
caller has a limit per minute, and one entry `access.not_listed` says that more was left out. Operators can make 60 changes per minute.

## Reasons

- **Size limits need a rule for who may fill the space.** Before, anyone with a key could send refused requests until the entry
  about a stolen key was gone.
- **Two files instead of one larger one.** More space only makes the same attack take longer.
- **Leaving entries out is said in the log.** A log that silently stops looks complete.
- **Operators are limited, not left out.** Their changes affect everybody, so each one must be recorded. Sixty per minute is
  far more than anybody needs by hand.
- **Admins have no limit.** An admin of the server can change the files anyway. Against that, [copies](024-audit-log-forwarding.md) help.

## Limits

- Many keys together can still push out entries in `tool_calls.log`. Copies in another place keep them.
