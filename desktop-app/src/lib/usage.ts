import type { UsageAmount, UsageRow } from './api';

export type UsageTotals = Pick<
  UsageAmount, 'requests' | 'input_tokens' | 'cached_tokens' | 'output_tokens' | 'cost'
>;

export interface UsageGroup extends UsageTotals {
  id: string;
  name: string;
}

const emptyTotals = (): UsageTotals => ({
  requests: 0, input_tokens: 0, cached_tokens: 0, output_tokens: 0, cost: 0,
});

const add = (total: UsageTotals, row: UsageTotals): void => {
  total.requests += row.requests;
  total.input_tokens += row.input_tokens;
  total.cached_tokens += row.cached_tokens;
  total.output_tokens += row.output_tokens;
  total.cost += row.cost ?? 0;
};

export const tokensOf = (usage: UsageTotals): number => usage.input_tokens + usage.output_tokens;

export const sumUsage = (rows: UsageRow[]): UsageTotals => {
  const total = emptyTotals();
  rows.forEach((row) => add(total, row));
  return total;
};

/** Totals per key, model or team, most tokens first. */
export const groupUsage = (rows: UsageRow[], by: 'key' | 'model' | 'team'): UsageGroup[] => {
  const of = {
    key: (row: UsageRow) => [row.key_id, row.key_name],
    model: (row: UsageRow) => [row.model, row.model],
    team: (row: UsageRow) => [row.team_id ?? '', row.team_name ?? 'No team'],
  }[by];
  const groups = new Map<string, UsageGroup>();
  for (const row of rows) {
    const [id, name] = of(row);
    let group = groups.get(id);
    if (!group) {
      group = { id, name, ...emptyTotals() };
      groups.set(id, group);
    }
    add(group, row);
  }
  return [...groups.values()].sort(
    (a, b) => tokensOf(b) - tokensOf(a) || b.requests - a.requests || a.name.localeCompare(b.name));
};

/** One entry per day, including days without use. Dates are the server's. */
export const dailyUsage = (
  rows: UsageRow[], from: string, to: string,
): Array<UsageTotals & { date: string }> => {
  const days = new Map<string, UsageTotals>();
  const last = Date.parse(`${to}T00:00:00Z`);
  for (let day = Date.parse(`${from}T00:00:00Z`); day <= last; day += 86_400_000) {
    days.set(new Date(day).toISOString().slice(0, 10), emptyTotals());
  }
  for (const row of rows) {
    const day = days.get(row.date);
    if (day) add(day, row);
  }
  return [...days].map(([date, totals]) => ({ date, ...totals }));
};

/** 1,284 / 12.9K / 4.2M */
export const compactNumber = (value: number): string =>
  value < 10_000
    ? value.toLocaleString('en-US')
    : new Intl.NumberFormat('en-US', { notation: 'compact', maximumFractionDigits: 1 }).format(value);

/** $0 / <$0.01 / $1.25 / $1,250 */
export const dollars = (value: number): string => {
  if (value > 0 && value < 0.01) return '<$0.01';
  return `$${value.toLocaleString('en-US', { minimumFractionDigits: Number.isInteger(value) ? 0 : 2, maximumFractionDigits: 2 })}`;
};

export const shortDate = (date: string): string =>
  new Date(`${date}T00:00:00Z`).toLocaleDateString(undefined, {
    month: 'short', day: 'numeric', timeZone: 'UTC',
  });

/** US dollars per million tokens, chosen by the user to compare with. */
export interface ComparisonPrice {
  input: number;
  output: number;
}

export interface TokenEconomics {
  total: UsageTotals;
  /** Models of cloud providers: everything that has cost money */
  cloud: UsageTotals;
  /** Your own models, on this computer or on your servers */
  own: UsageTotals;
  /** Cloud costs for a million tokens, or null without any */
  costPerMillion: number | null;
  /** Cloud costs in 30 days at the pace so far, or null after less than 3 days */
  costIn30Days: number | null;
}

/** What tokens cost, and which of them cost nothing. The rows are those of the days up to `to`. */
export const tokenEconomics = (rows: UsageRow[], to: string): TokenEconomics => {
  const cloud = sumUsage(rows.filter((row) => row.cost > 0));
  const own = sumUsage(rows.filter((row) => !(row.cost > 0)));
  const first = rows.reduce((day, row) => (row.date < day ? row.date : day), to);
  const days = Math.round((Date.parse(`${to}T00:00:00Z`) - Date.parse(`${first}T00:00:00Z`)) / 86_400_000) + 1;
  return {
    total: sumUsage(rows), cloud, own,
    costPerMillion: tokensOf(cloud) > 0 ? (cloud.cost / tokensOf(cloud)) * 1e6 : null,
    costIn30Days: cloud.cost > 0 && days >= 3 ? (cloud.cost / days) * 30 : null,
  };
};

/** What these tokens would have cost. Tokens that were still loaded are left out, because providers charge little for them. */
export const costAt = (usage: UsageTotals, price: ComparisonPrice): number =>
  ((usage.input_tokens - usage.cached_tokens) * price.input + usage.output_tokens * price.output) / 1e6;

export const percent = (part: number, whole: number): string => {
  if (whole <= 0 || part <= 0) return '0%';
  const share = (part / whole) * 100;
  return share < 1 ? '<1%' : share > 99 && part < whole ? '99%' : `${Math.round(share)}%`;
};
