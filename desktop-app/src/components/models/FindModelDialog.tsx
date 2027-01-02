// Finds a model on Hugging Face and lets the server download it

import { useState, type FormEvent } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { ArrowLeft, Download, ExternalLink, Search } from 'lucide-react';
import { getModelFiles, handleApiError, searchModels, startModelDownload, type HubAccount } from '../../lib/api';
import { fitText, fitWarning, formatSize } from '../../lib/firstModel';
import { useMe } from '../../lib/roles';
import HuggingFaceToken from '../HuggingFaceToken';
import { Alert, Button, Input, Modal, Spinner } from '../ui';
import ModelChoices from './ModelChoices';

interface Props {
  freeBytes: number | null;
  account: HubAccount | null;
  /** To show the files of this model at once */
  initialRepository?: string;
  onClose: () => void;
}

export default function FindModelDialog({ freeBytes, account, initialRepository = '', onClose }: Props) {
  const queryClient = useQueryClient();
  const isAdmin = useMe()?.role === 'admin';
  const [text, setText] = useState('');
  const [query, setQuery] = useState('');
  const [repository, setRepository] = useState(initialRepository);
  const [withSecond, setWithSecond] = useState(true);

  const found = useQuery({
    queryKey: ['hubSearch', query], queryFn: () => searchModels(query), enabled: query !== '', retry: false, staleTime: 300000,
  });
  const files = useQuery({
    queryKey: ['hubFiles', repository], queryFn: () => getModelFiles(repository), enabled: repository !== '', retry: false, staleTime: 300000,
  });
  const models = (files.data?.files ?? []).filter(({ projector }) => !projector);
  const needsToken = files.data?.needs_consent === true && !account;
  const offered = files.data && !needsToken && files.data.supported;
  const second = files.data?.files.find(({ projector }) => projector);

  const start = useMutation({
    mutationFn: async ({ from, file }: { from: string; file: string }) => {
      await startModelDownload(from, file);
      if (from === repository && second && withSecond) await startModelDownload(from, second.file);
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
  const list = found.data?.map((model) => ({
    repository: model.repository,
    text: [model.license && `License: ${model.license}`, `${model.downloads.toLocaleString('en-US')} downloads`].filter(Boolean).join(' · '),
  }));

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
          {!query && start.error && <Alert variant="error">{handleApiError(start.error)}</Alert>}
          {!query && <ModelChoices onDownload={(model) => start.mutate({ from: model.repository, file: model.file })}
            starting={start.isPending ? start.variables.file : undefined} />}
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
          {files.data?.needs_consent && files.data.supported && (
            <Alert variant="info" title="Its makers want you to accept their conditions first">
              {account
                ? <>Do that on <a className="underline" href={`https://huggingface.co/${repository}`} target="_blank" rel="noopener noreferrer">its page</a>{account.name ? <> with the account <strong>{account.name}</strong></> : ' with your account'}, if you have not yet.</>
                : <>Do that on <a className="underline" href={`https://huggingface.co/${repository}`} target="_blank" rel="noopener noreferrer">its page</a>. {isAdmin
                  ? 'Then save a token, so that SnapLLM can download it with your account. This is needed only once.'
                  : 'An admin also has to save a Hugging Face token under Server Settings.'}</>}
            </Alert>
          )}
          {needsToken && isAdmin && files.data?.supported && <HuggingFaceToken account={null} />}
          {files.data && !files.data.supported && (
            <Alert variant="warning">This version of SnapLLM cannot run this kind of model yet.</Alert>
          )}
          {offered && models.length === 0 && <p className="text-surface-500">It has no files that SnapLLM can use.</p>}
          {offered && models.length > 0 && (
            <>
              <p className="text-sm text-surface-600 dark:text-surface-300">
                The same model in several sizes. Larger files give slightly better answers, but need more memory.
              </p>
              {second && (
                <label className="flex items-start gap-2 text-sm text-surface-700 dark:text-surface-200">
                  <input type="checkbox" className="mt-1" checked={withSecond} onChange={(e) => setWithSecond(e.target.checked)} />
                  Also get its second file, which it needs for pictures or speech ({formatSize(second.size_bytes)})
                </label>
              )}
              <ul aria-label="Files" className="divide-y divide-surface-200 dark:divide-surface-700 max-h-96 overflow-y-auto">
                {models.map(({ file, size_bytes, parts, suggested, fit }) => {
                  const warning = fit ? fitWarning(fit) : '';
                  const noSpace = freeBytes !== null && size_bytes > freeBytes;
                  return (
                    <li key={file} className="py-3 flex flex-wrap items-center gap-3">
                      <div className="flex-1 min-w-[12rem]">
                        <p className="font-medium break-all text-surface-900 dark:text-white">{file.split('/').pop()}</p>
                        {suggested && <p className="text-sm font-medium text-brand-700 dark:text-brand-300">Best for this computer</p>}
                        <p className="text-sm text-surface-600 dark:text-surface-300">{[`${formatSize(size_bytes)}${parts > 1 ? ` in ${parts} files` : ''}`, fit && fitText(fit)].filter(Boolean).join(' · ')}</p>
                        {noSpace ? <p className="text-sm text-warning-700 dark:text-warning-400">Your disk has only {formatSize(freeBytes)} free</p>
                          : warning && <p className="text-sm text-warning-700 dark:text-warning-400">{warning}</p>}
                      </div>
                      <Button size="sm" variant={suggested ? 'primary' : 'secondary'} disabled={noSpace || start.isPending} isLoading={start.isPending && start.variables.file === file}
                        onClick={() => start.mutate({ from: repository, file })} aria-label={`Download ${file.split('/').pop()}`}>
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
