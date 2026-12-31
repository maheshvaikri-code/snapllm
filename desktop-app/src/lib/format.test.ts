import { describe, expect, it } from 'vitest';
import { duration, megabytes, milliseconds, modelPlace, modelType, speed } from './format';

describe('format', () => {
  it('shows durations', () => {
    expect([0, 59.9, 60, 3600, 11_100, 86_400, 187_200].map(duration))
      .toEqual(['0 s', '59 s', '1 min', '1 h', '3 h 5 min', '1 d', '2 d 4 h']);
  });
  it('shows milliseconds without a long tail', () => {
    expect([0.31, 123.66136449999999, 1234, 125_000].map(milliseconds)).toEqual(['0.3 ms', '124 ms', '1.2 s', '2 min']);
  });
  it('shows no speed before the first answer', () => {
    expect([undefined, 0, 8.42, 363.8970035786723, 1200].map(speed))
      .toEqual([undefined, undefined, '8.4 tokens/s', '364 tokens/s', '1,200 tokens/s']);
  });
  it('shows sizes', () => {
    expect([0, 0.5, 3.6, 1229].map(megabytes)).toEqual(['0 MB', '512 KB', '3.6 MB', '1.2 GB']);
  });
  it('names models', () => {
    expect([undefined, 'llm', 'embedding', 'diffusion', 'vision', 'transcription', 'speech'].map(modelType))
      .toEqual(['Text', 'Text', 'Embeddings', 'Images', 'Vision', 'Speech to text', 'Text to speech']);
    expect([{ device: 'gpu' }, { device: 'cpu' }, { device: 'remote', server: 'lab' }].map(modelPlace))
      .toEqual(['This computer, GPU', 'This computer, CPU', 'Server lab']);
    expect([[29, 29], [24, 29], [1, 400], [399, 400]].map(([gpu_layers, layers]) => modelPlace({ device: 'gpu', gpu_layers, layers })))
      .toEqual(['This computer, GPU', 'This computer, 83% on the GPU', 'This computer, 1% on the GPU', 'This computer, 99% on the GPU']);
    expect(modelPlace({ device: 'gpu', gpu_layers: 0, layers: 5 })).toBe('This computer, partly on the GPU');
    expect(modelPlace({ device: 'gpu', gpu_layers: 5, layers: 5, in_memory: false })).toBe('Waiting on the disk until its next use');
  });
});
