// Finds a model on Hugging Face and lets the server download it

import { useState, type FormEvent } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { ArrowLeft, Download, ExternalLink, Search } from 'lucide-react';
import { getModelFiles, handleApiError, searchModels, startModelDownload } from '../../lib/api';
import { formatSize, isTooLarge, suggestModels } from '../../lib/firstModel';
import { Alert, Button, Input, Modal, Spinner } from '../ui';

interface Props {
  memory?: number;
  freeBytes: number | null;
  onClose: () => void;
}

export default function FindModelDialog({ memory, freeBytes, onClose }: Props) {
  const queryClient = useQueryClient();
  const [text, setText] = useState('');
  const [query, setQuery] = useState('');
  const [repository, setRepository] = useState('');
  const [withSecond, setWithSecond] = useState(true);

  const found = useQuery({
    queryKey: ['hubSearch', query], queryFn: () => searchModels(query), enabled: query !== '', retry: false, staleTime: 300000,
  });
  const files = useQuery({
    queryKey: ['hubFiles', repository], queryFn: () => getModelFiles(repository), enabled: repository !== '', retry: false, staleTime: 300000,
  });
  const models = (files.data?.files ?? []).filter(({ projector }) => !projector);
  const second = files.data?.files.find(({ projector }) => projector);

  const start = useMutation({
    mutationFn: async (file: string) => {
      await startModelDownload(repository, file);
      if (second && withSecond) await startModelDownload(repository, second.file);
    },
    onSuccess: onClose,
    onSettled: () => queryClient.invalidateQueries({ queryKey: ['modelDownloads'] }),
  });

  const search = (event: FormEvent) => {
    event.preventDefault();
    setQuery(text.trim());
  };
  const open = (name: string) => {
    start.reset();
    setRepository(name);
  };
  const suggested = suggestModels(memory);
  const list = query ? found.data?.map((model) => ({
    repository: model.repository,
    text: [model.license && `License: ${model.license}`, `${model.downloads.toLocaleString('en-US')} downloads`].filter(Boolean).join(' · '),
  })) : suggested.map(({ repository: name, text: about }, i) => ({ repository: name, text: `${i === 0 ? 'Suggested. ' : ''}${about}` }));

  return (
    <Modal isOpen onClose={onClose} size="lg" title={repository ? 'Choose a file' : 'Get a model'}
      description={repository || 'From Hugging Face, where most free models are published'}>
      {!repository ? (
        <div className="space-y-4">
          <form onSubmit={search} className="flex items-end gap-2">
            <div className="flex-1"><Input label="Search" placeholder="For example qwen3, gemma or llama" value={text} maxLength={200} onChange={(e) => setText(e.target.value)} /></div>
            <Button type="submit" disabled={!text.trim()}><Search className="w-4 h-4" aria-hidden /> Search</Button>
          </form>
          {found.isFetching && <p role="status" className="flex items-center gap-2 text-surface-500"><Spinner size="sm" /> Searching...</p>}
          {query && found.error && <Alert variant="error">{handleApiError(found.error)}</Alert>}
          {list?.length === 0 && <p role="status" className="text-surface-500">No model with this name has files in the GGUF format.</p>}
          {!!list?.length && (
            <ul aria-label="Models" className="divide-y divide-surface-200 dark:divide-surface-700 max-h-96 overflow-y-auto">
              {list.map((model) => (
                <li key={model.repository}>
                  <button type="button" onClick={() => open(model.repository)}
                    className="w-full py-3 px-2 text-left rounded-lg hover:bg-surface-100 dark:hover:bg-surface-800">
                    <span className="block font-medium break-all text-surface-900 dark:text-white">{model.repository}</span>
                    <span className="block text-sm text-surface-600 dark:text-surface-300">{model.text}</span>
                  </button>
                </li>
              ))}
            </ul>
          )}
        </div>
      ) : (
        <div className="space-y-4">
          <div className="flex flex-wrap items-center justify-between gap-2 text-sm">
            <Button variant="ghost" size="sm" onClick={() => open('')}><ArrowLeft className="w-4 h-4" aria-hidden /> Back</Button>
            <a href={`https://huggingface.co/${repository}`} target="_blank" rel="noopener noreferrer"
              className="inline-flex items-center gap-1 underline text-brand-600 dark:text-brand-400">
              About this model{files.data?.license && ` (license: ${files.data.license})`} <ExternalLink className="w-4 h-4" aria-hidden />
            </a>
          </div>
          {files.isLoading && <p role="status" className="flex items-center gap-2 text-surface-500"><Spinner size="sm" /> Looking for its files...</p>}
          {files.error && <Alert variant="error">{handleApiError(files.error)}</Alert>}
          {start.error && <Alert variant="error">{handleApiError(start.error)}</Alert>}
          {files.data?.needs_consent && (
            <Alert variant="warning">Its makers want you to accept their conditions first. Do that on Hugging Face, download the file there, and move it into your models folder.</Alert>
          )}
          {files.data && !files.data.needs_consent && models.length === 0 && <p className="text-surface-500">It has no files that SnapLLM can use.</p>}
          {files.data && !files.data.needs_consent && models.length > 0 && (
            <>
              <p className="text-sm text-surface-600 dark:text-surface-300">
                The same model in several sizes. Larger files give slightly better answers, but need more memory. A file with Q4_K_M in its name is a good choice.
              </p>
              {second && (
                <label className="flex items-start gap-2 text-sm text-surface-700 dark:text-surface-200">
                  <input type="checkbox" className="mt-1" checked={withSecond} onChange={(e) => setWithSecond(e.target.checked)} />
                  Also get its second file, which it needs for pictures or speech ({formatSize(second.size_bytes)})
                </label>
              )}
              <ul aria-label="Files" className="divide-y divide-surface-200 dark:divide-surface-700 max-h-96 overflow-y-auto">
                {models.map(({ file, size_bytes, parts }) => {
                  const noSpace = freeBytes !== null && size_bytes > freeBytes;
                  return (
                    <li key={file} className="py-3 flex flex-wrap items-center gap-3">
                      <div className="flex-1 min-w-[12rem]">
                        <p className="font-medium break-all text-surface-900 dark:text-white">{file.split('/').pop()}</p>
                        <p className="text-sm text-surface-600 dark:text-surface-300">{formatSize(size_bytes)}{parts > 1 && ` in ${parts} files`}</p>
                        {noSpace ? <p className="text-sm text-warning-700 dark:text-warning-400">Your disk has only {formatSize(freeBytes)} free</p>
                          : isTooLarge(size_bytes, memory) && (
                            <p className="text-sm text-warning-700 dark:text-warning-400">Probably too large for this computer, which has {Math.round(memory! / 1024 ** 3)} GB of memory</p>
                          )}
                      </div>
                      <Button size="sm" variant="secondary" disabled={noSpace || start.isPending} isLoading={start.isPending && start.variables === file}
                        onClick={() => start.mutate(file)} aria-label={`Download ${file.split('/').pop()}`}>
                        <Download className="w-4 h-4" aria-hidden /> Download
                      </Button>
                    </li>
                  );
                })}
              </ul>
            </>
          )}
        </div>
      )}
    </Modal>
  );
}
