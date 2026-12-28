// ============================================================================
// SnapLLM - Usage
// Requests and tokens per day, key and model
// ============================================================================

import { useMemo, useState } from 'react';
import { Link } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { Coins, Download, RefreshCw } from 'lucide-react';
import { getUsage, getUsageCsv, handleApiError } from '../lib/api';
import {
  dailyUsage, dollars, groupUsage, sumUsage, tokensOf, type UsageGroup,
} from '../lib/usage';
import Stat from '../components/Stat';
import { DailyChart, UsageTable } from '../components/UsageCharts';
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
  const [teamId, setTeamId] = useState('');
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
  const teams = useMemo(() => groupUsage(allRows, 'team').filter(({ id }) => id), [allRows]);
  const selectedTeam = teams.some((team) => team.id === teamId) ? teamId : '';
  const rows = useMemo(
    () => allRows.filter((row) => (!selectedKey || row.key_id === selectedKey) && (!selectedTeam || row.team_id === selectedTeam)),
    [allRows, selectedKey, selectedTeam]);
  const total = useMemo(() => sumUsage(rows), [rows]);
  const daily = useMemo(() => (data ? dailyUsage(rows, data.from, data.to) : []), [data, rows]);

  const download = async () => {
    setDownloadError(null);
    try {
      const url = URL.createObjectURL(await getUsageCsv(days, selectedKey || undefined, selectedTeam || undefined));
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
          What each key, team and model used. Prompts and replies are not stored.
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
        {teams.length > 0 && (
          <div className="w-56">
            <Select
              label="Team"
              options={[{ value: '', label: 'All teams' }, ...teams.map((team) => ({ value: team.id, label: team.name }))]}
              value={selectedTeam}
              onChange={(e) => setTeamId(e.target.value)}
            />
          </div>
        )}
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
            {teams.length > 0 && <Breakdown title="By team" column="Team" groups={groupUsage(rows, 'team')} />}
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
