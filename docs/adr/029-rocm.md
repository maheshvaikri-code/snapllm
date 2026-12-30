# ADR 029: ROCm for GPUs of AMD on Linux

## Decision

`-DSNAPLLM_ROCM=ON` builds SnapLLM with the HIP backend of ggml. There is a `Dockerfile.rocm`, but no download. A program has one of
CUDA, Vulkan and ROCm.

## Reasons

- **Vulkan stays the simple way.** It works on more GPUs, on Windows too, and needs only the graphics driver. ROCm is for people who already use it,
  or want to compare both on their GPU.
- **No download.** The program needs ROCm libraries of the matching version, which are more than 1 GB. An image brings them along.
- **Linux only.** CMake does not know the HIP language on Windows, so the build differs there.
- **The same rules as with Vulkan** for the memory of the GPU, for dividing models, and for the GPU of image models.
- **ggml says CUDA when it means ROCm.** Code of SnapLLM that calls NVIDIA functions therefore checks `SNAPLLM_HAS_ROCM` too.
- **GitHub builds it for one kind of GPU** and starts it without one. This finds errors in the build, not wrong results on a GPU.

## Limits

- **Never run on a GPU of AMD.** No computer with one was available.
- Image models other than SD 1.x and SDXL are not checked for free memory first. If they do not fit, loading ends with an error.
