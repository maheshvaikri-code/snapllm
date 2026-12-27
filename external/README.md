# Bundled libraries

| Folder | Source | Local changes |
|---|---|---|
| `llama.cpp` | ggml-org/llama.cpp `cc69a1f76` (b13666 + 5 commits) | None. Only the parts SnapLLM builds are included. |
| `stable-diffusion.cpp` | leejet/stable-diffusion.cpp | Search for `SnapLLM:`. `ggml_extend.hpp` is adapted to the ggml in `llama.cpp`; its own `ggml` folder is not used. |
| `cpp-httplib` | yhirose/cpp-httplib 0.72.0 | None. Since 0.44.0 it no longer percent-decodes header values, which the `Host` and `Origin` checks rely on. |
| `stb` | nothings/stb | None |
| `monocypher` | [Monocypher 4.0.3](https://monocypher.org), `src/monocypher.{c,h}` of the release archive (SHA-512 `40904ada5c7ee4f7…fb880f8965`) | None |

Each library also has an entry in `libraries.json`. After an update, change it there and run
`node scripts/third_party.mjs --write`, which updates `THIRD_PARTY_LICENSES.txt`. This is
also needed after changing the packages of the web UI. CI checks it.

To update llama.cpp, replace the folder with these paths from upstream:
`CMakeLists.txt LICENSE AUTHORS README.md licenses cmake ggml include src vendor tools/mtmd`,
without `vendor/cpp-httplib` and the mtmd tests. Add it with `git add -f`,
because `.gitignore` matches `tools/mtmd/debug`.
