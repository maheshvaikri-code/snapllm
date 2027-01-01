# ADR 035: Suggestions come from the hardware, not from a list of computers

## Decision

SnapLLM estimates for each model whether it fits, and how fast it writes: the speed of the memory, divided by what the model reads for
each token. It measures the speed of the main memory, and asks the NVIDIA driver about the card. Real chats correct the estimate.

## Reasons

- **People cannot know this.** Names such as `Q4_K_M` say nothing about whether a model runs well on their computer.
- **A list of computers is never complete.** New processors and cards appear all the time, and a wrong entry is worse than none.
- **Asking CUDA or ROCm before the first model is loaded** takes memory of the card and keeps it awake. The driver tells the same without that.
- **On the server,** because the browser can be on another computer. Programs can use the same advice.
- **Words per second** in the web UI, because most people do not know what a token is.
- **A short list of suggested models,** all free and from known makers. What is popular on Hugging Face changes daily, and nobody has checked it.

## Limits

- The efficiency was measured on one computer, an Apple M6. Others can differ until a chat corrects it. Corrections are not saved.
- Old processors can be slower than their memory allows.
- AMD and Intel cards do not tell the speed of their memory. SnapLLM expects 100 GB/s, which is less than almost all of them have.
- How good a model is cannot be measured here. The order in the list is by size.
