# ADR 010: Verifiable releases

## Decision

Each release contains checksums, a list of its parts (SBOM, CycloneDX), and attestations by
GitHub about where the files come from and what they contain. The licenses of all bundled
software are in `THIRD_PARTY_LICENSES.txt`, in the repository, the downloads and the images.

## Reasons

- **GitHub attestations instead of an own signing key.** There is no key that could be lost or
  stolen. The signature names the repository, commit and workflow.
- **Checked before publishing.** The release workflow verifies the signatures itself and stops
  if that fails.
- **An own list of C and C++ libraries.** Common tools do not recognise copied source files.
  Where a library states its version, CI compares it with the list, so an update cannot be
  forgotten.
- **The license file is in the repository.** Docker builds and local packages can copy it
  without other tools, and changes are visible in reviews.
- **Base images are not pinned to a digest.** A rebuild then gets the current security fixes.
  The SBOM of an image shows which versions it has.

## Limits

- The exact version of stable-diffusion.cpp is not known, because it was not recorded.
- Builds are not reproducible bit by bit.
- macOS and Windows do not know these signatures.
- The SBOM of the downloads does not cover the NVIDIA libraries in GPU packages, or libraries
  of the operating system.
