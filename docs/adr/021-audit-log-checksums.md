# ADR 021: Checksums in the audit log

## Decision

Each entry of the audit log has a number, the name of its series, and a checksum over the whole entry (keyed BLAKE2b). The key is
made from the encryption key of the computer. A small file beside the log (`audit.log.state`), with a checksum too, has the number
of the oldest entry that is kept, the number of entries from before this feature, and at an orderly stop the last number. A check reads all files and reports entries that were changed, removed, moved or added.

## Reasons

- **A key, not only a chain of hashes.** Whoever can write to the file could compute a chain without a key again.
- **Numbers instead of the checksum of the entry before.** The oldest file is removed after a while, and the rest can still be checked.
  One damaged line does not affect the others, and the check can say how many entries are missing.
- **A random name for each series.** If the log is deleted, numbers start again. Old entries with the same numbers then do not fit.
- **A number is used up even if writing fails.** An entry that is lost because the disk is full is a gap, not silence, unless
  SnapLLM crashes before it can write again.
- **A state beside the log.** Without it, a removed beginning looks like the removal of old files, and a log without all its
  checksums looks like one of an earlier version. When old files are removed, the new beginning is computed from what is removed,
  not from what is left, since that could have been changed.
- **The state is not written for each entry,** because each write waits for the disk.
- **No key, no verdict.** If the encryption key cannot be read, entries are written without a checksum, and the check says that it
  does not know.
- **A key for each file,** so that an entry about a used tool cannot be put among the changes.
- **Plain lines as before.** Other programs and earlier versions of SnapLLM can still read the log.
- **Going on after a change.** The server never refuses to work because of a damaged log, since then anybody who can
  damage it could stop the server.

## Limits

- Somebody who can read the encryption key can make valid entries. An admin of the computer usually can.
- After a crash, the state has an older last number, so entries at the end can be removed unnoticed.
- Somebody can remove the log and its state, or put a log without checksums there. It then looks new. The check shows since when
  the log is protected, so that this can be compared.
- If two servers use the same config folder, their entries have the same numbers, which the check reports.
- Entries are not sent to another system. Export them, or collect `audit.log` with another program.
