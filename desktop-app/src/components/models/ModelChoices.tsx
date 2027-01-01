// Chat models that fit the computer of the server: the best one, a faster one, and a better one that is slower

import { useQuery } from '@tanstack/react-query';
import { Download } from 'lucide-react';
import { getModelSuggestions, handleApiError, type ModelSuggestion } from '../../lib/api';
import { computerText, fitText, fitWarning, formatSize } from '../../lib/firstModel';
import { Button, Spinner } from '../ui';

const ROLES = { best: 'Best for this computer', faster: 'Faster', better: 'Better answers, but slower' };

interface Props {
  /** Without it, the models are links for the browser */
  onDownload?: (model: ModelSuggestion) => void;
  /** The file whose download is being started */
  starting?: string;
}

export default function ModelChoices({ onDownload, starting }: Props) {
  const { data, error, isLoading } = useQuery({ queryKey: ['modelSuggestions'], queryFn: getModelSuggestions, staleTime: 60000 });
  if (isLoading) return <p role="status" className="flex items-center gap-2 text-surface-500"><Spinner size="sm" /> Looking for models that fit this computer...</p>;
  if (error) return <p role="alert" className="text-sm text-error-600 dark:text-error-400">No models could be suggested: {handleApiError(error)}</p>;
  if (!data) return null;
  const computer = computerText(data.computer);
  if (data.suggestions.length === 0) {
    return <p className="text-sm text-surface-500">None of our suggested models fits this computer{computer && ` (${computer})`}. It may have too little memory or free disk space.</p>;
  }
  return (
    <div className="space-y-3">
      <p className="text-sm text-surface-500">Chosen for the computer that runs SnapLLM{computer && `: ${computer}`}. The speeds are estimates.</p>
      <ul aria-label="Suggested models" className="grid sm:grid-cols-2 gap-3">
        {data.suggestions.map((model) => {
          const warning = fitWarning(model.fit);
          const label = <><Download className="w-4 h-4" aria-hidden /> <span>Download <span className="sr-only">{model.name}, </span>{formatSize(model.size_bytes)}</span></>;
          return (
            <li key={model.file} className={`p-4 rounded-xl border flex flex-col gap-2 ${model.role === 'best'
              ? 'sm:col-span-2 border-brand-500 dark:border-brand-400' : 'border-surface-200 dark:border-surface-700'}`}>
              <p className="text-sm font-medium text-brand-700 dark:text-brand-300">{ROLES[model.role]}</p>
              <p className="font-medium text-surface-900 dark:text-white">{model.name}</p>
              <div className="flex-1 text-sm text-surface-600 dark:text-surface-300">
                <p>{model.text}</p>
                <p>{fitText(model.fit)}</p>
                {warning && <p className="text-warning-700 dark:text-warning-400">{warning}</p>}
              </div>
              {onDownload ? (
                <Button variant={model.role === 'best' ? 'primary' : 'secondary'} size="sm" disabled={!!starting} isLoading={starting === model.file}
                  onClick={() => onDownload(model)}>{label}</Button>
              ) : (
                <a href={model.url} target="_blank" rel="noopener noreferrer"
                  className="inline-flex items-center gap-2 text-sm font-medium text-brand-600 dark:text-brand-400 underline">{label}</a>
              )}
            </li>
          );
        })}
      </ul>
    </div>
  );
}
