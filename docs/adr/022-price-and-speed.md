# ADR 022: Routes that choose by price or speed

## Decision

Two more modes for a route. `cheapest` compares what a request would cost, and `fastest` how long a usual reply took lately.

## Reasons

- **Per route, not for all models.** Only the person who makes a route knows which models are good enough for its task.
- **Prices that are there already.** They are the ones that budgets use, and an admin has seen them. Asking providers for prices
  while chats wait would be slow, and could change the choice without anybody noticing.
- **Up to 500 tokens of reply.** Most programs allow far more than they use. With the highest possible cost, the price of the
  reply would always decide.
- **Own measurements instead of published numbers.** What counts is how fast a model is from here, with today's load.
- **The first word and the writing speed are measured separately,** and put together for 200 tokens. Otherwise a model that gets
  short questions would look faster.
- **One of 20 new conversations tries another model** whose measurement is older than ten minutes. Without it, a model that was slow
  once would never get another chance. With more, users would notice.
- **A conversation stays** unless another model is clearly faster, since a new one has to read everything again, and people notice a
  change of style. With `cheapest` it moves, because somebody who chooses that mode wants the lowest price.
- **Permissions come first.** The modes only sort models that the key may use, so none is reached because it is cheap.

## Limits

- Long questions make a model look slower than short ones. This evens out if all models of the route get similar ones.
- Times are only in memory, and each SnapLLM server measures for itself.
- A model that fails quickly is not fast: failed replies are not measured, and its server is paused as with the other modes.
