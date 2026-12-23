# Bundled libraries

| Folder | Source | Local changes |
|---|---|---|
| `llama.cpp` | ggml-org/llama.cpp `cc69a1f76` (b13666 + 5 commits) | None. Only the parts SnapLLM builds are included. |
| `stable-diffusion.cpp` | leejet/stable-diffusion.cpp | Search for `SnapLLM:`. `ggml_extend.hpp` is adapted to the ggml in `llama.cpp`; its own `ggml` folder is not used. |
| `cpp-httplib` | yhirose/cpp-httplib 0.26.0 | Header values are not percent-decoded, so `Host` and `Origin` checks cannot be bypassed. |
| `stb` | nothings/stb | None |

To update llama.cpp, replace the folder with these paths from upstream:
`CMakeLists.txt LICENSE AUTHORS README.md licenses cmake ggml include src vendor tools/mtmd`,
without `vendor/cpp-httplib` and the mtmd tests. Add it with `git add -f`,
because `.gitignore` matches `tools/mtmd/debug`.
