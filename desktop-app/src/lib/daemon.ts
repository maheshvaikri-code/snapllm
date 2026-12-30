import { useSyncExternalStore } from 'react';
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

/** Why a server that runs on this computer cannot be used */
type Trouble =
  | 'starting'            // It loads its models before it listens
  | 'silent'              // It listens, but does not answer in time
  | 'refused'             // The app refuses its certificate, or it refuses the app
  | null;

let trouble: Trouble = null;
const listeners = new Set<() => void>();
const setTrouble = (now: Trouble) => {
  trouble = now;
  listeners.forEach((listener) => listener());
};
export const getServerTrouble = (): Trouble => trouble;
export const useServerTrouble = (): Trouble => useSyncExternalStore((listener) => {
  listeners.add(listener);
  return () => { listeners.delete(listener); };
}, getServerTrouble);

/** Uses http:// or https://, whichever the server on this computer speaks. True if it answers. */
export const findServer = async (): Promise<boolean> => {
  if (!isTauriAvailable()) return false;
  try {
    const protocol = await invoke<Protocol>('daemon_protocol');
    if (protocol === 'none') {
      setTrouble(/running/i.test(await daemonCommand('status')) ? 'starting' : null);
      return false;
    }
    if (protocol === 'unknown') {
      setTrouble('silent');
      return false;
    }
    const address = localAddress(protocol);
    setServerAddress(address);
    const answers = await answersAt(address);
    setTrouble(answers ? null : protocol === 'https' ? 'refused' : 'silent');
    return answers;
  } catch {               // Without the command line program
    setTrouble(null);
    return false;
  }
};

/** After a start, which is over before the server listens */
export const waitForServer = async (): Promise<boolean> => {
  for (let attempt = 0; attempt < 20; attempt += 1) {
    if (await findServer()) return true;
    if (trouble === 'silent' || trouble === 'refused') return false;
    await new Promise((resolve) => window.setTimeout(resolve, 250));
  }
  return false;
};

/**
 * Starts a server if none runs. Never stops one: it may be loading models, be busy, or have
 * a certificate, and this app would replace it by one without.
 */
export const ensureDaemonRunning = async (): Promise<boolean> => {
  if (!isTauriAvailable()) return false;
  const answers = await findServer();
  if (trouble) return false;
  try {
    // For a server that runs, this only makes sure that it is started again after a crash
    await daemonCommand('start');
  } catch { return answers; }
  return answers || waitForServer();
};
