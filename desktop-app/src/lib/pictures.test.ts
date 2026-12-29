import { describe, expect, it } from 'vitest';
import { keepPictures, messagesWithPictures, withKeptPictures, withoutPictures } from './pictures';

const url = (name: string) => ({ type: 'image_url', image_url: { url: name } });

describe('pictures in chats', () => {
  it('sends them before the text of their message', () => {
    expect(messagesWithPictures([
      { role: 'system', content: 'Be brief' }, { role: 'user', content: 'What is it?', pictures: ['a', 'b'] },
      { role: 'assistant', content: 'A cat' }, { role: 'user', content: '', pictures: ['c'] },
    ])).toEqual([
      { role: 'system', content: 'Be brief' }, { role: 'user', content: [url('a'), url('b'), { type: 'text', text: 'What is it?' }] },
      { role: 'assistant', content: 'A cat' }, { role: 'user', content: [url('c')] },
    ]);
  });

  it('leaves out the oldest if there are too many, and says so', () => {
    const many = (count: number) => Array.from({ length: count }, (_, i) => `${i}`);
    const [first, second, third] = messagesWithPictures([
      { role: 'user', content: 'one', pictures: many(3) }, { role: 'user', content: 'two', pictures: many(8) }, { role: 'user', content: 'three', pictures: many(8) },
    ]);
    expect(first.content).toBe('[3 pictures no longer available]\none');
    expect(second.content).toHaveLength(9);
    expect(third.content).toHaveLength(9);
  });

  it('saves only their number', () => {
    const saved = withoutPictures({ content: 'x', pictures: ['a'], lostPictures: 1 });
    expect(JSON.parse(JSON.stringify(saved))).toEqual({ content: 'x', lostPictures: 2 });
    expect(messagesWithPictures([{ role: 'user', ...saved }])[0].content).toContain('2 pictures no longer available');
    expect(withoutPictures({ content: 'x' })).toEqual({ content: 'x' });
  });

  it('puts them back after a visit to another page', () => {
    const message = { id: '1', content: 'x', pictures: ['a'], lostPictures: 1 };
    const saved = JSON.parse(JSON.stringify(withoutPictures(message)));
    expect(withKeptPictures(saved)).toEqual(saved);
    keepPictures('1', ['a']);
    expect(withKeptPictures(saved)).toEqual(message);
  });
});
