# ADR 013: Alerts

## Decision

SnapLLM looks for problems itself and sends alerts to webhooks: signed JSON, Slack, Discord or
Microsoft Teams. Prometheus stays the way to watch many servers or to write your own rules.

## Reasons

- **Useful without more software.** Small teams have a chat program, but rarely Prometheus.
- **Few fixed rules.** One number can be changed. A language for rules is what Prometheus has.
- **Each problem once.** What was reported is stored, so that a restart does not repeat it. Alerts that
  come all the time are ignored.
- **Nobody can cause noise from outside.** Refused requests do not count as failures, and alerts about
  wrong keys have a pause.
- **Webhooks hardly hold each other up.** Each has its own queue and pauses, and one try can last
  20 seconds at most, including the lookup of the name.
- **A few alerts instead of hundreds.** When many limits are reported at once, the rest is only counted.
- **Standard Webhooks for the signature,** because libraries exist and it protects against replays.
- **Addresses are secrets.** Whoever has the address of a Slack webhook can write into the channel. So
  it is stored encrypted, not shown again, and not in the audit log.
- **Only admins.** A webhook makes the server send requests and carries names out of the network.
  Redirects are not followed, the checked IP address is used, and answers are not shown, only their
  status.
- **Not tied to the switch for cloud providers.** That one is about chats. An admin who enters an
  address wants alerts to go there, and they contain no chats.

## Limits

- Alerts that wait are only in memory. A restart loses them, but the page still shows them.
- A webhook in the own network can be reached with http, without encryption.
- Email is not included. It would need a mail server and its password.
