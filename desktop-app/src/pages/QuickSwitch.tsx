// ============================================================================
// SnapLLM - Quick Switch
// Choose which loaded model answers by default
// ============================================================================

import { useState } from 'react';
import { Link } from 'react-router-dom';
import { ArrowRight, CheckCircle2 } from 'lucide-react';
import { clsx } from 'clsx';
import { useActivateModel } from '../hooks/useActivateModel';
import { useModels } from '../hooks/useApi';
import { handleApiError } from '../lib/api';
import { milliseconds, modelPlace, speed } from '../lib/format';
import { localTextModels } from '../lib/modelRouting';
import { Alert, Card, EmptyState } from '../components/ui';

interface Switch { from: string; to: string; ms: number; at: Date }

export default function QuickSwitch() {
  const { data } = useModels();
  const activate = useActivateModel();
  const [history, setHistory] = useState<Switch[]>([]);
  const [switchingTo, setSwitchingTo] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  // Image and vision models are chosen on their own pages
  const models = localTextModels(data?.models);
  const active = data?.current_model;

  const choose = async (id: string) => {
    if (id === active || switchingTo) return;
    setSwitchingTo(id);
    setError(null);
    try {
      const ms = await activate({ id, type: 'llm' });
      if (ms !== null) setHistory((all) => [{ from: active ?? '', to: id, ms, at: new Date() }, ...all].slice(0, 10));
    } catch (reason) {
      setError(handleApiError(reason));
    } finally {
      setSwitchingTo(null);
    }
  };

  return (
    <div className="space-y-6">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Quick Switch</h1>
        <p className="text-surface-500 max-w-3xl">
          Choose the model that answers when a request names none. All models here are already loaded, so changing
          takes no reload. SnapLLM calls this vPID.
        </p>
      </div>

      {error && <Alert variant="error">Could not switch: {error}</Alert>}

      {data && models.length === 0 && (
        <Card>
          <EmptyState
            title="No text model is loaded"
            description="Load two or more models to switch between them."
            action={<Link to="/models" className="btn btn-secondary btn-md">Open models</Link>}
          />
        </Card>
      )}

      <ul className="space-y-3">
        {models.map((model) => {
          const isActive = model.id === active;
          const lastSpeed = speed(model.throughput_toks);
          return (
            <li key={model.id}>
              <button
                onClick={() => void choose(model.id)}
                aria-pressed={isActive}
                disabled={switchingTo !== null}
                className={clsx(
                  'w-full flex items-center gap-4 p-4 rounded-xl border-2 text-left transition-colors',
                  isActive
                    ? 'border-brand-500 bg-brand-50 dark:bg-brand-900/20'
                    : 'border-surface-200 dark:border-surface-700 bg-white dark:bg-surface-900 hover:border-brand-300 dark:hover:border-brand-700',
                )}
              >
                <span className="flex-1 min-w-0">
                  <span className="block truncate font-semibold text-surface-900 dark:text-white">{model.name}</span>
                  <span className="block text-sm text-surface-600 dark:text-surface-300">
                    {modelPlace(model)}{lastSpeed && ` · ${lastSpeed} in the last answer`}
                  </span>
                </span>
                {isActive ? (
                  <span className="flex items-center gap-2 text-sm font-medium text-success-700 dark:text-success-300">
                    <CheckCircle2 className="w-5 h-5" /> Active
                  </span>
                ) : (
                  <span className="flex items-center gap-2 text-sm font-medium text-brand-700 dark:text-brand-300">
                    {switchingTo === model.id ? 'Switching...' : 'Switch'} <ArrowRight className="w-4 h-4" />
                  </span>
                )}
              </button>
            </li>
          );
        })}
      </ul>

      {models.length === 1 && (
        <p className="text-sm text-surface-500">
          Load a second model on the <Link to="/models" className="text-brand-600 dark:text-brand-400 underline">Models page</Link> to switch between them.
        </p>
      )}

      {history.length > 0 && (
        <Card className="p-6">
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white mb-2">Switches since you opened this page</h2>
          <ul className="text-sm divide-y divide-surface-200 dark:divide-surface-800">
            {history.map((entry) => (
              <li key={entry.at.getTime()} className="py-2 flex flex-wrap items-center gap-2 text-surface-700 dark:text-surface-300">
                {entry.from && <>{entry.from} <ArrowRight className="w-3 h-3" aria-label="to" /></>} {entry.to}
                <span className="ml-auto tabular-nums">{milliseconds(entry.ms)} at {entry.at.toLocaleTimeString()}</span>
              </li>
            ))}
          </ul>
        </Card>
      )}
    </div>
  );
}
