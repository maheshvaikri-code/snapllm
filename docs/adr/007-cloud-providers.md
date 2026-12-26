# ADR 007: Cloud providers

## Decision

A cloud provider is a connected server with the mark `cloud`. It is used only if an admin
allows cloud providers in Settings, has chosen the model and its price, and the API key of
the request has permission. Internet addresses cannot be connected without the mark.

Before a chat, its highest likely cost is reserved in the budgets of the provider and of
the API key. Afterwards the calculated cost is recorded with the usage.

## Reasons

- **Off by default.** People choose SnapLLM to keep chats on their own computers. Sending
  them elsewhere must be a decision, not the effect of a route or a model name.
- **Permission per key.** One switch would open all apps at once. Existing keys stay local
  after an update.
- **Checked twice.** Cloud models are left out when the models for a request are chosen,
  and the part that sends the chat checks again. A mistake in one place does not send
  a chat out.
- **Prices are entered by the admin.** Most providers do not report prices, and a list in
  the program would be outdated soon. If a provider reports them, the UI suggests them.
- **Reserve, then record.** Checking only the past would let many chats at the same time
  exceed a budget together. The reserved amount is an estimate, so a budget can still be
  exceeded slightly. The limit in the provider's account is the final one.
- **Few fields are sent.** Providers refuse fields they do not know, and what is not sent
  cannot leak. Known differences are in one small table.
- **No provider libraries.** The OpenAI-compatible API covers the common providers with the
  code that already serves vLLM and SGLang.
