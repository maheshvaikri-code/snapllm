// What people see depends on the role of their key. The server decides what they may do.

import { useQuery } from '@tanstack/react-query';
import { getMe, type Role } from './api';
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
  '/images': ['user', 'operator'],
  '/vision': ['user', 'operator'],
  '/compare': ['user', 'operator'],
  '/playground': ['user', 'operator'],
  '/batch': ['user', 'operator'],
  '/models': ['operator'],
  '/switch': ['operator'],
  '/routes': ['viewer', 'operator'],
  '/servers': ['viewer', 'operator'],
  '/metrics': ['viewer', 'operator'],
  '/audit': ['viewer', 'operator'],
  '/contexts': [],
  '/keys': [],
};

/** Everything is shown until the role is known. */
export const canOpen = (role: Role | undefined, path: string): boolean =>
  role === undefined || role === 'admin' || !(path in PAGES) || PAGES[path].includes(role);

export const useMe = () => {
  const isConnected = useMetricsStore((state) => state.isConnected);
  const { data } = useQuery({
    queryKey: ['me'], queryFn: getMe, enabled: isConnected, retry: false, refetchInterval: 60000,
  });
  return data;
};
