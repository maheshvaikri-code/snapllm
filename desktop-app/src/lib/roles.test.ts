import { describe, expect, it } from 'vitest';
import { canOpen, roleTitle } from './roles';

describe('roles', () => {
  it('shows each role the pages it can use', () => {
    expect(canOpen('user', '/chat')).toBe(true);
    expect(canOpen('viewer', '/chat')).toBe(false);
    expect(canOpen('user', '/')).toBe(false);
    expect(canOpen('viewer', '/audit')).toBe(true);
    expect(canOpen('user', '/audit')).toBe(false);
    expect(canOpen('operator', '/models')).toBe(true);
    expect(canOpen('operator', '/keys')).toBe(false);
    expect(canOpen('user', '/my-keys')).toBe(true);
    expect(canOpen('viewer', '/my-keys')).toBe(false);
    for (const role of ['user', 'viewer', 'operator', 'admin'] as const) {
      expect(canOpen(role, '/usage')).toBe(true);
      expect(canOpen(role, '/settings')).toBe(true);  // To connect with another key
    }
  });
  it('shows everything to admins, and until the role is known', () => {
    expect(canOpen('admin', '/keys')).toBe(true);
    expect(canOpen(undefined, '/keys')).toBe(true);
  });
  it('names roles', () => expect(roleTitle('viewer')).toBe('Viewer'));
});
