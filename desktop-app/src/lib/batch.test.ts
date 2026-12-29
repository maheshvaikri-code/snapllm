import { describe, expect, it } from 'vitest';
import { addResults, MOST_PROMPTS, MOST_REQUESTS, newEntry, parseBatchFile, readRequestFile, toCsv, toRequests } from './batch';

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

describe('large files', () => {
  const answer = (id: string, body: unknown, status = 200) => JSON.stringify({ custom_id: id, response: { status_code: status, body }, error: null });

  it('knows questions from requests', () => {
    expect(readRequestFile('\uFEFFWho?\r\n\r\n  Why?  \n')).toEqual({ count: 2, plain: true, endpoint: '/v1/chat/completions' });
    expect(readRequestFile('{"custom_id":"a","url":"/v1/embeddings"}').endpoint).toBe('/v1/embeddings');
    expect(readRequestFile('{"a": 1} is what?').plain).toBe(true);
    expect(() => readRequestFile('{"prompt": "a"}')).toThrow('not requests');
    expect(readRequestFile('42').plain).toBe(true);
    expect(() => readRequestFile(' \n ')).toThrow('empty');
    expect(() => readRequestFile('x\n'.repeat(MOST_REQUESTS + 1))).toThrow('50,001');
  });

  it('makes a request of each question', () => {
    const [first, second] = toRequests('Who "is" it?\n\nWhy?', 'tiny', ' Be brief. ', 50).split('\n').map((line) => JSON.parse(line));
    expect(first).toEqual({
      custom_id: 'line-1', method: 'POST', url: '/v1/chat/completions',
      body: { model: 'tiny', max_tokens: 50, messages: [{ role: 'system', content: 'Be brief.' }, { role: 'user', content: 'Who "is" it?' }] },
    });
    expect(second.custom_id).toBe('line-2');
    expect(JSON.parse(toRequests('A', 'tiny', '', 5)).body.messages).toHaveLength(1);
  });

  it('writes a table in the order of the questions', () => {
    const requests = toRequests('A, "B"\nWhy?\nC', 'tiny', 'x', 5);
    const answers = [
      answer('line-3', { choices: [{ message: { content: '=HYPERLINK("x")\nmore' } }] }),
      answer('line-1', { choices: [{ message: { content: '-5' } }] }),
    ].join('\n');
    const errors = JSON.stringify({ custom_id: 'line-2', response: null, error: { code: 'batch_cancelled', message: 'It was cancelled' } });
    expect(toCsv(requests, answers, errors)).toBe('\uFEFFid,question,answer,problem\r\n' +
      '"line-1","A, ""B""","-5",""\r\n"line-2","Why?","","It was cancelled"\r\n"line-3","C","\'=HYPERLINK(""x"")\nmore",""\r\n');
  });

  it('names answers that are cut off or empty', () => {
    const chat = (id: string, content: string | null, finish_reason: string) => answer(id, { choices: [{ message: { content }, finish_reason }] });
    const table = toCsv('', [
      chat('a', 'Half an', 'length'), chat('b', '', 'length'), chat('c', null, 'tool_calls'), chat('d', ' ', 'stop'), chat('e', 'Fine', 'stop'),
      answer('f', { type: 'message', content: [{ type: 'text', text: 'Half' }], stop_reason: 'max_tokens' }),
    ].join('\n'), '');
    for (const text of ['"a","","Half an","The answer is cut off', '"b","","","The model needed all tokens', '"c","","","The model wants to use a tool',
      '"d",""," ","The answer is empty"', '"e","","Fine",""', '"f","","Half","The answer is cut off']) expect(table).toContain(text);
  });

  it('reads the answers of all endpoints', () => {
    const table = toCsv('', [
      answer('a', { choices: [{ text: 'one' }] }),
      answer('b', { output: [{ type: 'reasoning', content: [{ type: 'reasoning_text', text: 'Hm' }] }, { type: 'message', content: [{ type: 'output_text', text: 'two' }] }] }),
      answer('c', { type: 'message', content: [{ type: 'text', text: 'three' }] }),
      answer('d', { data: [1] }), answer('e', { error: { message: 'busy' } }, 503),
    ].join('\n'), '');
    for (const text of ['"a","","one"', '"b","","two"', '"c","","three"', '"d","","{""data"":[1]}"', '"e","","","busy"']) expect(table).toContain(text);
  });
});
