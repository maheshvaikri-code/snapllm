// ============================================================================
// SnapLLM - Usage
// Requests and tokens per day, key and model
// ============================================================================

import { useMemo, useState } from 'react';
import { Link } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { clsx } from 'clsx';
import { Coins, Download, RefreshCw } from 'lucide-react';
import {
  Bar, BarChart, CartesianGrid, ResponsiveContainer, Tooltip, XAxis, YAxis,
} from 'recharts';
import { getUsage, getUsageCsv, handleApiError } from '../lib/api';
import {
  compactNumber, dailyUsage, dollars, groupUsage, shortDate, sumUsage, tokensOf,
  type UsageGroup, type UsageTotals,
} from '../lib/usage';
import { Alert, Button, Card, EmptyState, Select, Spinner } from '../components/ui';

const PERIODS = [
  { value: '1', label: 'Today' },
  { value: '7', label: 'Last 7 days' },
  { value: '30', label: 'Last 30 days' },
  { value: '90', label: 'Last 90 days' },
  { value: '365', label: 'Last 365 days' },
];

const percent = (part: number, whole: number): string =>
  whole > 0 ? `${Math.round((part / whole) * 100)}%` : '0%';

export default function Usage() {
  const [period, setPeriod] = useState('30');
  const [keyId, setKeyId] = useState('');
  const [downloadError, setDownloadError] = useState<string | null>(null);
  const days = Number(period);

  const { data, error, isLoading, isFetching, refetch } = useQuery({
    queryKey: ['usage', days],
    queryFn: () => getUsage(days),
    refetchInterval: 15000,
    placeholderData: (previous) => previous,
  });

  const allRows = useMemo(() => data?.rows ?? [], [data]);
  const keys = useMemo(() => groupUsage(allRows, 'key'), [allRows]);
  // A key without use in the chosen period is not in the list
  const selectedKey = keys.some((key) => key.id === keyId) ? keyId : '';
  const rows = useMemo(
    () => (selectedKey ? allRows.filter((row) => row.key_id === selectedKey) : allRows),
    [allRows, selectedKey]);
  const total = useMemo(() => sumUsage(rows), [rows]);
  const daily = useMemo(() => (data ? dailyUsage(rows, data.from, data.to) : []), [data, rows]);

  const download = async () => {
    setDownloadError(null);
    try {
      const url = URL.createObjectURL(await getUsageCsv(days, selectedKey || undefined));
      const link = document.createElement('a');
      link.href = url;
      link.download = `snapllm-usage-${data?.from}-to-${data?.to}.csv`;
      link.click();
      setTimeout(() => URL.revokeObjectURL(url), 1000);
    } catch (reason) {
      setDownloadError(handleApiError(reason));
    }
  };

  return (
    <div className="space-y-6">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Usage</h1>
        <p className="text-surface-500">
          What each key and model used. Prompts and replies are not stored.
        </p>
      </div>

      <div className="flex flex-wrap items-end gap-3">
        <div className="w-44">
          <Select label="Period" options={PERIODS} value={period} onChange={(e) => setPeriod(e.target.value)} />
        </div>
        <div className="w-56">
          <Select
            label="API key"
            options={[{ value: '', label: 'All keys' }, ...keys.map((key) => ({ value: key.id, label: key.name }))]}
            value={selectedKey}
            onChange={(e) => setKeyId(e.target.value)}
          />
        </div>
        <Button variant="secondary" onClick={() => void refetch()} disabled={isFetching}>
          <RefreshCw className="w-4 h-4" />
          Refresh
        </Button>
        <Button variant="secondary" onClick={() => void download()} disabled={rows.length === 0}>
          <Download className="w-4 h-4" />
          Download CSV
        </Button>
      </div>

      {(error || downloadError) && (
        <Alert variant="error">{downloadError ?? handleApiError(error)}</Alert>
      )}

      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {data && rows.length === 0 && (
        <Card>
          <EmptyState
            icon={<Coins className="w-8 h-8" />}
            title="No use in this period"
            description="Requests appear here as soon as a model answers them."
            action={<Link to="/keys" className="btn btn-secondary btn-md">Create an API key</Link>}
          />
        </Card>
      )}

      {data && rows.length > 0 && (
        <>
          <div className="grid grid-cols-2 lg:grid-cols-4 gap-4">
            <Stat label="Requests" value={total.requests} />
            <Stat label="Total tokens" value={tokensOf(total)} />
            <Stat
              label="Input tokens"
              value={total.input_tokens}
              note={`${percent(total.cached_tokens, total.input_tokens)} were still loaded`}
            />
            <Stat label="Output tokens" value={total.output_tokens} note={total.cost > 0 ? `${dollars(total.cost)} for cloud models` : undefined} />
          </div>

          {daily.length > 1 && <DailyChart daily={daily} />}

          <div className="grid grid-cols-1 2xl:grid-cols-2 gap-6">
            <Breakdown title="By API key" column="Key" groups={groupUsage(rows, 'key')} />
            <Breakdown title="By model" column="Model" groups={groupUsage(rows, 'model')} />
          </div>
          <p className="text-sm text-surface-500">
            Days follow the clock of the server. Generated images count as requests without tokens.
          </p>
        </>
      )}
    </div>
  );
}

function Stat({ label, value, note }: { label: string; value: number; note?: string }) {
  return (
    <Card className="p-4">
      <p className="text-sm text-surface-500">{label}</p>
      <p className="text-2xl font-semibold text-surface-900 dark:text-white" title={value.toLocaleString()}>
        {compactNumber(value)}
      </p>
      {note && <p className="text-xs text-surface-500 mt-1">{note}</p>}
    </Card>
  );
}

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

function DailyChart({ daily }: { daily: Day[] }) {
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

function UsageTable({ column, rows, share }: { column: string; rows: UsageGroup[]; share?: boolean }) {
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

function Breakdown({ title, column, groups }: { title: string; column: string; groups: UsageGroup[] }) {
  return (
    <Card className="usage-chart">
      <h2 className="text-lg font-semibold text-surface-900 dark:text-white mb-2">{title}</h2>
      <div tabIndex={0} role="region" aria-label="Usage table" className="overflow-x-auto">
        <UsageTable column={column} rows={groups} share={groups.length > 1} />
      </div>
    </Card>
  );
}
