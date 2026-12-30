# ADR 022: Routes that choose by price or speed

## Decision

Two more modes for a route. `cheapest` compares what a request would cost, and `fastest` how long a usual reply took lately.

## Reasons

- **Per route, not for all models.** Only the person who makes a route knows which models are good enough for its task.
- **Prices that are there already.** They are the ones that budgets use, and an admin has seen them. Asking providers for prices
  while chats wait would be slow, and could change the choice without anybody noticing.
- **Up to 500 tokens of reply.** Most programs allow far more than they use. With the highest possible cost, the price of the
  reply would always decide.
- **An estimate of its own,** and not the highest possible cost that budgets reserve. That one counts text twice as expensive as it
  usually is, so that a model with cheap input and expensive replies would win too often.
- **Own measurements instead of published numbers.** What counts is how fast a model is from here, with today's load.
- **The first word and the writing speed are measured separately,** and put together for 200 tokens. Otherwise a model that gets
  short questions would look faster.
- **One of 20 new conversations tries another model** that was not used for ten minutes. Without it, a model that was slow
  once would never get another chance. With more, users would notice. Which one it is looks random, so that a regular pattern of
  requests cannot always miss it. A time older than ten minutes is replaced and not averaged: it may include loading the model.
- **Each try counts, also one without a time.** Otherwise a model that refuses, or only writes one word, would look new forever and
  be tried first by each chat.
- **The clock starts when the model starts.** Waiting for a free place on this computer says something about now, not about the model.
- **A conversation stays** unless another model is clearly faster, since a new one has to read everything again, and people notice a
  change of style. With `cheapest` it moves if another model is
  cheaper although this one has the conversation cached.
- **Permissions come first.** The modes only sort models that the key may use, so none is reached because it is cheap.

## Limits

- Long questions make a model look slower than short ones. This evens out if all models of the route get similar ones.
- Times are only in memory, and each SnapLLM server measures for itself.
- A request that is itself wrong is not counted against the model, so a model that calls every request wrong is noticed late.
- Prices for cached input are assumed for the whole conversation if the model answered it in the last 30 minutes.
