import { describe, expect, it } from 'vitest';
import { addResults, MOST_PROMPTS, newEntry, parseBatchFile } from './batch';

const reply = (generated_text: string, success = true, error?: string) =>
  ({ success, generated_text, error, tokens_generated: 3, latency_ms: 5 }) as never;

describe('batch', () => {
  it('gives each prompt its own answer when others are empty', () => {
    const [first, empty, last] = [newEntry('A'), newEntry(''), newEntry('B')];
    const done = addResults([first, empty, last], [first.id, last.id], [reply('to A'), reply('', false, 'too long')]);
    expect(done.map(({ result, error }) => [result, error]))
      .toEqual([['to A', undefined], [undefined, undefined], [undefined, 'too long']]);
  });

  it('reports a missing answer', () => {
    const entry = newEntry('A');
    expect(addResults([entry], [entry.id], [])[0].error).toBe('The model gave no answer.');
  });

  it('reads files', () => {
    expect(parseBatchFile('["A", {"prompt": "B", "system_prompt": "S"}, 5, null]').map(({ prompt, systemPrompt }) => [prompt, systemPrompt]))
      .toEqual([['A', undefined], ['B', 'S']]);
    expect(parseBatchFile('{"items": [{"prompt": "C"}]}')[0].prompt).toBe('C');
    expect(() => parseBatchFile('no')).toThrow('not a JSON file');
    expect(() => parseBatchFile('null')).toThrow('no prompts');
    expect(() => parseBatchFile(JSON.stringify(Array(MOST_PROMPTS + 1).fill('x')))).toThrow('at most 64');
  });
});
