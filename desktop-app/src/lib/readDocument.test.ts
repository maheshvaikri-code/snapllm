import { describe, expect, it } from 'vitest';
import { decodeText, readDocument } from './readDocument';
import { embeddingFiles, isEmbeddingModel } from './embeddingModels';

describe('text of files', () => {
  it('explains files that cannot be read', async () => {
    const read = (content: BlobPart, name: string) => readDocument(new File([content], name));
    await expect(read('not a zip file', 'a.docx')).rejects.toThrow('damaged');
    await expect(read(new Uint8Array([1, 0, 2]), 'a.bin')).rejects.toThrow('cannot be read');
    await expect(read(' \n', 'a.txt')).rejects.toThrow('no text');
    await expect(read('x'.repeat(8 * 1024 * 1024 + 1), 'a.txt')).rejects.toThrow('more than 8 MB');
  });

  it('knows encodings', () => {
    expect(decodeText(new TextEncoder().encode('Grüße 東京'))).toBe('Grüße 東京');
    expect(decodeText(new Uint8Array([0x47, 0x72, 0xfc, 0xdf, 0x65]))).toBe('Grüße');
    expect(decodeText(new Uint8Array([0xff, 0xfe, 0x47, 0x00, 0xfc, 0x00]))).toBe('Gü');
  });
});

describe('models for documents', () => {
  it('are found by type or by name', () => {
    expect(isEmbeddingModel({ id: 'my-model', type: 'embedding' })).toBe(true);
    expect(isEmbeddingModel({ id: 'gpu/bge-m3', type: 'llm' })).toBe(true);
    expect(isEmbeddingModel({ id: 'gpu/llama', type: 'llm' })).toBe(false);
    const file = (filename: string) => ({ path: `/m/${filename}`, filename, name: filename, size_bytes: 5 });
    expect(embeddingFiles([file('nomic-embed-text-v1.5.Q8_0.gguf'), file('Qwen3-0.6B.gguf')] as never)).toHaveLength(1);
  });
});
