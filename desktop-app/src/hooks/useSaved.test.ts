import { afterEach, describe, expect, it, vi } from 'vitest';
import { saveList } from './useSaved';

afterEach(() => vi.unstubAllGlobals());

describe('saveList', () => {
  it('drops the oldest entries if the browser has no more room', () => {
    let saved = '';
    vi.stubGlobal('localStorage', {
      setItem: (_: string, value: string) => {
        if (value.length > 12) throw new Error('QuotaExceededError');
        saved = value;
      },
    });
    saveList('key', [1111, 2222, 3333, 4444]);
    expect(saved).toBe('[1111,2222]');
    saveList('key', ['far too long for this browser']);
    expect(saved).toBe('[]');
  });

  it('gives up quietly if nothing can be saved', () => {
    vi.stubGlobal('localStorage', { setItem: () => { throw new Error('blocked'); } });
    expect(() => saveList('key', [1, 2, 3])).not.toThrow();
  });
});
