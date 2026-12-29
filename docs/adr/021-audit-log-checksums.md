# ADR 021: Checksums in the audit log

## Decision

Each entry of the audit log has a number, the name of its series, and a checksum over the whole entry (keyed BLAKE2b). The key is
made from the encryption key of the computer. A check reads all files and reports entries that were changed, removed, moved or added.

## Reasons

- **A key, not only a chain of hashes.** Whoever can write to the file could compute a chain without a key again.
- **Numbers instead of the checksum of the entry before.** The oldest file is removed after a while, and the rest can still be checked.
  One damaged line does not affect the others, and the check can say how many entries are missing.
- **A random name for each series.** If the log is deleted, numbers start again. Old entries with the same numbers then do not fit.
- **A number is used up even if writing fails.** An entry that is lost because the disk is full is a gap, not silence.
- **A key for each file,** so that an entry about a used tool cannot be put among the changes.
- **Plain lines as before.** Other programs and earlier versions of SnapLLM can still read the log.
- **Going on after a change.** The server never refuses to work because of a damaged log, since then anybody who can
  damage it could stop the server.

## Limits

- Somebody who can read the encryption key can make valid entries. An admin of the computer usually can.
- If the end is cut off while the server is stopped, the file does not show it. While it runs, the server knows the last number.
- If two servers use the same config folder, their entries have the same numbers, which the check reports.
- Entries are not sent to another system. Export them, or collect `audit.log` with another program.
