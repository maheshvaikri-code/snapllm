# ADR 008: Roles and monitoring

## Decision

Each named API key has one of four fixed roles: user, viewer, operator or admin. One
function, `role_allows`, decides for all endpoints. Requests that it does not know are
only for admins.

`GET /api/v1/metrics` returns counters in the text format of Prometheus. It needs a key
with the role viewer or higher.

## Reasons

- **Fixed roles instead of single permissions.** Four roles can be explained in one table
  and tested completely. Freely combined permissions are easy to get wrong.
- **Operators cannot connect servers.** Chats are sent to connected servers, so whoever adds
  one can read chats. The same goes for settings, keys, backups and restarts.
- **Admins have no limits,** because they could change them. The key from the server
  settings stays, so nobody can be locked out by deleting named admins.
- **Unknown roles are errors.** A key file with a role that this version does not know is
  refused as a whole. Files with roles have a new version number, so an older SnapLLM
  refuses them as well instead of treating a viewer as a user.
- **Metrics need a key.** They show model names, servers and costs. Prometheus can send a
  key from a file.
- **No key names and no made-up labels.** Requests are counted per known endpoint. Paths
  that do not exist count together, so nobody can fill the memory with them. Usage per
  key is in `/api/v1/usage`.
- **An own path.** `/metrics` is a page of the web UI.
- **No library.** The format is a few lines of text. It is checked with Prometheus' own tool.
