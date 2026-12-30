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
  of the golden ratio are even from the first turns on. Each route has its own counter, and only new conversations count.
- **The reply is part of what a conversation is recognised by.** Many begin with the same words, such as "Hi". Without the reply,
  the second message would go to the model that got the latest "Hi", and the larger share would take over the conversations of
  the smaller one. Only hashes are kept, in memory, and each API key has its own.
- **Recognised by what the app sees,** and not by what the model gets or writes. Apps do not send back reasoning, stop words and
  passages of documents, and they change instructions and tools on the way. So all of this is left out.
- **All routes remember their conversations,** also those that do not split yet. The usual way is to add a new model to a route
  that is in use, and open conversations should not notice.
- **Texts of `/v1/completions` are split one by one.** Many programs send the same template with other data, and all of them would count as
  one conversation.
- **The same first question is a new conversation.** Otherwise a program that always asks the same would never reach the second model.
- **Full servers keep their share.** Whoever sets 10% wants 10%, also on a busy day. `share` exists for load.
- **Errors do not cost a reply.** Another model steps in, as in every mode.
- **No saved answers of other models.** Otherwise a model that was set to 0% would go on answering repeated questions.

## Limits

- The decision by quality stays with people. SnapLLM shows speed, tokens and cost of each model, not how good its replies are.
- After 30 minutes, or a restart, a conversation can move.
- Apps that change a reply before they send it back are recognised by the messages before it.
- If both models give the same reply to the same first question of the same key, their conversations cannot be told apart, and go on with
  the model that gave it last.
- Each SnapLLM server splits for itself.
