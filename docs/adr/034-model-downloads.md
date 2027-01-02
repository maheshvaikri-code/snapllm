# ADR 034: SnapLLM downloads models itself

## Decision

The server downloads GGUF files from Hugging Face into the models folder, when an admin or operator asks for it. Size, version and checksum
come from Hugging Face and not from the client. A file gets its final name only after its checksum was right.

## Reasons

- **The first start was the hardest part.** People had to find the right file, and move gigabytes into a folder that is often on another computer.
- **The server, not the browser.** Downloads go on when the page is closed, and it is the server that needs the file.
- **One source.** A field for any address would let an operator reach servers in the own network. Redirects are only followed to
  Hugging Face itself. Companies can set a copy of their own, which only an admin of the computer can do.
- **A fixed version.** The commit is part of each address, so a file cannot change between two tries.
- **Only GGUF.** Formats such as `.ckpt` can contain programs. GGUF is only data.
- **One after the other.** Several at the same time are not faster, and a disk then fills in ways that are hard to predict.

## Limits

- A checksum shows that a file arrived unchanged. It does not show that its makers mean well.
- Models that need an account were not possible at first. [ADR 036](036-hugging-face-token.md) changed that. Private models still are not.
- Image models mostly use other formats and come from a browser.
