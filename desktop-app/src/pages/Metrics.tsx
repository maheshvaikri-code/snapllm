// ============================================================================
// SnapLLM - Metrics
// What the server is doing now and since it started
// ============================================================================

import { Link } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { Download } from 'lucide-react';
import GpuCard from '../components/GpuCard';
import ModelTable from '../components/ModelTable';
import Stat from '../components/Stat';
import TracesCard from '../components/TracesCard';
import { useModels } from '../hooks/useApi';
import { getServerMetrics, handleApiError } from '../lib/api';
import { duration } from '../lib/format';
import { useMe } from '../lib/roles';
import { Alert, Button, Card, EmptyState, Spinner } from '../components/ui';

const share = (part: number, whole: number): string => {
  const percent = whole > 0 ? (part / whole) * 100 : 0;
  return percent > 0 && percent < 0.1 ? 'Less than 0.1% of all' : `${Number(percent.toFixed(1))}% of all`;
};

/** Names can start with characters that spreadsheets take for a formula */
const csvText = (value: string): string => `"${(/^[=+\-@\t\r]/.test(value) ? `'${value}` : value).replace(/"/g, '""')}"`;

export default function Metrics() {
  const { data, error, isLoading } = useQuery({
    queryKey: ['server-metrics'], queryFn: getServerMetrics, refetchInterval: 5000, retry: false,
  });
  const { data: models } = useModels();
  const role = useMe()?.role;

  const download = () => {
    const rows = (data?.models ?? []).map((model) => [
      csvText(model.model_name), model.requests, model.tokens_generated, model.avg_latency_ms.toFixed(1), model.tokens_per_second.toFixed(1),
    ].join(','));
    const url = URL.createObjectURL(new Blob(
      [['model,requests,tokens_written,average_time_ms,average_tokens_per_second', ...rows].join('\n')],
      { type: 'text/csv;charset=utf-8' }));
    const link = document.createElement('a');
    link.href = url;
    link.download = `snapllm-metrics-${new Date().toISOString().slice(0, 10)}.csv`;
    link.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  };

  const gate = data?.scheduler;

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-start justify-between gap-3">
        <div>
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Metrics</h1>
          <p className="text-surface-500">
            Counted since the server started{data ? ` ${duration(data.uptime_seconds)} ago` : ''}; updates every 5 seconds.
            For days and keys, see <Link to="/usage" className="text-brand-600 dark:text-brand-400 underline">Usage</Link>.
          </p>
        </div>
        <Button variant="secondary" onClick={download} disabled={!data?.models.length}>
          <Download className="w-4 h-4" /> Download CSV
        </Button>
      </div>

      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {data && gate && (
        <>
          <div className="grid grid-cols-2 lg:grid-cols-4 gap-4">
            <Stat label="Requests" value={data.total_requests} />
            <Stat label="Tokens written" value={data.total_tokens_generated} />
            <Stat label="Failed requests" value={data.total_errors} note={share(data.total_errors, data.total_requests)} />
            <Stat
              label="Running now"
              value={`${gate.active_inferences} of ${gate.max_active_inferences}`}
              note={gate.waiting_inferences > 0
                ? `${gate.waiting_inferences} waiting for a free place`
                : 'Nobody has to wait'}
            />
          </div>

          {models && models.models.length > 0
            ? <ModelTable models={models.models} metrics={data.models} detailed />
            : (
              <Card>
                <EmptyState
                  title="No model is loaded"
                  description="Load a model to see how fast it answers."
                  action={<Link to="/models" className="btn btn-secondary btn-md">Open models</Link>}
                />
              </Card>
            )}

          {data.gpu && <GpuCard gpu={data.gpu} models={models?.models ?? []} />}

          <p className="text-sm text-surface-500">
            Average speed includes the time to read the question, so it is lower than the speed shown in a chat.
            Models on other servers are counted under Usage. To watch SnapLLM with Prometheus or Grafana, use
            {' '}<code>/metrics</code> on this server.
          </p>
        </>
      )}

      {role === 'admin' && <TracesCard />}
    </div>
  );
}
