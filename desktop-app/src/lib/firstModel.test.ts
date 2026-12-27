import { describe, expect, it } from 'vitest';
import { chatModels, formatSize, isTooLarge, modelIdFromPath, suggestModels } from './firstModel';

const GB = 1024 ** 3;
const names = (memory?: number) => suggestModels(memory).map(({ name }) => name);
const file = (filename: string, size_bytes = 1000) =>
  ({ path: `/m/${filename}`, filename, name: filename, size_bytes, size_gb: 0, quantization: '' });

describe('first model', () => {
  it('suggests what fits into memory', () => {
    expect(names(2 * GB)).toEqual(['Qwen3 0.6B']);
    expect(names(8 * GB)).toEqual(['Qwen3 4B', 'Qwen3 0.6B']);
    expect(names(16 * GB)).toEqual(['Qwen3 8B', 'Qwen3 4B']);
    expect(names(128 * GB)).toEqual(['Qwen3 8B', 'Qwen3 4B']);
    expect(names()).toEqual(names(8 * GB));
    expect(names(0)).toEqual(names(8 * GB));
  });

  it('lists only files that can be loaded for chats', () => {
    const found = chatModels([
      file('qwen3-8b.gguf'), file('empty.gguf', 0), file('mmproj-gemma.gguf'), file('sdxl.safetensors'), file('llava-7b.gguf'),
      file('big-00001-of-00002.gguf'), file('big-00002-of-00002.gguf'),
    ]);
    expect(found.map(({ filename }) => filename)).toEqual(['qwen3-8b.gguf', 'big-00001-of-00002.gguf']);
  });

  it('warns only if the memory is known and too small', () => {
    expect(isTooLarge(15 * GB, 16 * GB)).toBe(true);
    expect(isTooLarge(5 * GB, 16 * GB)).toBe(false);
    expect(isTooLarge(500 * GB, 0)).toBe(false);
  });

  it('names models and sizes', () => {
    expect(modelIdFromPath('C:\\Models\\Qwen3-4B-Q4_K_M.gguf')).toBe('qwen3-4b-q4-k-m');
    expect(formatSize(639446688)).toBe('639 MB');
    expect(formatSize(5027783488)).toBe('5.0 GB');
  });
});
