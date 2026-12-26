# ADR 005: Computing chats together

## Decision

The chats with a model share one llama.cpp context. In each step, a thread of the model
computes the next token of every running chat, and a part of the prompts that still have
to be read. This is known as continuous batching.

The context has one pool of memory for all conversations. A chat reserves its prompt and
its longest possible reply before it starts, and waits if that does not fit. Finished
conversations stay loaded until their space is needed, the oldest go first.

By default 4 chats run at the same time, in the memory of one full conversation.

## Reasons

- Computing 4 chats together was 3.3 times as fast as one after the other with Qwen3-8B
  on an Apple M6, and 8 chats 6 times. Reading prompts does not get faster.
- Most chats are far shorter than the largest size, so sharing one pool costs no more
  memory than before. A separate context for each chat would need the largest size each.
- Reserving in advance means that a running chat is never interrupted or computed again.
  The price is that a high `max_tokens` keeps others waiting. This was simpler and more
  predictable than moving chats out of memory.
- Reading is limited to about 0.2 seconds per step while others are written, so a long
  prompt slows them down but does not stop them.
- A chat takes the place of an earlier one only if it contains the whole earlier prompt.
  Chats that only have the same instructions share that part and all stay loaded.
- A conversation is reused only for the same API key. Otherwise someone could find out
  from the speed or the token counts what others have written.
- Chats share one inference slot, but images, contexts and batches still need their own.
  Several of those at once could use up the GPU memory. When one of them waits, no
  further chats join, so it gets its turn.

## Limits

- `/api/v1/generate`, batches, ingested contexts and vision do not use this yet.
- Memory that two conversations have in common is counted twice, so the pool is
  sometimes less full than SnapLLM thinks.
- One model split over several GPUs is the job of vLLM or SGLang; see ADR 003.

## Reopen triggers

Chats that wait although there is memory, or models whose memory cannot be shared by
several conversations.
