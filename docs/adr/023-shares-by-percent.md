# ADR 023: Routes that split conversations by percent

## Decision

One more mode for a route: `split`. Each model gets a fixed percentage of the new conversations. It is meant for trying a new
model with a small part of the real traffic.

## Reasons

- **Conversations and not requests.** If the model changed in the middle of a conversation, people would notice a change of
  style, the new model would have to read everything again, and nobody could tell which model a good or bad conversation belongs to.
- **Whole percent that add up to 100.** Weights such as 3 to 1 are shorter to write, but people have to calculate what they mean, and
  a typing mistake is not noticed.
- **Spread evenly and not by chance.** With random numbers, a share of 10% often gets nothing in the first 20 conversations. Multiples
  of the golden ratio are as even as counting, need no counter for each route, and also work if a route only gets every
  second or tenth request.
- **The reply is part of what a conversation is recognised by.** Many begin with the same words, such as "Hi". Without the reply,
  the second message would go to the model that got the latest "Hi", and the larger share would take over the conversations of
  the smaller one. As in the other modes, only a hash is kept, in memory.
- **The same first question is a new conversation.** Otherwise a program that always asks the same would never reach the second model.
- **Full servers keep their share.** Whoever sets 10% wants 10%, also on a busy day. `share` exists for load.
- **Errors do not cost a reply.** Another model steps in, as in every mode.
- **No saved answers of other models.** Otherwise a model that was set to 0% would go on answering repeated questions.

## Limits

- The decision by quality stays with people. SnapLLM shows speed, tokens and cost of each model, not how good its replies are.
- After 30 minutes, or a restart, a conversation can move.
- Apps that change the reply before they send it back, for example remove a part, are recognised by the messages before it.
- Each SnapLLM server splits for itself.
