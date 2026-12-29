# ADR 018: Keys that end, are renewed, and are tied to addresses

## Decision

A named API key can have an end and a list of networks. Renewing it replaces its secret and can keep the old one for up to 30
days. SnapLLM learns the address of a client from `X-Forwarded-For` only if an admin has named the proxy.

## Reasons

- **A new secret for the same key** instead of a new key. Limits, budget, team, batches and usage belong to the key. With a
  second key they would start again, or have to be copied.
- **One old secret at most.** More would make it hard to see what still works. Renewing again ends the one before.
- **The old secret never gets more time than it had.** Otherwise renewing an expired key would revive a secret that may be
  known to others.
- **Without a chosen time the old secret ends at once.** If a program forgets the field, something stops working, which is
  noticed. A leaked secret that goes on working is not.
- **Reasons in the reply.** "Expired", "renewed" and "wrong address" are told only to those who send the right secret. Everybody else
  gets the same answer as before. These attempts do not count as wrong keys, so that a forgotten program does not lock out others.
- **Unknown means refused.** If a header shows a proxy that is not named, a key with networks does not work. Believing the header
  would let everybody choose an address, and taking the address of the proxy would let in everybody behind it.
- **The last address that is not a trusted proxy counts,** because each proxy adds to the end, and clients can write the beginning.
- **IPv4 networks do not contain IPv6 addresses and the reverse,** so that `::/0` does not allow all of IPv4 by surprise.
- **A new version of the key file,** only while a key has one of these limits. Earlier programs would ignore them.

## Limits

- The end is compared with the clock of the server. Setting the clock back makes a key work longer.
- A proxy that sends no header cannot be noticed.
- Only `X-Forwarded-For` is read, not `Forwarded` (RFC 7239).
- Batches check the address when they are created, since later there is no client.
- People who sign in, teams and the admin key of the server have neither an end nor networks. Sessions of people end by themselves.
