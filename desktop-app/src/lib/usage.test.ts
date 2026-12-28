import { describe, expect, it } from 'vitest';
import type { UsageRow } from './api';
import { compactNumber, dailyUsage, groupUsage, sumUsage, tokensOf } from './usage';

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

  it('shortens large numbers', () => {
    expect([0, 1284, 12_900, 4_200_000].map(compactNumber)).toEqual(['0', '1,284', '12.9K', '4.2M']);
  });
});
