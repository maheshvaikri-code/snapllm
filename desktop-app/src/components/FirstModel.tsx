// Shown while no model is loaded: get a model, load it, chat

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { AlertTriangle, Download, FileText, FolderOpen, Play, RefreshCw, Rocket, Search } from 'lucide-react';
import { Link, useNavigate } from 'react-router-dom';
import { getConfig, getFolderScan, handleApiError, loadModel, startModelDownload, type ScannedModel } from '../lib/api';
import { chatModels, formatSize, isTooLarge, modelIdFromPath, suggestModels, type SuggestedModel } from '../lib/firstModel';
import { isOpen, useDownloads } from '../hooks/useDownloads';
import { canOpen, useMe } from '../lib/roles';
import { useModelStore } from '../store';
import DownloadList from './models/DownloadList';
import FindModelDialog from './models/FindModelDialog';
import { Button, Card } from './ui';

/** The models folder in our Docker images */
const CONTAINER_FOLDER = '/models';

export default function FirstModel() {
  const navigate = useNavigate();
  const queryClient = useQueryClient();
  const setActiveModel = useModelStore((state) => state.setActiveModel);
  const role = useMe()?.role;
  const mayLoad = canOpen(role, '/models');

  const { data: folder, error: configError } = useQuery({
    queryKey: ['config'], queryFn: getConfig, enabled: mayLoad, select: (config) => config.default_models_path,
  });
  const { data: scan, error: scanError, isFetching, refetch } = useQuery({
    queryKey: ['folderScan', folder], queryFn: () => getFolderScan(folder!), enabled: mayLoad && !!folder,
    // People come back here from their file manager
    refetchInterval: 10000, refetchOnWindowFocus: 'always', retry: false,
  });
  const load = useMutation({
    mutationFn: ({ path }: ScannedModel) => loadModel({ model_id: modelIdFromPath(path), file_path: path, strategy: 'auto', model_type: 'auto' }),
    onSuccess: async (_, { path }) => {
      setActiveModel(modelIdFromPath(path));
      await queryClient.invalidateQueries({ queryKey: ['models'] });
      navigate('/chat');
    },
  });

  const { data: hub, isError: noHub } = useDownloads(mayLoad);
  const [searching, setSearching] = useState(false);
  const download = useMutation({
    mutationFn: ({ repository, file }: SuggestedModel) => startModelDownload(repository, file),
    onSettled: () => queryClient.invalidateQueries({ queryKey: ['modelDownloads'] }),
  });

  if (!mayLoad) {
    return (
      <Card className="p-6 max-w-2xl w-full mx-auto">
        <h2 className="text-lg font-semibold text-surface-900 dark:text-white">No model is ready yet</h2>
        <p className="text-surface-500">Ask an admin or operator of this server to load a model. It then appears here by itself.</p>
      </Card>
    );
  }

  const memory = scan?.total_memory_bytes;
  const found = scan ? chatModels(scan.models) : [];
  const error = configError ?? scanError;
  // Complete ones are in the list of files
  const downloads = (hub?.downloads ?? []).filter((one) => isOpen(one) || one.state === 'failed');

  return (
    <Card className="p-6 space-y-5 max-w-3xl w-full mx-auto">
      <div className="flex items-start gap-3">
        <Rocket className="w-6 h-6 mt-0.5 flex-shrink-0 text-brand-600 dark:text-brand-400" aria-hidden />
        <div>
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white">
            {found.length > 0 ? 'Choose a model to chat with' : 'Get your first model'}
          </h2>
          <p className="text-surface-500">
            {found.length > 0
              ? 'These models are in your models folder. The first start of a model can take a minute.'
              : 'SnapLLM needs a model, which is one large file. After the download, chats work without internet.'}
          </p>
        </div>
      </div>

      {error && <p role="alert" className="text-sm text-error-600 dark:text-error-400">The models folder could not be read: {handleApiError(error)}</p>}
      {load.error && <p role="alert" className="text-sm text-error-600 dark:text-error-400">The model could not be loaded: {handleApiError(load.error)}</p>}

      {download.error && <p role="alert" className="text-sm text-error-600 dark:text-error-400">{handleApiError(download.error)}</p>}
      <DownloadList downloads={downloads} />

      {found.length > 0 && (
        <ul className="divide-y divide-surface-200 dark:divide-surface-700 max-h-80 overflow-y-auto">
          {found.map((model, i) => {
            const loading = load.isPending && load.variables.path === model.path;
            return (
              <li key={model.path} className="py-3 flex items-center gap-3">
                <FileText className="w-5 h-5 flex-shrink-0 text-surface-400" aria-hidden />
                <div className="flex-1 min-w-0">
                  <p id={`model-file-${i}`} className="font-medium break-all text-surface-900 dark:text-white">{model.filename}</p>
                  <p className="text-sm text-surface-500">{formatSize(model.size_bytes)}</p>
                  {isTooLarge(model.size_bytes, memory) && (
                    <p className="text-sm text-warning-700 dark:text-warning-400 flex items-center gap-1">
                      <AlertTriangle className="w-4 h-4 flex-shrink-0" aria-hidden />
                      Probably too large for this computer, which has {Math.round(memory! / 1024 ** 3)} GB of memory
                    </p>
                  )}
                </div>
                <Button variant="primary" size="sm" isLoading={loading} disabled={load.isPending} onClick={() => load.mutate(model)}
                  aria-describedby={`model-file-${i}`}>
                  {loading ? 'Loading' : <><Play className="w-4 h-4" aria-hidden /> Load and chat</>}
                </Button>
              </li>
            );
          })}
        </ul>
      )}

      {scan && found.length === 0 && hub?.available && !downloads.some(isOpen) && (
        <div className="space-y-3">
          <ul className="grid sm:grid-cols-2 gap-3">
            {suggestModels(memory).map((model, i) => (
              <li key={model.file} className="p-4 rounded-xl border border-surface-200 dark:border-surface-700 flex flex-col gap-3">
                <p className="font-medium text-surface-900 dark:text-white">{model.name}{i === 0 && ' (suggested)'}</p>
                <p className="text-sm text-surface-500 flex-1">{model.text}</p>
                <Button variant={i === 0 ? 'primary' : 'secondary'} size="sm" disabled={download.isPending}
                  isLoading={download.isPending && download.variables.file === model.file} onClick={() => download.mutate(model)}>
                  <Download className="w-4 h-4" aria-hidden /> <span>Download <span className="sr-only">{model.name}, </span>{formatSize(model.size)}</span>
                </Button>
              </li>
            ))}
          </ul>
          <p className="text-sm text-surface-500">
            From Hugging Face, by Qwen, with the free Apache 2.0 license. SnapLLM saves the file in <code className="break-words">{hub.folder}</code> and checks it.
          </p>
        </div>
      )}

      {scan && found.length === 0 && hub && !hub.available && <p className="text-sm text-surface-500">{hub.problem}.</p>}
      {scan && found.length === 0 && (noHub || (hub && !hub.available)) && (
        <ol className="space-y-5 list-decimal pl-5 text-surface-700 dark:text-surface-300 marker:font-semibold">
          <li>
            <p className="font-medium">Download a model</p>
            <ul className="mt-2 grid sm:grid-cols-2 gap-3">
              {suggestModels(memory).map(({ name, text, size, url }, i) => (
                <li key={url} className="p-4 rounded-xl border border-surface-200 dark:border-surface-700 flex flex-col gap-2">
                  <p className="font-medium text-surface-900 dark:text-white">{name}{i === 0 && ' (suggested)'}</p>
                  <p className="text-sm text-surface-500 flex-1">{text}</p>
                  <a href={url} target="_blank" rel="noopener noreferrer"
                    className="inline-flex items-center gap-2 text-sm font-medium text-brand-600 dark:text-brand-400 underline">
                    <Download className="w-4 h-4" aria-hidden /> <span>Download <span className="sr-only">{name}, </span>{formatSize(size)}</span>
                  </a>
                </li>
              ))}
            </ul>
            <p className="mt-2 text-sm text-surface-500">
              From Hugging Face, by Qwen, with the free Apache 2.0 license. You can also use any other chat model in the GGUF format.
            </p>
          </li>
          <li>
            <p className="font-medium">Move the file into this folder on the computer that runs SnapLLM</p>
            <p className="mt-2 flex items-start gap-2 text-sm">
              <FolderOpen className="w-4 h-4 mt-0.5 flex-shrink-0 text-surface-400" aria-hidden />
              <code className="break-all">{folder}</code>
            </p>
            {folder === CONTAINER_FOLDER && (
              <p className="mt-1 text-sm text-surface-500">
                This is the folder inside Docker. With Docker Compose, use the folder <code>models</code> next
                to <code>docker-compose.yml</code>, unless you have chosen another one.
              </p>
            )}
          </li>
          <li>
            <p className="font-medium">Come back here</p>
            <p className="text-sm text-surface-500">The model appears by itself within a few seconds.</p>
          </li>
        </ol>
      )}

      <div className="flex flex-wrap items-center gap-x-5 gap-y-2 text-sm">
        {hub?.available && (
          <Button variant="secondary" size="sm" onClick={() => setSearching(true)}><Search className="w-4 h-4" aria-hidden /> Find another model</Button>
        )}
        <Button variant="secondary" size="sm" disabled={!folder || isFetching} onClick={() => void refetch()}>
          <RefreshCw className="w-4 h-4" aria-hidden /> Check again
        </Button>
        {canOpen(role, '/servers') && <Link to="/servers" className="text-brand-600 dark:text-brand-400 underline">Use models of another server</Link>}
        <Link to="/models" className="text-brand-600 dark:text-brand-400 underline">More options</Link>
        {(!role || role === 'admin') && <Link to="/settings" className="text-brand-600 dark:text-brand-400 underline">Change the folder</Link>}
      </div>
      {searching && hub && <FindModelDialog memory={memory} freeBytes={hub.free_bytes} onClose={() => setSearching(false)} />}
    </Card>
  );
}
