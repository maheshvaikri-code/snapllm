# ADR 016: Tools of other servers

## Decision

Admins connect servers that offer tools over the Model Context Protocol (MCP) and choose which tools may be used.
SnapLLM offers these tools again: to people in the chat page, and to programs at one address, `/mcp`. It never
uses a tool by itself.

## Reasons

- **A person or a program decides about each call.** A text that a model reads, such as a web page or the result of
  another tool, can talk it into a harmful call. So the chat page asks before each one and shows what is sent.
  There is no "always allow".
- **Nothing is allowed at first,** neither the tools of a new server nor a server for an API key.
- **The description belongs to what was allowed.** Models follow descriptions, so a server could change a harmless one
  into an instruction later. SnapLLM saves the description and the parameters, shows only these to models, and pauses
  a tool as soon as the server says something else. The request that allows a tool has a fingerprint of what the admin saw.
- **The list is asked for again before a call** if it is older than five minutes. If the server cannot send it, the tool is not used.
- **Key and team must both allow a server.** Somebody who may not use a tool gets the same answer as for a tool that
  does not exist.
- **The API key of a program is never passed on.** The tool server gets the key that the admin entered, or none.
- **A session of its own for each API key,** since a server can remember things for a session.
- **Calls are not repeated after an error,** because a tool may already have done something. Only a session that the server
  no longer knows (status 404) and a version of the protocol that it refuses lead to a second try. Both come before a tool runs.
- **HTTP only.** Many MCP servers are programs that are started on the same computer. Whoever can change
  settings in the web UI could then start any program there. Such servers need a small bridge to HTTP.
- **Our own small client instead of a library.** Only tools are needed, and the existing code already checks
  addresses, limits times and sizes, and can be stopped.

## Limits

- Servers cannot ask back (elicitation, sampling, roots), and values in HTTP headers (`x-mcp-header`) are not supported.
- Signing in to a tool server with OAuth is not supported. A fixed API key is.
- Programs that use `/mcp` decide themselves whether they ask a person. SnapLLM cannot know that.
- SnapLLM cannot check what a tool really does, or whether its result is true.
