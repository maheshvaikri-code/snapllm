import { invoke } from '@tauri-apps/api/core';
import { getApiBaseUrl, isTauriAvailable, setServerAddress } from './api';

export type DaemonAction = 'start' | 'stop' | 'status';

export const daemonCommand = async (action: DaemonAction): Promise<string> => {
  if (!isTauriAvailable()) throw new Error('Daemon controls are available in SnapLLM Desktop.');
  const command = action === 'start' ? 'daemon_start' : action === 'stop' ? 'daemon_stop' : 'daemon_status';
  return invoke<string>(command);
};

// The command that starts a server at the address this page uses. A page from
// another address also has to be allowed to call it.
export const startCommand = (
  apiAddress: string = getApiBaseUrl(),
  pageOrigin: string = window.location.origin,
): string => {
  const api = new URL(apiAddress, pageOrigin);
  const port = api.port || (api.protocol === 'https:' ? '443' : '80');
  const https = api.protocol === 'https:' ? ' --tls-cert FILE --tls-key FILE' : '';
  const command = `snapllm --daemon --port ${port}${https}`;
  return /^https?:/.test(pageOrigin) && pageOrigin !== api.origin
    ? `${command} --cors-origin ${pageOrigin}`
    : command;
};

type Protocol = 'http' | 'https' | 'none' | 'unknown';

// A certificate is made for a name, so not 127.0.0.1
const localAddress = (protocol: 'http' | 'https') => `${protocol}://localhost:6930`;

const answersAt = async (address: string): Promise<boolean> => {
  try {
    return (await fetch(`${address}/health`, { cache: 'no-store' })).ok;
  } catch {
    return false;
  }
};

let refusesCertificate = false;

/** True if a server with https:// runs on this computer, but this app cannot connect to it. */
export const isCertificateRefused = (): boolean => refusesCertificate;

/** Uses http:// or https://, whichever the server on this computer speaks. True if it answers. */
const findServer = async (): Promise<boolean> => {
  const protocol = await invoke<Protocol>('daemon_protocol');
  refusesCertificate = false;
  if (protocol !== 'http' && protocol !== 'https') return false;
  const address = localAddress(protocol);
  setServerAddress(address);
  const answers = await answersAt(address);
  refusesCertificate = protocol === 'https' && !answers;
  return answers;
};

export const ensureDaemonRunning = async (): Promise<boolean> => {
  if (!isTauriAvailable()) return false;
  try {
    const running = await findServer();
    // Never stop a server with a certificate: this app would start it again without
    if (refusesCertificate) return false;
    const status = await daemonCommand('status');
    if (running) {
      // Attach the Tauri supervisor to a daemon started by the CLI/login task.
      // daemon_start is idempotent when the port is already healthy.
      await daemonCommand('start');
      return true;
    }
    // A stale PID or wedged process must not block recovery. The native stop
    // command removes stale state and is safe to ignore when already stopped.
    if (/running/i.test(status)) {
      try { await daemonCommand('stop'); } catch { /* continue with restart */ }
    }
    await daemonCommand('start');
    // Starting the child is asynchronous. Wait for the HTTP listener before
    // allowing the UI queries to conclude that the daemon is offline.
    for (let attempt = 0; attempt < 20; attempt += 1) {
      if (await findServer()) return true;
      if (refusesCertificate) return false;
      await new Promise((resolve) => window.setTimeout(resolve, 250));
    }
    return false;
  } catch { return false; }
};
