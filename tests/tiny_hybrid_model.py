"""Writes a tiny model with random weights and the architecture of Qwen3.5.

It says nothing useful, but keeps its memory like a real hybrid model: some layers have
one state for the whole text. Tests need no download for this. Every byte is a token.
"""

import array
import random
import struct
import sys

TEXT, INT, FLOAT, ARRAY = 8, 4, 6, 9
EMBEDDING, HEADS, HEAD, FORWARD = 32, 2, 16, 64
STATE, STATE_HEADS, KERNEL = 8, 2, 4
LAYERS = 4


def byte_tokens():
    """The printable characters that stand for the 256 bytes in tokenizers like GPT-2's."""
    plain = [*range(33, 127), *range(161, 173), *range(174, 256)]
    others = iter(range(256, 512))
    return [chr(byte if byte in plain else next(others)) for byte in range(256)]


def text(value):
    data = value.encode()
    return struct.pack("<Q", len(data)) + data


def write_model(path, fills_gaps=False):
    marks = ["<|im_end|>", "<|im_start|>"] + ["<|fim_prefix|>", "<|fim_middle|>", "<|fim_suffix|>"] * fills_gaps
    tokens = byte_tokens() + marks
    strings = lambda values: struct.pack("<IQ", TEXT, len(values)) + b"".join(map(text, values))
    integers = lambda values: struct.pack(f"<IQ{len(values)}i", 5, len(values), *values)
    name = "qwen35."
    settings = [
        ("general.architecture", TEXT, text("qwen35")),
        ("general.name", TEXT, text("tiny hybrid test model")),
        (name + "block_count", INT, LAYERS),
        (name + "context_length", INT, 8192),
        (name + "embedding_length", INT, EMBEDDING),
        (name + "feed_forward_length", INT, FORWARD),
        (name + "attention.head_count", INT, HEADS),
        (name + "attention.head_count_kv", INT, 1),
        (name + "attention.key_length", INT, HEAD),
        (name + "attention.value_length", INT, HEAD),
        (name + "attention.layer_norm_rms_epsilon", FLOAT, 1e-6),
        (name + "rope.dimension_sections", ARRAY, integers([3, 3, 2, 0])),
        (name + "rope.dimension_count", INT, HEAD),
        (name + "rope.freq_base", FLOAT, 10000.0),
        (name + "ssm.conv_kernel", INT, KERNEL),
        (name + "ssm.state_size", INT, STATE),
        (name + "ssm.group_count", INT, STATE_HEADS),
        (name + "ssm.time_step_rank", INT, STATE_HEADS),
        (name + "ssm.inner_size", INT, STATE * STATE_HEADS),
        (name + "full_attention_interval", INT, 2),
        ("tokenizer.ggml.model", TEXT, text("gpt2")),
        ("tokenizer.ggml.pre", TEXT, text("qwen35")),
        ("tokenizer.ggml.tokens", ARRAY, strings(tokens)),
        ("tokenizer.ggml.token_type", ARRAY, integers([1] * 256 + [3] * len(marks))),
        ("tokenizer.ggml.merges", ARRAY, strings([])),
        ("tokenizer.ggml.eos_token_id", INT, 256),
        ("tokenizer.ggml.padding_token_id", INT, 256),
    ]
    inner = STATE * STATE_HEADS
    tensors = [("token_embd.weight", [EMBEDDING, len(tokens)]), ("output_norm.weight", [EMBEDDING])]
    for layer in range(LAYERS):
        parts = [("attn_norm.weight", [EMBEDDING]), ("post_attention_norm.weight", [EMBEDDING]),
                 ("ffn_gate.weight", [EMBEDDING, FORWARD]), ("ffn_up.weight", [EMBEDDING, FORWARD]),
                 ("ffn_down.weight", [FORWARD, EMBEDDING])]
        if layer % 2 == 0:             # One state for the whole text
            parts += [("attn_qkv.weight", [EMBEDDING, 3 * inner]), ("attn_gate.weight", [EMBEDDING, inner]),
                      ("ssm_conv1d.weight", [KERNEL, 3 * inner]), ("ssm_dt.bias", [STATE_HEADS]),
                      ("ssm_a", [STATE_HEADS]), ("ssm_beta.weight", [EMBEDDING, STATE_HEADS]),
                      ("ssm_alpha.weight", [EMBEDDING, STATE_HEADS]), ("ssm_norm.weight", [STATE]),
                      ("ssm_out.weight", [inner, EMBEDDING])]
        else:
            parts += [("attn_q.weight", [EMBEDDING, HEAD * HEADS * 2]), ("attn_k.weight", [EMBEDDING, HEAD]),
                      ("attn_v.weight", [EMBEDDING, HEAD]), ("attn_output.weight", [HEAD * HEADS, EMBEDDING]),
                      ("attn_q_norm.weight", [HEAD]), ("attn_k_norm.weight", [HEAD])]
        tensors += [(f"blk.{layer}.{part}", shape) for part, shape in parts]

    header = struct.pack("<4sIQQ", b"GGUF", 3, len(tensors), len(settings))
    for key, kind, value in settings:
        if kind == INT:
            value = struct.pack("<I", value)
        elif kind == FLOAT:
            value = struct.pack("<f", value)
        header += text(key) + struct.pack("<I", kind) + value
    chance = random.Random(7)
    data = b""
    for tensor, shape in tensors:
        header += text(tensor) + struct.pack(f"<I{len(shape)}QIQ", len(shape), *shape, 0, len(data))
        count = shape[0] * (shape[1] if len(shape) > 1 else 1)
        norm = "norm" in tensor
        numbers = array.array("f", (1.0 if norm else chance.gauss(0, 0.3) for _ in range(count)))
        if sys.byteorder == "big":
            numbers.byteswap()
        data += numbers.tobytes()
        data += b"\0" * (-len(data) % 32)
    header += b"\0" * (-len(header) % 32)
    with open(path, "wb") as file:
        file.write(header + data)


if __name__ == "__main__":
    write_model(sys.argv[1])
