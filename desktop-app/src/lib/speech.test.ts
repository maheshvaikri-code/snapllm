import { describe, expect, it } from 'vitest';
import { isListener, isSpeaker, minutes, projectorFor, speechFiles, subtitles, wavFile } from './speech';

const file = (path: string, size_bytes = 9) => ({ path, filename: path.split('/').pop()!, name: path, size_bytes }) as never;

describe('speech', () => {
  it('finds the second file of a model', () => {
    const all = [
      file('/m/mmproj-Qwen3-ASR-0.6B-Q8_0.gguf'), file('/m/mmproj-Soprano-1.1-80M-F16.gguf'), file('/m/b/gemma-3-mmproj-f16.gguf'),
      file('/m/Qwen3-ASR-0.6B-Q8_0.gguf'), file('/m/Soprano-1.1-80M-F32.gguf'), file('/m/chat-7b-Q4_K_M.gguf'), file('/m/Qwen3-TTS-1.7B-Q8_0.gguf'),
    ];
    const name = (path: string) => projectorFor(path, all)?.path;
    expect(name('/m/Soprano-1.1-80M-F32.gguf')).toBe('/m/mmproj-Soprano-1.1-80M-F16.gguf');
    expect(name('/m/b/gemma-3-Q4_K_M.gguf')).toBe('/m/b/gemma-3-mmproj-f16.gguf');
    expect(name('/m/chat-7b-Q4_K_M.gguf')).toBeUndefined();
    expect(speechFiles(all, true).map(({ model, projector }) => [model.path, !!projector])).toEqual([['/m/Qwen3-ASR-0.6B-Q8_0.gguf', true]]);
    expect(speechFiles(all, false).map(({ model, projector }) => [model.path, !!projector]))
      .toEqual([['/m/Soprano-1.1-80M-F32.gguf', true], ['/m/Qwen3-TTS-1.7B-Q8_0.gguf', false]]);
  });

  it('knows what models on other servers do by their names', () => {
    expect(isListener({ id: 'lab/openai/whisper-large-v3' })).toBe(true);
    expect(isSpeaker({ id: 'lab/kokoro' })).toBe(true);
    expect(isListener({ id: 'my-whisper-notes', type: 'llm' })).toBe(false);
    expect(isSpeaker({ id: 'voice', type: 'speech' })).toBe(true);
  });

  it('writes times', () => {
    expect(minutes(65.4)).toBe('1:05');
    expect(subtitles([{ start: 0.5, end: 2, text: 'Hi\n there ' }, { start: 3661.0004, end: 3662.5, text: 'Bye' }]))
      .toBe('1\n00:00:00,500 --> 00:00:02,000\nHi there\n\n2\n01:01:01,000 --> 01:01:02,500\nBye\n');
  });

  it('writes WAV files', async () => {
    const data = new DataView(await wavFile(new Float32Array([0, 1, -2]), 16000).arrayBuffer());
    expect(data.byteLength).toBe(50);
    expect([data.getUint32(24, true), data.getUint32(40, true), data.getInt16(44, true), data.getInt16(46, true), data.getInt16(48, true)])
      .toEqual([16000, 6, 0, 32767, -32767]);
  });
});
