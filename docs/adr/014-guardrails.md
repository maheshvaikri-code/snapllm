# ADR 014: Guardrails

## Decision

SnapLLM can look for secrets, card numbers, IBANs, US social security numbers, email addresses and own
words in requests. An admin chooses for each whether it is masked or the request is refused, and whether
that is for models in the cloud, on all other servers, or for all models. Everything is off at first.

## Reasons

- **Checked where a model is called,** not where a request arrives. Only there it is known which model
  gets the text. So a route can go on to a local model when the one in the cloud may not get it.
- **Another server may see more, but not pass it on.** With rules only for the cloud, a server in the
  network gets the full text and the header `X-SnapLLM-Local-Only`, which another SnapLLM obeys.
- **Fixed detectors with check digits instead of a language model or a service.** They are fast, give the
  same result each time, need no download, and send the text nowhere.
- **No regular expressions, not even for own words.** With them, a crafted text can take minutes. A test
  makes sure that repeated patterns of 1 MB are not slow.
- **The same value has the same number,** such as [email address 1 removed]. A model can still tell two
  people apart, and a conversation stays in memory because older messages are masked the same way.
- **Also inside other formats.** Results of tools are often JSON, so text with escapes such as `\u003c`, `\/`
  or `%40` is searched a second time without them.
- **Documents are checked before they are cut,** so that a value cannot get through in two pieces, and a
  refused document is not tried again in smaller parts.
- **Off at first.** Masking changes what a model reads. An update must not do that silently.
- **Closed when broken.** If the file with the rules cannot be read, nothing goes to other servers.
- **Matches are never stored,** also not in the log, in errors or in the metrics. They only have counts.

## Limits

- This helps against mistakes, not against somebody who hides a value on purpose, for example with spaces.
- Names, addresses, phone numbers and passwords without a known form are not found. Own words help a little.
- Replies are not checked, and masked values are not put back into them.
- Pictures are not checked. A value that is split over two messages or two passages that a chat gets is not found.
- What a model read before the rules were turned on, such as a saved context, stays as it is.
- JSON schemas cannot be masked without changing their meaning, so a match there refuses the request.
