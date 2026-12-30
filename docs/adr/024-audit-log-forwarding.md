# ADR 024: Copies of the audit log in another place

## Decision

SnapLLM sends each new entry of the audit log to one other place, as OpenTelemetry logs, to the HTTP Event Collector of Splunk, to the
bulk API of Elasticsearch, or as a list of JSON. A thread reads the entries from the log, sends up to 500 at once, and writes down
the number of the last one that arrived (`audit_forwarding.state`). It goes on from there after a break, a restart or a crash.

## Reasons

- **The log is the queue.** A list in memory, as for traces, would lose entries when the other place is away and SnapLLM restarts. A
  second queue on disk would need its own limits and protection.
- **At least once.** The position is written after the answer. If the answer is lost, entries are sent again. They have the name of the
  log, a series and a number, so copies and gaps can be seen. In Elasticsearch, this is also the ID, so a copy is not stored.
- **All refusals are tried again.** A wrong token or a missing index is usually repaired, and an audit log must not skip entries because of it. Only
  single entries that the other place refuses while it accepts others are given up, and counted as lost: Loki, for example, refuses old ones. SnapLLM sends smaller
  parts to find them, and `audit_forwarding.probe` to know whether others are accepted.
- **Only entries with a good checksum.** Otherwise somebody could write entries into the file and have them confirmed elsewhere.
  What was changed or removed before it was sent is counted as lost, and is a gap in the numbers.
- **Recent entries come from memory,** so changing the file at once does not help, and an entry arrives even if the disk is full.
- **The position has a checksum.** Otherwise a higher number in the file would hold entries back. Without a valid position, everything
  that is kept is sent again.
- **The token belongs to its address.** It can only be decrypted together with the server it was entered for, so nobody can have it sent elsewhere by changing the file.
- **The old place gets to know when it ends.** Before forwarding is turned off, goes elsewhere or gets other headers, the entry `audit_forwarding.end` is sent there, with who did it.
  This waits at most 5 seconds, because the old place is often away when somebody changes it.
- **It begins with the next entry.** Older ones can be exported as CSV. After a time when it was off, it goes on where it was.
- **HTTP and not syslog.** All of these programs read HTTP, it has TLS and an answer for each request. Syslog over UDP has neither.

## Limits

- The log keeps five files of 5 MB. If the other place is away for longer than that lasts, the oldest entries are lost. An alert is sent after 5 minutes.
- Whoever can write to the config folder can turn forwarding off in the file. After the next start, the log here has `audit_forwarding.changed_outside`, unless
  `audit_forwarding.state` was removed as well. The other place only notices silence.
- An admin of the computer can stop SnapLLM or cut the connection. The other place then gets nothing, so it should notice silence.
- Without the encryption key, entries have no checksums and are not sent.
- There is one place. A collector such as Vector or the OpenTelemetry Collector can send them to several.
- Tested with simulated servers, not yet with real ones of each kind.
