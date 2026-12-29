import { describe, expect, it } from 'vitest';
import { addCallParts, denyOpenCalls, endLostCalls, messagesForModel, readArguments, resultText, splitName, type ToolCall } from './tools';

const call = (id: string, state: ToolCall['state'], result?: string): ToolCall => ({ id, name: 'files__read', arguments: '{"a":1}', state, result });

describe('tools in chats', () => {
  it('puts calls together that arrive in pieces', () => {
    let calls = addCallParts([], [{ index: 0, id: 'a', function: { name: 'x__y', arguments: '{"q":' } }]);
    calls = addCallParts(calls, [{ index: 0, function: { arguments: '1}' } }, { index: 1, id: 'b', function: { name: 'x__z', arguments: '{}' } }]);
    expect(calls).toEqual([
      { id: 'a', name: 'x__y', arguments: '{"q":1}', state: 'waiting' }, { id: 'b', name: 'x__z', arguments: '{}', state: 'waiting' },
    ]);
  });

  it('sends calls with their results, also those that were not allowed', () => {
    const sent = messagesForModel([
      { role: 'user', content: 'Read it' }, { role: 'assistant', content: '', toolCalls: [call('a', 'done', 'text'), call('b', 'denied')] },
    ], 100);
    expect(sent.map(({ role }) => role)).toEqual(['user', 'assistant', 'tool', 'tool']);
    expect(sent[1].tool_calls).toHaveLength(2);
    expect(sent[2]).toEqual({ role: 'tool', tool_call_id: 'a', content: 'text' });
    expect(sent[3].content).toContain('did not allow');
  });

  it('never begins with a result whose call was left out', () => {
    const messages = [{ role: 'assistant' as const, content: '', toolCalls: [call('a', 'done', '1'), call('b', 'done', '2')] }, { role: 'user' as const, content: 'x' }];
    expect(messagesForModel(messages, 3).map(({ role }) => role)).toEqual(['user']);
  });

  it('closes calls that nobody decides about any more', () => {
    const message = { toolCalls: [call('a', 'waiting'), call('b', 'running'), call('c', 'done', 'x')] };
    expect(denyOpenCalls(message).toolCalls.map(({ state }) => state)).toEqual(['denied', 'denied', 'done']);
    expect(endLostCalls(message).toolCalls.map(({ state }) => state)).toEqual(['waiting', 'failed', 'done']);
  });

  it('reads names, arguments and results', () => {
    expect(splitName('my-files__read__all')).toEqual({ server: 'my-files', tool: 'read__all' });
    expect([readArguments(''), readArguments('[1]'), readArguments('{')]).toEqual([{}, null, null]);
    expect(resultText({ content: [{ type: 'text', text: 'a' }, { type: 'image' }], is_error: false })).toBe('a\n[image, which cannot be shown here]');
    expect(resultText({ content: [], is_error: false, structured_content: { a: 1 } })).toBe('{"a":1}');
    expect(resultText({ content: [{ type: 'text', text: 'x'.repeat(30000) }], is_error: false })).toHaveLength(20024);
  });
});
