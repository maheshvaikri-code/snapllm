# ADR 033: One caller cannot use up the server

## Decision

- JSON is measured before it is read: 128 levels, 200,000 values, 5,000 fields per object.
- A key can have 48 unfinished requests. A model is only reserved after the request has been read and checked.
- Every wait has an end: for a client that does not read, for another server that sends nothing useful, for a login provider.
  When the client leaves, the work for it stops.
- Special tokens in messages and documents are read as text. Only the chat template of the model may add them.
- One config folder belongs to one server, which holds a lock on it.

## Reasons

- **Size in bytes is not enough.** 32 MB of `[` or of tiny numbers need many times that in memory.
- **Reserve late, release early.** A slow upload or an abandoned chat must not hold a model that others wait for.
- **Total time, not only silence.** A server that sends one empty line per second is never silent, and would hold a
  connection for ever.
- **Tokens instead of filters.** Removing `<|im_start|>` from messages would change what people write about, and the list of such
  words differs for each model. Reading them as text needs no list and loses nothing.
- **A lock instead of advice.** The documentation asked for separate folders. Two servers with one folder silently lost usage and keys.

## Limits

- Many keys together can still use all connections. Give each key a lower limit, or put a reverse proxy in front.
- For pictures in chats, an invisible character is put into special tokens, because that library reads the text by itself.
- With HTTPS, a client that leaves while another server is working may only be noticed when a time limit ends.
