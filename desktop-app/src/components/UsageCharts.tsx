import { useState } from 'react';
import { clsx } from 'clsx';
import {
  Bar, BarChart, CartesianGrid, ResponsiveContainer, Tooltip, XAxis, YAxis,
} from 'recharts';
import {
  compactNumber, dollars, shortDate, tokensOf, type UsageGroup, type UsageTotals,
} from '../lib/usage';
import { Button, Card } from './ui';

// ----------------------------------------------------------------------------
// Tokens per day
// ----------------------------------------------------------------------------

const SERIES = [
  { key: 'input_tokens', label: 'Input', color: 'var(--series-input)', swatch: 'bg-[var(--series-input)]' },
  { key: 'output_tokens', label: 'Output', color: 'var(--series-output)', swatch: 'bg-[var(--series-output)]' },
] as const;

interface SegmentProps {
  x?: number;
  y?: number;
  width?: number;
  height?: number;
  fill?: string;
  payload?: UsageTotals;
  /** The upper segment leaves a gap to the one below it */
  upper: boolean;
}

function Segment({ x = 0, y = 0, width = 0, height = 0, fill, payload, upper }: SegmentProps) {
  const gap = upper && (payload?.input_tokens ?? 0) > 0 && height > 3 ? 2 : 0;
  const h = height - gap;
  if (h <= 0 || width <= 0) return null;
  const r = upper || !payload?.output_tokens ? Math.min(4, width / 2, h) : 0;
  return (
    <path
      fill={fill}
      d={`M${x},${y + h}V${y + r}Q${x},${y} ${x + r},${y}H${x + width - r}Q${x + width},${y} ${x + width},${y + r}V${y + h}Z`}
    />
  );
}

type Day = UsageTotals & { date: string };

function DayTooltip({ active, payload }: { active?: boolean; payload?: Array<{ payload: Day }> }) {
  const day = active ? payload?.[0]?.payload : undefined;
  if (!day) return null;
  return (
    <div className="card p-3 text-sm">
      <p className="text-surface-500 mb-1">{shortDate(day.date)}</p>
      {SERIES.map((series) => (
        <p key={series.key} className="flex items-center gap-2">
          <span className={clsx('w-3 h-0.5', series.swatch)} />
          <span className="font-semibold text-surface-900 dark:text-white">{day[series.key].toLocaleString()}</span>
          <span className="text-surface-500">{series.label.toLowerCase()}</span>
        </p>
      ))}
      <p className="text-surface-500 mt-1">{day.requests.toLocaleString()} requests</p>
    </div>
  );
}

export function DailyChart({ daily }: { daily: Day[] }) {
  const [asTable, setAsTable] = useState(false);
  return (
    <Card className="usage-chart">
      <div className="flex flex-wrap items-center justify-between gap-3 mb-4">
        <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Tokens per day</h2>
        <div className="flex items-center gap-4 text-sm text-surface-600 dark:text-surface-400">
          {!asTable && SERIES.map((series) => (
            <span key={series.key} className="flex items-center gap-1.5">
              <span className={clsx('w-3 h-3 rounded-sm', series.swatch)} />
              {series.label}
            </span>
          ))}
          <Button variant="ghost" size="sm" onClick={() => setAsTable(!asTable)}>
            {asTable ? 'Show chart' : 'Show table'}
          </Button>
        </div>
      </div>
      {asTable ? (
        <div tabIndex={0} role="region" aria-label="Usage table" className="max-h-72 overflow-auto">
          <UsageTable
            column="Day"
            rows={daily.filter((day) => day.requests > 0).reverse()
              .map((day) => ({ ...day, id: day.date, name: shortDate(day.date) }))}
          />
        </div>
      ) : (
        <div className="h-72" role="img" aria-label="Input and output tokens for each day; use Show table for the numbers">
          <ResponsiveContainer width="100%" height="100%">
            <BarChart data={daily} margin={{ top: 8, right: 8, bottom: 0, left: 0 }}>
              <CartesianGrid vertical={false} />
              <XAxis dataKey="date" tickFormatter={shortDate} tickLine={false} axisLine={false} minTickGap={24} fontSize={12} />
              <YAxis tickFormatter={compactNumber} tickLine={false} axisLine={false} width={52} fontSize={12} allowDecimals={false} />
              <Tooltip content={<DayTooltip />} cursor={{ fill: 'currentColor', opacity: 0.06 }} />
              {SERIES.map((series) => (
                <Bar
                  key={series.key}
                  dataKey={series.key}
                  stackId="tokens"
                  fill={series.color}
                  maxBarSize={24}
                  isAnimationActive={false}
                  shape={<Segment upper={series.key === 'output_tokens'} />}
                />
              ))}
            </BarChart>
          </ResponsiveContainer>
        </div>
      )}
    </Card>
  );
}

// ----------------------------------------------------------------------------
// Tables
// ----------------------------------------------------------------------------

export function UsageTable({ column, rows, share }: { column: string; rows: UsageGroup[]; share?: boolean }) {
  const hasCost = rows.some((row) => row.cost > 0);
  const largest = Math.max(1, ...rows.map(tokensOf));
  return (
    <table className="w-full text-sm">
      <thead>
        <tr className="text-left text-surface-500 border-b border-surface-200 dark:border-surface-800">
          <th className="py-2 pr-3 font-medium">{column}</th>
          <th className="py-2 px-3 font-medium text-right">Requests</th>
          <th className="py-2 px-3 font-medium text-right">Input</th>
          <th className="py-2 px-3 font-medium text-right">Output</th>
          <th className="py-2 pl-3 font-medium text-right">Total</th>
          {hasCost && <th className="py-2 pl-3 font-medium text-right">Cost</th>}
        </tr>
      </thead>
      <tbody>
        {rows.map((row) => (
          <tr key={row.id} className="border-b border-surface-100 dark:border-surface-800/60 last:border-0">
            <td className="py-2 pr-3 max-w-[14rem]">
              <p className="truncate text-surface-900 dark:text-surface-100" title={row.name}>{row.name}</p>
              {share && (
                <div className="mt-1 h-1.5" aria-hidden="true">
                  <div
                    className="h-full rounded-r bg-[var(--series-input)]"
                    style={{ width: `${(tokensOf(row) / largest) * 100}%` }}
                  />
                </div>
              )}
            </td>
            {[row.requests, row.input_tokens, row.output_tokens, tokensOf(row)].map((value, index) => (
              <td key={index} className="py-2 px-3 last:pr-0 text-right tabular-nums text-surface-700 dark:text-surface-300">
                {value.toLocaleString()}
              </td>
            ))}
            {hasCost && (
              <td className="py-2 pl-3 text-right tabular-nums text-surface-700 dark:text-surface-300">
                {dollars(row.cost)}
              </td>
            )}
          </tr>
        ))}
      </tbody>
    </table>
  );
}
