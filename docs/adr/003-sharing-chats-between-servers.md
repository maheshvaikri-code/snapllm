# ADR 003: Sharing chats between servers

## Decision

A route has a mode: `order`, `overflow` or `share`. `share` sends a conversation to the
server that answered it before, unless that one is full, and otherwise to the one with
the lowest load. Load is (our chats in progress + 1) / `parallel`, where `parallel` is
set for each server. Servers that fail are moved to the end of the list for a while.

SnapLLM does not split a model over several computers. vLLM and SGLang do that, with
paged attention and tensor parallelism; SnapLLM decides which of them gets a chat.

## Reasons

- Reading a long conversation again usually costs more than waiting behind a few other
  chats, so memory comes before load, but not before a full server.
- A paused server is moved back, never left out. If the pause was wrong, or nothing
  else is available, chats still get an answer.
- The load is counted and the first server chosen under one lock. Otherwise chats that
  arrive together would all pick the same server.
- Conversations are recognised by a hash of each beginning of the message list, in
  memory only, so no chat text is stored for this.

## Alternatives rejected

1. Reading queue lengths from vLLM or SGLang metrics: more exact when others use the
   server too, but different for each program, and often not reachable. Can be added.
2. Treating `parallel` as a hard limit: servers such as vLLM queue well themselves, and
   a wrong setting would refuse chats for no reason.
3. llama.cpp RPC for models that do not fit on one computer: it has had critical
   vulnerabilities and is not meant for networks that are not trusted.

## Reopen triggers

Several SnapLLM servers in front of the same model servers, or measurements that show
conversations moving although their server had room.
