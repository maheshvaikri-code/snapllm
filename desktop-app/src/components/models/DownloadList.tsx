// Downloads of models that run on the server

import { useMutation, useQueryClient } from '@tanstack/react-query';
import { AlertTriangle, CheckCircle2, Download, RefreshCw, X } from 'lucide-react';
import { handleApiError, removeModelDownload, startModelDownload, type ModelDownload } from '../../lib/api';
import { formatSize, timeLeft } from '../../lib/firstModel';
import { Button, Card } from '../ui';

const nameOf = ({ file }: ModelDownload) => file.split('/').pop() ?? file;

const progressOf = (one: ModelDownload): string => {
  if (one.state === 'waiting') return 'Waits for the download before it';
  if (one.state === 'checking') return 'Checks the file that is already there';
  if (one.state === 'done') return `${formatSize(one.size_bytes)}, complete. It is in your models folder.`;
  return [`${formatSize(one.received_bytes)} of ${formatSize(one.size_bytes)}`,
    timeLeft(one.size_bytes - one.received_bytes, one.bytes_per_second)].filter(Boolean).join(', ');
};

export default function DownloadList({ downloads }: { downloads: ModelDownload[] }) {
  const queryClient = useQueryClient();
  const onSettled = () => queryClient.invalidateQueries({ queryKey: ['modelDownloads'] });
  const remove = useMutation({ mutationFn: ({ id }: ModelDownload) => removeModelDownload(id), onSettled });
  const again = useMutation({ mutationFn: ({ repository, file }: ModelDownload) => startModelDownload(repository, file), onSettled });
  const error = remove.error ?? again.error;
  if (downloads.length === 0) return null;

  return (
    <Card className="p-0 overflow-hidden">
      <ul aria-label="Downloads" className="divide-y divide-surface-200 dark:divide-surface-800">
        {downloads.map((one) => {
          const name = nameOf(one);
          const percent = one.size_bytes > 0 ? Math.floor((one.received_bytes / one.size_bytes) * 100) : 0;
          const Icon = one.state === 'done' ? CheckCircle2 : one.state === 'failed' ? AlertTriangle : Download;
          return (
            <li key={one.id} className="p-4 flex flex-wrap items-center gap-3">
              <Icon aria-hidden className={`w-5 h-5 flex-shrink-0 ${one.state === 'done' ? 'text-success-600 dark:text-success-400'
                : one.state === 'failed' ? 'text-error-600 dark:text-error-400' : 'text-surface-400'}`} />
              <div className="flex-1 min-w-[12rem] space-y-1">
                <p className="font-medium break-all text-surface-900 dark:text-white">{name}</p>
                {one.state === 'downloading' && (
                  <div role="progressbar" aria-label={`Download of ${name}`} aria-valuenow={percent} aria-valuemin={0} aria-valuemax={100}
                    className="h-2 rounded-full overflow-hidden bg-surface-200 dark:bg-surface-700">
                    <div className="h-full bg-brand-500" style={{ width: `${percent}%` }} />
                  </div>
                )}
                {one.state === 'failed'
                  ? <p role="alert" className="text-sm text-error-700 dark:text-error-300">{one.problem}</p>
                  : <p className="text-sm text-surface-600 dark:text-surface-300">{progressOf(one)}</p>}
              </div>
              {one.state === 'failed' && (
                <Button variant="secondary" size="sm" disabled={again.isPending} onClick={() => again.mutate(one)} aria-label={`Try ${name} again`}>
                  <RefreshCw className="w-4 h-4" aria-hidden /> Try again
                </Button>
              )}
              <Button variant="ghost" size="sm" disabled={remove.isPending} onClick={() => remove.mutate(one)}
                aria-label={`${one.state === 'done' ? 'Hide' : one.state === 'failed' ? 'Remove' : 'Cancel'} ${name}`}
                title={one.state === 'done' ? 'The file stays in the folder' : 'Deletes what was downloaded so far'}>
                <X className="w-4 h-4" aria-hidden /> {one.state === 'done' ? 'Hide' : one.state === 'failed' ? 'Remove' : 'Cancel'}
              </Button>
            </li>
          );
        })}
      </ul>
      {error && <p role="alert" className="p-4 text-sm text-error-700 dark:text-error-300">{handleApiError(error)}</p>}
    </Card>
  );
}
