// Models that a page needs: one click if the server can download them, otherwise links and what to do with the files

import { useMutation, useQueryClient } from '@tanstack/react-query';
import { Download, FolderOpen } from 'lucide-react';
import { isOpen, useDownloads } from '../../hooks/useDownloads';
import { handleApiError, startModelDownload } from '../../lib/api';
import { formatSize } from '../../lib/firstModel';
import { Alert, Button } from '../ui';
import DownloadList from './DownloadList';

export interface Suggestion {
  name: string;
  text: string;
  files: Array<{ repository: string; file: string; size: number; url: string }>;
}

export default function SuggestedDownloads({ suggestions, folder }: { suggestions: Suggestion[]; folder?: string }) {
  const queryClient = useQueryClient();
  const { data: hub, isError } = useDownloads();
  const start = useMutation({
    mutationFn: async ({ files }: Suggestion) => {
      for (const { repository, file } of files) await startModelDownload(repository, file);
    },
    onSettled: () => queryClient.invalidateQueries({ queryKey: ['modelDownloads'] }),
  });
  if (!hub && !isError) return null;

  const names = suggestions.flatMap(({ files }) => files.map(({ file }) => file));
  const downloads = (hub?.downloads ?? []).filter((one) => names.includes(one.file) && (isOpen(one) || one.state === 'failed'));
  return (
    <>
      {start.error && <Alert variant="error">{handleApiError(start.error)}</Alert>}
      <DownloadList downloads={downloads} />
      <ul className="grid sm:grid-cols-2 gap-3">
        {suggestions.map((one) => {
          const { name, text, files } = one;
          const size = formatSize(files.reduce((all, file) => all + file.size, 0));
          const busy = downloads.some((other) => isOpen(other) && files.some(({ file }) => file === other.file));
          return (
            <li key={name} className="p-4 rounded-xl border border-surface-200 dark:border-surface-700 flex flex-col gap-2">
              <p className="font-medium text-surface-900 dark:text-white">{name}</p>
              <p className="text-sm text-surface-500 flex-1">{text}{!hub?.available && files.length > 1 && ` It has ${files.length} files, and all are needed.`}</p>
              {hub?.available ? (
                <Button variant="secondary" size="sm" disabled={busy || start.isPending} isLoading={start.isPending && start.variables === one} onClick={() => start.mutate(one)}>
                  <Download className="w-4 h-4" aria-hidden /> <span>Download <span className="sr-only">{name}, </span>{size}</span>
                </Button>
              ) : files.map((file, i) => (
                <a key={file.url} href={file.url} target="_blank" rel="noopener noreferrer"
                  className="inline-flex items-center gap-2 text-sm font-medium text-brand-600 dark:text-brand-400 underline">
                  <Download className="w-4 h-4" aria-hidden />
                  <span>Download {files.length > 1 && `file ${i + 1} of ${files.length} `}<span className="sr-only">{name}, </span>{formatSize(file.size)}</span>
                </a>
              ))}
            </li>
          );
        })}
      </ul>
      {hub?.available ? <p className="text-sm text-surface-500">From Hugging Face, with the free Apache 2.0 license. When the download is complete, you can load the model here.</p> : (
        <>
          <p className="text-sm text-surface-500">
            {hub?.problem && `${hub.problem}. `}These links lead to Hugging Face. The models have the free Apache 2.0 license. Move the files into this folder on the computer that runs SnapLLM. The model then appears here by itself.
          </p>
          <p className="flex items-start gap-2 text-sm"><FolderOpen className="w-4 h-4 mt-0.5 shrink-0 text-surface-500" aria-hidden /><code className="break-words min-w-0">{folder}</code></p>
        </>
      )}
    </>
  );
}
