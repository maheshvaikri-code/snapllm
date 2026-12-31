# ADR 031: Downloads for NVIDIA GPUs

## Decision

GitHub builds the downloads for NVIDIA GPUs together with all others. They do not contain files of NVIDIA. When SnapLLM is started with `run_server`,
a script looks for them and offers to load them from NVIDIA, with fixed checksums. The version is CUDA 12.6.3, as in the Docker image.

## Reasons

- **There were no such downloads.** The workflow needed own computers with an NVIDIA GPU, which were never set up. Building needs only the CUDA Toolkit, not a GPU.
- **The licence of NVIDIA is not clear enough to include its files.** It allows applications to contain them, but also forbids uses that would put them under
  some open source licences. Loading them from NVIDIA avoids the question, and keeps the downloads small.
- **The build was made only for GPUs of 2014.** CMake sets the default of the compiler as soon as CUDA is switched on, and ggml only uses its own list if nothing is set.
  The log of the Docker image 1.18.1 says `CMAKE_CUDA_ARCHITECTURES=52`. SnapLLM now marks this default, and one changed line in ggml takes its own list then. A check on GitHub looks at the list.
- **Every change is now compiled with CUDA**, on Linux and Windows. Before, errors would only have appeared in a release.
- **The full downloads can be built by hand.** Checks compile for one GPU generation, because all of them take much longer. The workflow "NVIDIA test build" makes the
  complete files. It shares `downloads.yml` with the release, so both build the same, and it has no step or permission to publish.

## Limits

- Not run on a real GPU: GitHub has none. The checks only show that it compiles, that the script works, and that SnapLLM starts.
- GPUs of the RTX 50 series run code of the generation before, which their driver translates at the first start. Faster code needs CUDA 12.8.
- On Linux the program needs the NVIDIA driver to start. The script says so if it is missing.
