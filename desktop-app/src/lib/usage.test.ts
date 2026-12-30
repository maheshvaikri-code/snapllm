import { describe, expect, it } from 'vitest';
import type { UsageRow } from './api';
import { compactNumber, costAt, dailyUsage, exactDollars, groupUsage, percent, sumUsage, tokenEconomics, tokensOf } from './usage';

const row = (date: string, key: string, model: string, input: number, output: number): UsageRow => ({
  date, key_id: key, key_name: key.toUpperCase(), model, requests: 1,
  input_tokens: input, cached_tokens: 0, output_tokens: output, total_tokens: input + output, latency_ms: 1, cost: 0,
  team_id: key === 'a' ? 'team_1' : null, team_name: key === 'a' ? 'Support' : null,
});
const rows = [
  row('2026-02-27', 'a', 'small', 10, 5),
  row('2026-03-01', 'a', 'large', 1, 1),
  row('2026-03-01', 'b', 'small', 100, 50),
];

describe('usage totals', () => {
  it('adds up rows', () => {
    expect(sumUsage(rows)).toMatchObject({ requests: 3, input_tokens: 111, output_tokens: 56 });
    expect(tokensOf(sumUsage([]))).toBe(0);
  });

  it('groups by key, team or model, most tokens first', () => {
    expect(groupUsage(rows, 'key').map((g) => [g.name, tokensOf(g)])).toEqual([['B', 150], ['A', 17]]);
    expect(groupUsage(rows, 'team').map((g) => [g.id, g.name])).toEqual([['', 'No team'], ['team_1', 'Support']]);
    expect(groupUsage(rows, 'model').map((g) => g.id)).toEqual(['small', 'large']);
  });

  it('includes days without use, also across the end of a month', () => {
    const days = dailyUsage(rows, '2026-02-27', '2026-03-02');
    expect(days.map((d) => d.date)).toEqual(['2026-02-27', '2026-02-28', '2026-03-01', '2026-03-02']);
    expect(days.map(tokensOf)).toEqual([15, 0, 152, 0]);
  });

  it('tells what tokens cost, and what your own models would have', () => {
    const paid = { ...row('2026-03-01', 'a', 'cloud/big', 900_000, 100_000), cost: 4 };
    const own = { ...row('2026-03-02', 'a', 'small', 2_000_000, 500_000), cached_tokens: 1_000_000 };
    const result = tokenEconomics([paid, own], '2026-03-04');
    expect(result).toMatchObject({ costPerMillion: 4, costIn30Days: 40, cloud: { cost: 4 }, own: { requests: 1 } });
    expect(costAt(result.own, { input: 2, output: 10 })).toBe(7);
    // Too early for a forecast, and nothing paid
    expect(tokenEconomics([paid], '2026-03-02').costIn30Days).toBeNull();
    expect(tokenEconomics([own], '2026-03-30')).toMatchObject({ costPerMillion: null, costIn30Days: null });
  });

  it('forecasts from the last full days, not from today or from use without costs', () => {
    const paid = (date: string, cost: number) => ({ ...row(date, 'a', 'cloud/big', 10, 10), cost });
    const old = row('2026-03-01', 'a', 'small', 10, 10);
    const lately = [paid('2026-03-26', 10), paid('2026-03-27', 10), paid('2026-03-28', 10), paid('2026-03-29', 10)];
    expect(tokenEconomics([old, ...lately, paid('2026-03-30', 1)], '2026-03-30').costIn30Days).toBe(300);
    // What was expensive weeks ago does not count
    expect(tokenEconomics([paid('2026-03-02', 500), paid('2026-03-28', 7)], '2026-03-30').costIn30Days).toBe(30);
  });

  it('knows free cloud models, removed providers and models that only read', () => {
    const free = row('2026-03-01', 'a', 'cloud/free', 100, 10);
    const removed = [{ ...row('2026-03-01', 'a', 'gone/big', 100, 10), cost: 1 }, row('2026-03-02', 'a', 'gone/big', 100, 10)];
    const result = tokenEconomics([free, ...removed, row('2026-03-02', 'a', 'small', 50, 5), row('2026-03-02', 'a', 'search', 900, 0)], '2026-03-03', ['cloud']);
    expect(result).toMatchObject({ cloud: { requests: 3 }, own: { requests: 2 }, ownChats: { requests: 1, input_tokens: 50 } });
    expect(tokenEconomics([free], '2026-03-03', ['cloud']).costPerMillion).toBeNull();
  });

  it('shows prices as they were entered', () => {
    expect([0, 2, 0.5, 0.075, 0.0000001].map(exactDollars)).toEqual(['$0', '$2', '$0.50', '$0.075', '$0.0000001']);
  });

  it('rounds shares without hiding small or missing parts', () => {
    expect([percent(1, 0), percent(0, 5), percent(1, 1000), percent(1, 3), percent(999, 1000), percent(5, 5)])
      .toEqual(['0%', '0%', '<1%', '33%', '99%', '100%']);
  });

  it('shortens large numbers', () => {
    expect([0, 1284, 12_900, 4_200_000].map(compactNumber)).toEqual(['0', '1,284', '12.9K', '4.2M']);
  });
});
