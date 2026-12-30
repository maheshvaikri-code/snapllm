# ADR 028: Vulkan for GPUs of AMD and Intel

## Decision

`-DSNAPLLM_VULKAN=ON` builds SnapLLM with the Vulkan backend of ggml. Windows and Linux get a separate download with it. A program has
either CUDA or Vulkan.

## Reasons

- **One way for many GPUs.** ROCm and SYCL each work with the GPUs of one company and need large packages. Vulkan is part of the graphics driver.
- **A separate download.** The program needs the Vulkan loader of the system to start. The `cpu` download must work on every computer.
- **The GPU is asked for its memory.** With CUDA, SnapLLM still assumes 7 GB unless a budget is set. That would be wrong for most GPUs here.
  Graphics cards count together, because llama.cpp divides a model between them. The graphics of the processor count only without a card, as in llama.cpp.
  Vision and speech models are divided in the same way, after their second file, which goes on the GPU as a whole.
- **Image models use the GPU only if they fit.** Vulkan has no fallback to the memory of the computer. An image model needs its size and 2 GB more; otherwise the CPU is used.
- **Only tested image models.** ggml ends the program if the GPU lacks an operation, so SD 1.x and SDXL use the GPU and others the CPU, as with Metal.
- **One GPU for text and pictures.** stable-diffusion.cpp took the last GPU of the list, which can be the slow one of a laptop.
- **Tested without a GPU.** GitHub runs all tests with a driver that calculates on the CPU. The test fails if the model did not run through Vulkan.
  Calculating with 16 bits and cooperative matrices are switched off there, as in the tests of llama.cpp: with them, this driver gave
  different answers to the same request. An Apple GPU with 16 bits did not. Cooperative matrices have therefore not been tested at all.

## Limits

- Not tested with real GPUs of AMD or Intel. SDXL has not been tried through Vulkan; it has the same operations as SD 1.x.
- LunarG removes old versions of the Windows SDK from its site after two years. Tags older than that cannot be built again without another source.
- No Docker image with Vulkan yet.
- Results differ a little from those of the CPU, because GPUs calculate with 16 bits.
