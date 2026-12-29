// Limits of API keys and people, as text while somebody edits them

import type { KeyLimits } from './api';

export const LIMITS = [
  { field: 'requests_per_minute', label: 'Requests per minute', maximum: 100_000 },
  { field: 'tokens_per_day', label: 'Tokens per day', maximum: 1_000_000_000_000 },
  { field: 'tokens_per_month', label: 'Tokens per month', maximum: 1_000_000_000_000 },
] as const;

export type LimitField = (typeof LIMITS)[number]['field'];

export type LimitDraft = Record<LimitField | 'cost_per_month', string> & {
  onlySome: boolean;
  allowed: string[];
  allowCloud: boolean;
  tools: 'none' | 'some' | 'all';
  toolServers: string[];
};

export const NO_LIMITS: KeyLimits = {
  allowed_models: [], requests_per_minute: 0, tokens_per_day: 0, tokens_per_month: 0, allow_cloud: false, cost_per_month: 0,
  tool_servers: [],
};

const text = (value?: number) => (value ? String(value) : '');

export const draftOf = (limits?: KeyLimits | null): LimitDraft => ({
  onlySome: (limits?.allowed_models.length ?? 0) > 0,
  allowed: limits?.allowed_models ?? [],
  requests_per_minute: text(limits?.requests_per_minute),
  tokens_per_day: text(limits?.tokens_per_day),
  tokens_per_month: text(limits?.tokens_per_month),
  allowCloud: limits?.allow_cloud ?? false,
  cost_per_month: text(limits?.cost_per_month),
  tools: !limits?.tool_servers?.length ? 'none' : limits.tool_servers.includes('*') ? 'all' : 'some',
  toolServers: (limits?.tool_servers ?? []).filter((name) => name !== '*'),
});

export const limitsOf = (draft: LimitDraft): KeyLimits => ({
  allowed_models: draft.onlySome ? draft.allowed : [],
  requests_per_minute: Number(draft.requests_per_minute),
  tokens_per_day: Number(draft.tokens_per_day),
  tokens_per_month: Number(draft.tokens_per_month),
  allow_cloud: draft.allowCloud,
  cost_per_month: draft.allowCloud ? Number(draft.cost_per_month) : 0,
  tool_servers: draft.tools === 'all' ? ['*'] : draft.tools === 'some' ? draft.toolServers : [],
});

/** For lists of keys and teams. Empty if there are none */
export const toolsText = ({ tool_servers }: KeyLimits): string =>
  !tool_servers?.length ? '' : tool_servers.includes('*') ? ' · may use all tools' : ` · may use tools of ${tool_servers.join(', ')}`;

/** Empty means no limit */
export const limitError = (value: string, maximum: number): string | undefined => {
  if (value.trim() === '') return undefined;
  return /^\d+$/.test(value.trim()) && Number(value) <= maximum
    ? undefined : `Enter a whole number up to ${maximum.toLocaleString()}`;
};

export const budgetError = (value: string): string | undefined =>
  /^(\d{1,9}(\.\d{1,2})?)?$/.test(value.trim()) ? undefined : 'Enter an amount such as 20 or 7.50';

export const isValid = (draft: LimitDraft): boolean =>
  !(draft.allowCloud && budgetError(draft.cost_per_month)) && !(draft.onlySome && draft.allowed.length === 0) &&
  !(draft.tools === 'some' && draft.toolServers.length === 0) &&
  !LIMITS.some(({ field, maximum }) => limitError(draft[field], maximum));
