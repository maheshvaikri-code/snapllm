# ADR 036: One Hugging Face token for the server

## Decision

An admin can save the token of one Hugging Face account. The server uses it only for files of models whose makers want people to accept
conditions ("gated" models). This replaces the limit in [ADR 034](034-model-downloads.md) that such models are not possible.

## Reasons

- **Well-known models need it,** such as Gemma and Llama. Without a token, people have to move gigabytes by hand.
- **As few uses as possible.** Hugging Face tells everybody the files and checksums of these models. So searches and lists go without the
  token, and private models of the account do not show up for other people on the server.
- **Only to one server.** Hugging Face redirects to other servers with a signed address. These do not get the token.
- **Bound to the address.** The address is part of the encryption. Somebody who changes `SNAPLLM_HUGGING_FACE_URL` does not get the old token.
- **Checked when it is saved,** so that a typing error shows at once, and not at the first download.
- **Not in backups.** It belongs to a person, and a new one takes a minute.

## Limits

- Operators can download every model with conditions that this account has accepted. A token for each person would be stricter, but people
  who share a server share its models folder too.
- SnapLLM cannot accept conditions for somebody, and does not know them.
