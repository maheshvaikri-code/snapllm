# ADR 030: One rule for the memory of all GPUs

## Decision

SnapLLM asks each GPU how much memory is free, also with CUDA, and puts as many layers of a model there as fit. A fifth of the free memory
of each GPU, at most 4 GB, stays free for conversations and calculations. `--vram-budget` lowers what SnapLLM may use.

## Reasons

- **7 GB were assumed for each NVIDIA GPU.** A 10 GB model was divided on a GPU with 24 GB, which is slow. A 5 GB model went as a whole on a GPU with 4 GB,
  where it does not fit.
- **The budget used a rule of its own.** It assumed 32 layers and put at least 8 of them on the GPU, also if they were too large.
- **Image models had a limit of 12 GB on all GPUs.** SnapLLM counted twice the size of the file, so SDXL with 6.5 GB was refused. It now counts
  the file and 2 GB for the calculation, as in ADR 028. The limit is the memory of the first GPU. Files of up to 6 GB may be tried on every GPU, as before.
- **`--gpu-layers` and `--vram-budget` only reached models named on the command line.** They are now the default for all models except image models.
  A request with `n_gpu_layers` or the strategy `cpu` or `gpu` still wins, but is refused if its layers need more than the budget.
- **A model larger than the budget was refused, after all others had been removed.** It is now divided. Models that were not used for a while make
  room first, because a divided model is much slower. A model that comes back keeps the settings it was loaded with.

## Limits

- The budget is for chat models. Vision and speech models get what chat models leave of it, but are not counted themselves. Image models do not use it.
- Not yet run on a GPU of NVIDIA. The function that asks CUDA is the one that llama.cpp uses.
- If a GPU does not say how much memory it has, 7 GB are assumed as before, or the budget if there is one.
- The reserve does not depend on the length of the conversations. Many long ones can need more than a fifth on a small GPU.
