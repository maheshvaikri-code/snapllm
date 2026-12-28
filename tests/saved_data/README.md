# Files saved by earlier versions

`backup_test.cpp` and `access_http_test.py` check that the current version can still read
these files, so that an update never loses settings.

- `1.18.1`: written by the released program
- `next`: written by the development version, with everything that 1.18.1 does not have. The
  names, addresses and keys in it are made up.
- `next-teams`: the same, with teams. Keys, sign-on and usage have another format then

**Do not change these files to make a test pass.** If a format changes, read the old one too.
Before a release, rename `next` to the new version. When a file gets a new format, add a new
folder with files that the new version has written.
