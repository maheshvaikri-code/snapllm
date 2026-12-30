import { afterEach, describe, expect, it, vi } from 'vitest';
import { invoke } from '@tauri-apps/api/core';
import { api, getApiBaseUrl, listBatches } from './api';
import { ensureDaemonRunning, isCertificateRefused, startCommand } from './daemon';

let protocols: string[] = [];           // What the server speaks each time it is asked; the last one stays
vi.mock('@tauri-apps/api/core', () => ({
  invoke: vi.fn(async (command: string) => {
    if (command === 'daemon_protocol') return protocols.length > 1 ? protocols.shift() : protocols[0];
    return command === 'daemon_status' ? 'running (pid 42)' : 'attached';
  }),
}));

const inDesktopApp = (answers: (address: string) => boolean) => {
  vi.mocked(invoke).mockClear();
  vi.stubGlobal('window', { __TAURI__: {}, setTimeout: (callback: () => void) => { callback(); return 0; } });
  const fetchMock = vi.fn(async (address: string) => {
    if (!answers(address)) throw new TypeError('Failed to fetch');
    return { ok: true };
  });
  vi.stubGlobal('fetch', fetchMock);
  return fetchMock;
};
const commands = () => vi.mocked(invoke).mock.calls.map(([command]) => command);

describe('daemon lifecycle bridge', () => {
  afterEach(() => vi.unstubAllGlobals());

  it('does not attempt native process control in a browser build', async () => {
    await expect(ensureDaemonRunning()).resolves.toBe(false);
  });

  it('attaches the supervisor only after a healthy daemon probe', async () => {
    protocols = ['http'];
    const fetchMock = inDesktopApp(() => true);
    await expect(ensureDaemonRunning()).resolves.toBe(true);
    expect(commands()).toEqual(['daemon_protocol', 'daemon_status', 'daemon_start']);
    expect(fetchMock).toHaveBeenCalledWith('http://localhost:6930/health', { cache: 'no-store' });
    expect(getApiBaseUrl()).toBe('http://localhost:6930');
  });

  it('uses https:// for all requests if the server does', async () => {
    protocols = ['https'];
    inDesktopApp((address) => address.startsWith('https://localhost:6930/'));
    await expect(ensureDaemonRunning()).resolves.toBe(true);
    expect(getApiBaseUrl()).toBe('https://localhost:6930');
    expect(isCertificateRefused()).toBe(false);
    expect(commands()).not.toContain('daemon_stop');
    expect(api.defaults.baseURL).toBe('https://localhost:6930/api/v1');
    const get = vi.spyOn(api, 'get').mockResolvedValue({ data: { data: [] } });
    await listBatches(false);
    expect(get).toHaveBeenCalledWith('/v1/batches', expect.objectContaining({ baseURL: 'https://localhost:6930' }));
    get.mockRestore();
  });

  it('never stops or replaces a server whose certificate it refuses', async () => {
    protocols = ['https'];
    inDesktopApp(() => false);
    await expect(ensureDaemonRunning()).resolves.toBe(false);
    expect(isCertificateRefused()).toBe(true);
    expect(commands()).toEqual(['daemon_protocol']);
  });

  it('starts the server if none runs, and waits for it', async () => {
    protocols = ['none', 'none', 'http'];
    inDesktopApp(() => true);
    await expect(ensureDaemonRunning()).resolves.toBe(true);
    expect(commands()).toEqual(['daemon_protocol', 'daemon_status', 'daemon_stop', 'daemon_start', 'daemon_protocol', 'daemon_protocol']);
    expect(getApiBaseUrl()).toBe('http://localhost:6930');
    expect(isCertificateRefused()).toBe(false);
  });

  it('replaces a server that hangs', async () => {
    protocols = ['unknown', 'http'];
    inDesktopApp(() => true);
    await expect(ensureDaemonRunning()).resolves.toBe(true);
    expect(commands()).toContain('daemon_stop');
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
