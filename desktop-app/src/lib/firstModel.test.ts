import { describe, expect, it } from 'vitest';
import type { ModelFit } from './api';
import { chatModels, computerText, fitText, fitWarning, formatSize, isTooLarge, modelIdFromPath, timeLeft } from './firstModel';

const GB = 1024 ** 3;
const file = (filename: string, size_bytes = 1000) =>
  ({ path: `/m/${filename}`, filename, name: filename, size_bytes, size_gb: 0, quantization: '' });

describe('first model', () => {
  it('says what to expect from a model', () => {
    const fit: ModelFit = { runs_on: 'gpu', tight: false, speed: 'fast', tokens_per_second: 41 };
    expect(fitText(fit)).toBe('Fast: about 30 words per second');
    expect(fitText({ ...fit, speed: 'slow', tokens_per_second: 1 })).toBe('Slow: about 1 word per second');
    expect(fitText({ ...fit, runs_on: 'too_large', speed: null, tokens_per_second: null })).toBe('');
    expect(fitWarning(fit)).toBe('');
    expect(fitWarning({ ...fit, runs_on: 'too_large' })).toBe('Too large for this computer');
    expect(fitWarning({ ...fit, runs_on: 'partly_gpu' })).toContain('graphics card');
    expect(fitWarning({ ...fit, tight: true })).toContain('Close other programs');
  });

  it('names the computer', () => {
    const gpu = { name: 'RTX 3090', shares_memory: false, memory_bytes: 24 * GB };
    expect(computerText({ memory_bytes: 64 * GB, gpu })).toBe('RTX 3090 (24 GB) and 64 GB of memory');
    expect(computerText({ memory_bytes: 16 * GB, gpu: { name: 'Apple M6', shares_memory: true, memory_bytes: null } })).toBe('Apple M6 with 16 GB of memory');
    expect(computerText({ memory_bytes: 8 * GB, gpu: null })).toBe('8 GB of memory');
    expect(computerText({ memory_bytes: null, gpu: null })).toBe('');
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

  it('says how long a download takes', () => {
    expect(timeLeft(1e9, 0)).toBe('');
    expect(timeLeft(1e6, 1e6)).toBe('less than a minute left');
    expect(timeLeft(60e6, 1e6)).toBe('about 1 minute left');
    expect(timeLeft(600e6, 1e6)).toBe('about 10 minutes left');
    expect(timeLeft(18e9, 1e6)).toBe('about 5 hours left');
  });

  it('names models and sizes', () => {
    expect(modelIdFromPath('C:\\Models\\Qwen3-4B-Q4_K_M.gguf')).toBe('qwen3-4b-q4-k-m');
    expect(formatSize(639446688)).toBe('639 MB');
    expect(formatSize(5027783488)).toBe('5.0 GB');
  });
});
