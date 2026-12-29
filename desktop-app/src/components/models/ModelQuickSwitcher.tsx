// Choose which loaded model answers when a request names none

import { useEffect, useState } from 'react';
import type { KeyboardEvent } from 'react';
import { Link } from 'react-router-dom';
import { clsx } from 'clsx';
import { CheckCircle2, X } from 'lucide-react';
import { useActivateModel } from '../../hooks/useActivateModel';
import { useModels } from '../../hooks/useApi';
import { useDialogFocus } from '../../hooks/useDialogFocus';
import { handleApiError } from '../../lib/api';
import type { ModelInfo } from '../../lib/api';
import { modelPlace, speed } from '../../lib/format';
import { Alert, IconButton, SearchInput } from '../ui';

const OPENS: Record<string, string> = { diffusion: 'Opens Images', vision: 'Opens Vision', transcription: 'Opens Speech', speech: 'Opens Speech' };

export function ModelQuickSwitcher({ isOpen, onClose }: { isOpen: boolean; onClose: () => void }) {
  const { data } = useModels();
  const activate = useActivateModel();
  const dialogRef = useDialogFocus<HTMLDivElement>(isOpen);
  const [search, setSearch] = useState('');
  const [switchingTo, setSwitchingTo] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  useEffect(() => {
    if (!isOpen) return;
    setSearch('');
    setError(null);
    const close = (event: globalThis.KeyboardEvent) => { if (event.key === 'Escape') onClose(); };
    document.addEventListener('keydown', close);
    return () => document.removeEventListener('keydown', close);
  }, [isOpen, onClose]);

  if (!isOpen) return null;

  // Models on other servers are chosen in a chat or by a route, and those for embeddings by a program
  const models = (data?.models ?? []).filter((model) => model.status === 'loaded' && !model.server
    && model.type !== 'embedding' && model.type !== 'ranking');
  const shown = models.filter((model) => model.name.toLowerCase().includes(search.trim().toLowerCase()));

  const choose = async (model: ModelInfo) => {
    if (switchingTo) return;
    if (model.id === data?.current_model) return onClose();
    setSwitchingTo(model.id);
    setError(null);
    try {
      await activate({ id: model.id, type: model.type ?? 'llm' });
      onClose();
    } catch (reason) {
      setError(handleApiError(reason));
    } finally {
      setSwitchingTo(null);
    }
  };

  const moveWithArrows = (event: KeyboardEvent) => {
    if (event.key !== 'ArrowDown' && event.key !== 'ArrowUp') return;
    event.preventDefault();
    const rows = [...(dialogRef.current?.querySelectorAll<HTMLElement>('[data-model]') ?? [])];
    const next = rows.indexOf(document.activeElement as HTMLElement) + (event.key === 'ArrowDown' ? 1 : -1);
    rows[Math.min(Math.max(next, 0), rows.length - 1)]?.focus();
  };

  return (
    <>
      <div className="fixed inset-0 z-50 bg-black/50" onClick={onClose} />
      <div
        ref={dialogRef} role="dialog" aria-modal="true" aria-labelledby="switch-model" tabIndex={-1} onKeyDown={moveWithArrows}
        className="card fixed inset-x-4 top-[10vh] mx-auto max-w-lg z-50 p-6 space-y-4 shadow-elevation-4 focus:outline-none"
      >
        <div className="flex items-start justify-between gap-3">
          <div>
            <h2 id="switch-model" className="text-lg font-semibold text-surface-900 dark:text-white">Switch model</h2>
            <p className="text-sm text-surface-500">The active model answers when an app names none.</p>
          </div>
          <IconButton icon={<X className="w-5 h-5" />} label="Close" onClick={onClose} />
        </div>

        {error && <Alert variant="error">Could not switch: {error}</Alert>}
        {models.length > 8 && (
          <SearchInput aria-label="Search models" placeholder="Search models" value={search} onChange={(event) => setSearch(event.target.value)} />
        )}

        {shown.length > 0 ? (
          <ul className="max-h-[50vh] overflow-y-auto space-y-2 p-1 -m-1">
            {shown.map((model) => {
              const isActive = model.id === data?.current_model;
              const about = OPENS[model.type ?? 'llm'] ?? [modelPlace(model), speed(model.throughput_toks)].filter(Boolean).join(' · ');
              return (
                <li key={model.id}>
                  <button
                    type="button" data-model aria-current={isActive || undefined} onClick={() => void choose(model)}
                    className={clsx(
                      'w-full flex items-center gap-3 px-4 py-3 rounded-xl border text-left transition-colors',
                      isActive
                        ? 'border-brand-500 bg-brand-50 dark:bg-brand-900/20'
                        : 'border-surface-200 dark:border-surface-700 hover:border-brand-500 dark:hover:border-brand-500',
                    )}
                  >
                    <span className="flex-1 min-w-0">
                      <span className="block truncate font-medium text-surface-900 dark:text-white">{model.name}</span>
                      <span className="block text-sm text-surface-600 dark:text-surface-300">{about}</span>
                    </span>
                    {isActive && (
                      <span className="flex items-center gap-2 text-sm font-medium text-success-700 dark:text-success-300">
                        <CheckCircle2 className="w-5 h-5" /> Active
                      </span>
                    )}
                    {switchingTo === model.id && <span className="text-sm text-surface-600 dark:text-surface-300">Switching...</span>}
                  </button>
                </li>
              );
            })}
          </ul>
        ) : (
          <p className="text-surface-600 dark:text-surface-300">{models.length ? 'No model has this name.' : 'No model is loaded.'}</p>
        )}

        <Link to="/models" onClick={onClose} className="inline-block text-sm text-brand-600 dark:text-brand-400 underline">Load another model</Link>
      </div>
    </>
  );
}
