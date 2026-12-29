# ADR 017: Batches

## Decision

SnapLLM answers files with many requests in the background, in the format of the Batch API of OpenAI. A queue in the
server sends each request through the same code as one from the network.

## Reasons

- **The format of OpenAI,** so that existing programs and SDKs work, instead of one more of our own.
- **The same way as other requests.** Routes, budgets, guardrails, saved answers, usage and traces apply without a second
  implementation that could forget one of them.
- **Rights are looked up for each request.** A batch can run for days. A key that is switched off, limited or
  deleted meanwhile must have an effect. So a batch stores whose it is, but no copy of the rights and no key.
- **Waiting instead of failing.** A daily limit or a model that is not loaded is no reason to lose the other 49,000 answers.
  The batch says what it waits for, and ends after its time window.
- **People go first.** The queue begins nothing while a request waits for a local model. Interrupting a running request
  would waste what was computed.
- **Each answer is saved at once,** as a separately encrypted record at the end of a file. Rewriting one file for each answer
  would become slower with each one. A record is bound to its batch and place, so records cannot be exchanged. An
  incomplete last record is cut off at the start, and one that cannot be read costs only this answer.
- **An answer counts only if nobody ended it.** Handlers stop early when the client is gone, and their text then looks
  complete. The queue notes whether a handler was told so, and sends the request again.
- **A lock on the folder.** Two programs that write to the same file would destroy it, and send everything twice.
- **Attempts count only while the model answers others.** Otherwise an hour without a server would fail hundreds of requests.
- **Admins cannot read the files of others,** only see and stop batches. This is the same as for documents.

## Limits

- One server works on a batch. Several SnapLLM servers do not share a queue; a route can share the requests between them.
- The Batch API of a provider, which costs less there, is not used. Requests are sent one by one.
- A running request is not interrupted for a chat, so a chat with another local model can wait for it.
- A request that is interrupted by a restart is computed again from the beginning.
- Batches are not in backups: they are large, and usually out of date when a backup is restored.
