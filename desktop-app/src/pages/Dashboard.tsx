// ============================================================================
// SnapLLM - Dashboard
// Is the server running, which models are ready, what have they done
// ============================================================================

import { useState } from 'react';
import { Link } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { AlertCircle, Boxes, MessageSquare, RefreshCw } from 'lucide-react';
import FirstModel from '../components/FirstModel';
import ModelTable from '../components/ModelTable';
import Stat from '../components/Stat';
import TokenEconomics from '../components/TokenEconomics';
import { DailyChart } from '../components/UsageCharts';
import { useContextStats, useHealth, useModels } from '../hooks/useApi';
import { getApiBaseUrl, getServerMetrics, getUsage, isTauriAvailable } from '../lib/api';
import { ensureDaemonRunning, startCommand, useServerTrouble } from '../lib/daemon';
import { duration, megabytes } from '../lib/format';
import { canOpen, useMe } from '../lib/roles';
import { dailyUsage } from '../lib/usage';
import { Button, Card } from '../components/ui';

export default function Dashboard() {
  const role = useMe()?.role;
  const { data: health, isError: isOffline, refetch } = useHealth();
  const trouble = useServerTrouble();
  const isConnected = !isOffline && health?.status === 'ok';
  const { data: models } = useModels();
  const { data: metrics } = useQuery({
    queryKey: ['server-metrics'], queryFn: getServerMetrics, enabled: isConnected, refetchInterval: 5000, retry: false,
  });
  const { data: usage } = useQuery({
    queryKey: ['usage', 7], queryFn: () => getUsage(7), enabled: isConnected, refetchInterval: 15000, retry: false,
  });
  const { data: contexts } = useContextStats();
  const [starting, setStarting] = useState(false);

  const loaded = models?.models ?? [];
  const daily = usage ? dailyUsage(usage.rows, usage.from, usage.to) : [];
  const chats = contexts?.chat_sessions.length ?? 0;

  const retry = async () => {
    setStarting(true);
    try {
      await ensureDaemonRunning();
      await refetch();
    } finally {
      setStarting(false);
    }
  };

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-start justify-between gap-3">
        <div>
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Dashboard</h1>
          <p className="text-surface-500">
            {isConnected
              ? `SnapLLM ${health.version} is running.${metrics ? ` Started ${duration(metrics.uptime_seconds)} ago.` : ''}`
              : isOffline && trouble ? 'SnapLLM is running, but not connected.'
                : isOffline ? 'SnapLLM is not running.' : 'Connecting...'}
          </p>
        </div>
        <div className="flex flex-wrap gap-3">
          {canOpen(role, '/models') && (
            <Link to="/models" className="btn btn-secondary btn-md"><Boxes className="w-4 h-4" /> Manage models</Link>
          )}
          {canOpen(role, '/chat') && loaded.length > 0 && (
            <Link to="/chat" className="btn btn-primary btn-md"><MessageSquare className="w-4 h-4" /> Start a chat</Link>
          )}
        </div>
      </div>

      {isOffline && (
        <div className="rounded-xl bg-error-50 dark:bg-error-900/20 border border-error-200 dark:border-error-800 p-4 flex flex-wrap items-start gap-3">
          <AlertCircle className="w-5 h-5 text-error-500 shrink-0 mt-0.5" />
          <div className="flex-1 min-w-0">
            <h2 className="font-medium text-error-800 dark:text-error-200">
              {trouble === 'starting' ? 'SnapLLM is starting'
                : trouble === 'silent' ? 'SnapLLM does not answer'
                  : trouble === 'refused' ? 'This app cannot connect to SnapLLM' : 'SnapLLM daemon is offline'}
            </h2>
            <p className="text-sm text-error-700 dark:text-error-300 mt-1">
              {trouble === 'starting' ? 'It loads its models first. This page connects when it is ready.'
                : trouble === 'silent' ? 'A server runs on this computer, but it does not answer in time. It may be busy, and this page connects '
                  + 'when it answers. If it stays like this, stop it and start it again in Settings.'
                : trouble === 'refused' ? `A server runs at ${getApiBaseUrl()}, but this app gets no answer. This computer must trust the certificate, and it needs `
                  + 'the name localhost. mkcert makes one like that. A server that other computers can use must also allow this app:'
                : `Nothing answers at ${getApiBaseUrl()}. ${isTauriAvailable()
                  ? 'SnapLLM Desktop starts the server if its command line program is installed.'
                  : 'A browser cannot start programs. Start the server in a terminal and try again:'}`}
            </p>
            {trouble !== 'starting' && trouble !== 'silent' && (
              <code className="block mt-2 text-xs bg-error-100 dark:bg-error-900/50 p-2 rounded-lg text-error-700 dark:text-error-300 overflow-x-auto">
                {trouble === 'refused' ? `--cors-origin ${window.location.origin}` : startCommand()}
              </code>
            )}
          </div>
          <Button variant="secondary" size="sm" onClick={() => void retry()} disabled={starting}>
            <RefreshCw className="w-4 h-4" /> {starting ? 'Checking...' : 'Try again'}
          </Button>
        </div>
      )}

      {isConnected && models?.models.length === 0 && <FirstModel />}

      {isConnected && metrics && loaded.length > 0 && (
        <div className="grid grid-cols-2 lg:grid-cols-4 gap-4">
          <Stat label="Models ready" value={loaded.length} />
          <Stat label="Requests" value={metrics.total_requests} note="Since the server started" />
          <Stat label="Tokens written" value={metrics.total_tokens_generated} note="Since the server started" />
          <Stat
            label="Failed requests"
            value={metrics.total_errors}
            note={metrics.total_errors > 0 ? 'Because of an error on the server' : 'No problems so far'}
          />
        </div>
      )}

      {isConnected && loaded.length > 0 && <ModelTable models={loaded} metrics={metrics?.models} />}

      {isConnected && daily.some((day) => day.requests > 0) && (
        <div className="space-y-2">
          <DailyChart daily={daily} />
          <p className="text-sm text-surface-500">
            The last 7 days. <Link to="/usage" className="text-brand-600 dark:text-brand-400 underline">See usage by key and model</Link>
          </p>
        </div>
      )}

      {isConnected && <TokenEconomics />}

      {isConnected && contexts && (contexts.total_contexts > 0 || chats > 0) && (
        <Card className="p-6">
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Kept ready for the next question</h2>
          <p className="text-surface-600 dark:text-surface-400 mt-1">
            {contexts.total_contexts} saved {contexts.total_contexts === 1 ? 'document' : 'documents'} ({megabytes(contexts.total_size_mb)})
            {' '}and {chats} recent {chats === 1 ? 'chat' : 'chats'}. Models do not have to read them again.
          </p>
          {canOpen(role, '/contexts') && (
            <Link to="/contexts" className="inline-block mt-2 text-sm text-brand-600 dark:text-brand-400 underline">Open contexts</Link>
          )}
        </Card>
      )}
    </div>
  );
}
