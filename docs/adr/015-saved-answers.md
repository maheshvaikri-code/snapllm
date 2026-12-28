# ADR 015: Saved answers

## Decision

SnapLLM can keep finished answers in memory and send them again when exactly the same request comes with
the same API key. An admin switches this on and sets how long answers are kept and how much memory they use.

## Reasons

- **Only exactly the same request.** Other products also reuse answers to questions with a similar meaning.
  That can give a wrong answer without anybody noticing: "with" and "without" look very similar.
- **One place for all three chat formats,** where a model is called. There, the model and the text after
  guardrails are known. So a rule or a permission that changed also counts for saved answers.
- **Before waiting and before reserving a budget,** so that a saved answer is there at once when all models are busy.
  A route first looks for a saved answer of any of its models, in the order of the route, before a model has to
  work or is paid. So an answer of the second model can come although the first one is free again.
- **Separate for each API key.** Otherwise the speed of a reply would tell what others asked.
- **SHA-256 over all parts with their lengths,** not a short hash. Two requests that look the same by accident
  would get each other's answers.
- **What the model wrote is kept, not the reply.** Each format makes its own reply of it, with new ids, also as a stream.
- **In memory only.** Answers can be private, and a file would need encryption, cleaning up and a place in backups.
- **Off at first.** With it, asking twice no longer gives two different answers.
- **A version number against old models.** If a model is changed while it still writes, its answer is not kept.

## Limits

- Each SnapLLM has its own answers. Several servers do not share them.
- Two same requests at the same moment both go to the model.
- One key with many requests can push out the answers of others. They only have to wait for the model again.
- Embeddings and ranking are not saved.
- SnapLLM does not notice when a connected server exchanges a model behind the same name.
