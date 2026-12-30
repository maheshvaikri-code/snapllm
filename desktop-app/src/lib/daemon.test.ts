import { describe, expect, it, vi } from 'vitest';
import { ensureDaemonRunning, startCommand } from './daemon';

vi.mock('@tauri-apps/api/core', () => ({
  invoke: vi.fn(async (command: string) => command === 'daemon_status' ? 'running (pid 42)' : 'attached'),
}));

describe('daemon lifecycle bridge', () => {
  it('does not attempt native process control in a browser build', async () => {
    await expect(ensureDaemonRunning()).resolves.toBe(false);
  });

  it('attaches the supervisor only after a healthy daemon probe', async () => {
    vi.stubGlobal('window', { __TAURI__: {}, setTimeout: (callback: () => void) => { callback(); return 0; } });
    const fetchMock = vi.fn().mockResolvedValue({ ok: true });
    vi.stubGlobal('fetch', fetchMock);

    await expect(ensureDaemonRunning()).resolves.toBe(true);
    const { invoke } = await import('@tauri-apps/api/core');
    expect(invoke).toHaveBeenCalledWith('daemon_status');
    expect(invoke).toHaveBeenCalledWith('daemon_start');
    expect(fetchMock).toHaveBeenCalledWith('http://127.0.0.1:6930/health', { cache: 'no-store' });

    vi.unstubAllGlobals();
  });
});

describe('startCommand', () => {
  it('uses the port of the address this page uses', () => {
    expect(startCommand('http://127.0.0.1:6931', 'http://127.0.0.1:6931')).toBe('snapllm --daemon --port 6931');
  });

  it('allows a page from another address', () => {
    expect(startCommand('http://127.0.0.1:6930', 'http://localhost:9780'))
      .toBe('snapllm --daemon --port 6930 --cors-origin http://localhost:9780');
  });

  it('does not leave out the certificate', () => {
    expect(startCommand('https://localhost:6930', 'https://localhost:6930')).toBe('snapllm --daemon --port 6930 --tls-cert FILE --tls-key FILE');
  });
});
