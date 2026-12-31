import { beforeEach, describe, expect, it, vi } from 'vitest';
import { forgetContent, hasContent, noticePerson } from './browserData';

describe('what the browser keeps', () => {
  beforeEach(() => {
    // Like the one of a browser: only the entries are listed
    const entries: Record<string, string> = {};
    Object.defineProperties(entries, {
      getItem: { value: (key: string) => (Object.keys(entries).includes(key) ? entries[key] : null) },
      setItem: { value: (key: string, value: string) => { entries[key] = value; } },
      removeItem: { value: (key: string) => { delete entries[key]; } },
    });
    vi.stubGlobal('localStorage', entries);
  });

  it('forgets chats, but not how the page looks', () => {
    localStorage.setItem('snapllm-app-store', '{"theme":"dark"}');
    localStorage.setItem('other-app', 'x');
    localStorage.setItem('snapllm_conversations', '[]');
    expect(hasContent()).toBe(false);
    localStorage.setItem('snapllm_conversations', '[{"id":"1"}]');
    localStorage.setItem('snapllm_agent_runs', '[1]');
    expect(hasContent()).toBe(true);
    forgetContent();
    expect(Object.keys(localStorage).sort()).toEqual(['other-app', 'snapllm-app-store']);
  });

  it('notices another person', () => {
    localStorage.setItem('snapllm_conversations', '[1]');
    expect(noticePerson(undefined)).toBe(false);
    expect(noticePerson('admin')).toBe(false);
    expect(noticePerson('person_a')).toBe(false);
    expect(noticePerson('person_a')).toBe(false);
    expect(localStorage.getItem('snapllm_conversations')).toBe('[1]');
    expect(noticePerson('person_b')).toBe(true);
    expect(localStorage.getItem('snapllm_conversations')).toBeNull();
    expect(noticePerson('person_b')).toBe(false);
  });
});
