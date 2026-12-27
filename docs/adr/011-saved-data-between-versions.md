# ADR 011: Saved data between versions

## Decision

Every version can read the files of all earlier ones. When another version starts than the last
time, it first copies the settings aside. A file from a newer version is never changed.

## Reasons

- **No migration step.** The programs read old formats directly and write the new one at the
  next change. An upgrade cannot stop half way.
- **The version of a file only goes up when an older program would misunderstand it.** New
  fields with a safe default do not need it. So going back usually works without any action.
- **Refusing is better than guessing.** An older program could overlook a new restriction, for
  example a role, and allow too much. Keys from a newer file are therefore not used at all.
- **Copies are made by the program, not only recommended.** Most people do not make a backup
  before an update.
- **The files are copied, not put into an encrypted backup.** That would need a passphrase.
  Keys of other servers are encrypted in the copies too. The admin key and the encryption key
  are not copied, because their format does not change.
- **A failed copy does not stop the start.** The server is more important, and the files can
  still be read.
- **Real files of released versions are part of the tests** (`tests/saved_data`).

## Limits

- Going back is not automatic. The copies are put back by hand.
- Versions up to 1.18.1 do not write down that they ran.
- Saved documents and models are not copied, because of their size. Documents that a version
  cannot read are skipped and stay on disk.
