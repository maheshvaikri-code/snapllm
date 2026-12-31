// What people see depends on the role of their key. The server decides what they may do.

import { useQuery } from '@tanstack/react-query';
import type { AxiosError } from 'axios';
import { canSignIn, getMe, getSignOnName, type Me, type Role } from './api';
import { noticePerson } from './browserData';
import { useMetricsStore } from '../store';

export const ROLES: Array<{ value: Role; title: string; text: string }> = [
  { value: 'user', title: 'User', text: 'Uses models and sees its own usage. Right for apps.' },
  { value: 'viewer', title: 'Viewer', text: 'Sees usage, metrics and the audit log, but uses no models. Right for monitoring.' },
  { value: 'operator', title: 'Operator', text: 'Like user and viewer. Also loads models and changes routes.' },
  { value: 'admin', title: 'Admin', text: 'Everything, including settings and API keys. Has no limits.' },
];

export const roleTitle = (role: Role): string => ROLES.find(({ value }) => value === role)?.title ?? role;

/** Pages that not everybody can use. The others are for all. */
const PAGES: Record<string, Role[]> = {
  '/': ['viewer', 'operator'],
  '/chat': ['user', 'operator'],
  '/documents': ['user', 'operator'],
  '/images': ['user', 'operator'],
  '/vision': ['user', 'operator'],
  '/speech': ['user', 'operator'],
  '/compare': ['user', 'operator'],
  '/playground': ['user', 'operator'],
  '/batch': ['user', 'operator'],
  '/models': ['operator'],
  '/switch': ['operator'],
  '/routes': ['viewer', 'operator'],
  '/servers': ['viewer', 'operator'],
  '/tools': [],
  '/metrics': ['viewer', 'operator'],
  '/audit': ['viewer', 'operator'],
  '/contexts': [],
  '/keys': [],
  '/my-keys': ['user', 'operator'],
  '/teams': [],
  '/alerts': [],
  '/guardrails': [],
  '/sign-on': [],
};

/** Everything is shown until the role is known. */
export const canOpen = (role: Role | undefined, path: string): boolean =>
  role === undefined || role === 'admin' || !(path in PAGES) || PAGES[path].includes(role);

const askWho = async (): Promise<Me> => {
  const me = await getMe();
  if (noticePerson(me.id)) window.location.reload();
  return me;
};

const useIdentity = () => {
  const isConnected = useMetricsStore((state) => state.isConnected);
  const { data, error } = useQuery({
    queryKey: ['me'], queryFn: askWho, enabled: isConnected, retry: false, refetchInterval: 60000,
  });
  // After a session has ended, the last answer is still there
  const unknown = (error as AxiosError | null)?.response?.status === 401;
  return { me: unknown ? undefined : data, unknown };
};

export const useMe = (): Me | undefined => useIdentity().me;

/** The name of the login provider while somebody has to sign in */
export const useSignInNeeded = (): string | undefined => {
  const { unknown } = useIdentity();
  const { data } = useQuery({
    queryKey: ['signOnName'], queryFn: getSignOnName, enabled: unknown && canSignIn(), retry: false,
  });
  return unknown ? data ?? undefined : undefined;
};
