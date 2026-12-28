"""Writes a tiny BERT model with made-up weights, to test embeddings without a download."""

import random
import struct

WIDTH, HEADS, FEED_FORWARD, LONGEST = 32, 2, 64, 64


def text(value):
    data = value.encode()
    return struct.pack("<Q", len(data)) + data


def write(path, pooling=1):
    """`pooling` is 1 for the mean of all words, 4 for a model that ranks texts. Without it, the
    file has a layer for ranking and does not say so, like bge-reranker-v2-m3."""
    letters = "abcdefghijklmnopqrstuvwxyz0123456789.,?!"
    vocabulary = ["[PAD]", "[UNK]", "[CLS]", "[SEP]", "[MASK]", *("\u2581" + c for c in letters), *letters]

    def number(kind, code):
        return lambda value: struct.pack("<I" + code, kind, value)

    whole, real, yes = number(4, "I"), number(6, "f"), number(7, "?")
    settings = {
        "general.architecture": struct.pack("<I", 8) + text("bert"),
        "bert.context_length": whole(LONGEST), "bert.embedding_length": whole(WIDTH),
        "bert.feed_forward_length": whole(FEED_FORWARD), "bert.block_count": whole(1),
        "bert.attention.head_count": whole(HEADS), "bert.attention.layer_norm_epsilon": real(1e-12),
        "bert.attention.causal": yes(False), **({"bert.pooling_type": whole(pooling)} if pooling else {}),
        "tokenizer.ggml.model": struct.pack("<I", 8) + text("bert"),
        "tokenizer.ggml.token_type_count": whole(2),
        "tokenizer.ggml.tokens": struct.pack("<IIQ", 9, 8, len(vocabulary)) + b"".join(map(text, vocabulary)),
        "tokenizer.ggml.token_type": struct.pack("<IIQ", 9, 5, len(vocabulary)) +
        b"".join(struct.pack("<i", 3 if word.startswith("[") else 1) for word in vocabulary),
        "tokenizer.ggml.padding_token_id": whole(0), "tokenizer.ggml.unknown_token_id": whole(1),
        "tokenizer.ggml.cls_token_id": whole(2), "tokenizer.ggml.bos_token_id": whole(2),
        "tokenizer.ggml.seperator_token_id": whole(3), "tokenizer.ggml.eos_token_id": whole(3),
        "tokenizer.ggml.mask_token_id": whole(4),
    }
    tensors = {"token_embd.weight": (WIDTH, len(vocabulary)), "token_types.weight": (WIDTH, 2),
               "position_embd.weight": (WIDTH, LONGEST), "blk.0.ffn_up.weight": (WIDTH, FEED_FORWARD),
               "blk.0.ffn_up.bias": (FEED_FORWARD,), "blk.0.ffn_down.weight": (FEED_FORWARD, WIDTH),
               "blk.0.ffn_down.bias": (WIDTH,)}
    for name in ("attn_q", "attn_k", "attn_v", "attn_output"):
        tensors[f"blk.0.{name}.weight"], tensors[f"blk.0.{name}.bias"] = (WIDTH, WIDTH), (WIDTH,)
    for name in ("token_embd_norm", "blk.0.attn_output_norm", "blk.0.layer_output_norm"):
        tensors[name + ".weight"], tensors[name + ".bias"] = (WIDTH,), (WIDTH,)
    if not pooling:
        tensors.update({"cls.weight": (WIDTH, WIDTH), "cls.bias": (WIDTH,), "cls.output.weight": (WIDTH, 1), "cls.output.bias": (1,)})

    chance = random.Random(7)
    infos, data = b"", b""
    for name, shape in tensors.items():
        data += b"\0" * (-len(data) % 32)
        infos += text(name) + struct.pack(f"<I{len(shape)}QIQ", len(shape), *shape, 0, len(data))
        size = shape[0] * (shape[1] if len(shape) > 1 else 1)
        middle = 1.0 if name.endswith("norm.weight") else 0.0
        data += struct.pack(f"<{size}f", *(chance.gauss(middle, 0.1 if middle else 0.5) for _ in range(size)))
    head = struct.pack("<4sIQQ", b"GGUF", 3, len(tensors), len(settings))
    head += b"".join(text(name) + value for name, value in settings.items()) + infos
    with open(path, "wb") as file:
        file.write(head + b"\0" * (-len(head) % 32) + data)
