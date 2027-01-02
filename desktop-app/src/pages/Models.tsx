// ============================================================================
// SnapLLM - Models
// What is loaded, and which files can be loaded
// ============================================================================

import { useState } from 'react';
import { Link, useSearchParams } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import toast from 'react-hot-toast';
import { AlertTriangle, Download, FolderOpen, Play, Plus, Power, RefreshCw } from 'lucide-react';
import DownloadList from '../components/models/DownloadList';
import FindModelDialog from '../components/models/FindModelDialog';
import LoadModelDialog from '../components/models/LoadModelDialog';
import { useModels } from '../hooks/useApi';
import { useDownloads } from '../hooks/useDownloads';
import {
  detectModelType, getConfig, getFolderScan, handleApiError, isProjectorFile, unloadModel, type ModelInfo,
} from '../lib/api';
import { formatSize, isFirstPart, modelIdFromPath } from '../lib/firstModel';
import { modelPlace, modelType, speed } from '../lib/format';
import { Badge, Button, Card, EmptyState, SearchInput, Spinner } from '../components/ui';

// Models that are not for people to talk to
const PURPOSE: Record<string, string> = {
  embedding: 'Finds passages in documents by meaning. It cannot chat.',
  transcription: 'Writes down what somebody says. It cannot chat.',
  speech: 'Reads texts aloud. It cannot chat.',
  ranking: 'For programs that sort texts by how well they answer a question. It cannot chat.',
};

const USE: Record<string, { path: string; label: string }> = {
  llm: { path: '/chat', label: 'Chat' },
  embedding: { path: '/documents', label: 'Add documents' },
  diffusion: { path: '/images', label: 'Create images' },
  vision: { path: '/vision', label: 'Ask about images' },
  transcription: { path: '/speech', label: 'Write down speech' },
  speech: { path: '/speech', label: 'Read texts aloud' },
};

export default function Models() {
  const queryClient = useQueryClient();
  const [search, setSearch] = useState('');
  // The file chosen for loading; an empty text opens the dialog without one
  const [loading, setLoading] = useState<string | null>(null);
  // A link such as /models?get=Qwen/Qwen3-4B-GGUF shows the files of this model. Nothing is downloaded before a click
  const [params, setParams] = useSearchParams();
  const linked = params.get('get') ?? '';
  const [searching, setSearching] = useState(linked !== '');
  const { data: hub } = useDownloads();

  const { data, isLoading, error, refetch } = useModels({ retry: false } as Parameters<typeof useModels>[0]);
  const { data: folder } = useQuery({
    queryKey: ['config'], queryFn: getConfig, refetchInterval: 10000, select: (config) => config.default_models_path,
  });
  const { data: scan, error: scanError, isFetching, refetch: scanAgain } = useQuery({
    queryKey: ['folderScan', folder], queryFn: () => getFolderScan(folder!), enabled: !!folder, refetchInterval: 15000, retry: false,
  });

  const unload = useMutation({
    mutationFn: (model: ModelInfo) => unloadModel(model.id),
    onSuccess: (_, model) => {
      void queryClient.invalidateQueries({ queryKey: ['models'] });
      toast.success(`${model.name} is no longer in memory. Its file was not changed.`);
    },
    onError: (reason) => { toast.error(`Could not unload the model: ${handleApiError(reason)}`); },
  });

  const models = data?.models ?? [];
  const message = error ? handleApiError(error) : '';
  const needsKey = /authentication required|unauthorized|401/i.test(message);
  const files = (scan?.models ?? []).filter((file) => !isProjectorFile(file.filename) && isFirstPart(file.filename));
  const shown = files.filter((file) => file.filename.toLowerCase().includes(search.toLowerCase()));

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-start justify-between gap-3">
        <div>
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Models</h1>
          <p className="text-surface-500">Load a model into memory to use it. Several can be loaded at the same time.</p>
        </div>
        <div className="flex flex-wrap gap-2">
          {hub?.available && <Button variant="secondary" onClick={() => setSearching(true)}><Download className="w-4 h-4" aria-hidden /> Get a model</Button>}
          <Button onClick={() => setLoading('')}><Plus className="w-4 h-4" /> Load Model</Button>
        </div>
      </div>

      {!!hub?.downloads.length && (
        <section className="space-y-3" aria-labelledby="model-downloads">
          <h2 id="model-downloads" className="text-lg font-semibold text-surface-900 dark:text-white">Downloads</h2>
          <DownloadList downloads={hub.downloads} />
        </section>
      )}

      <section className="space-y-3" aria-labelledby="loaded-models">
        <h2 id="loaded-models" className="text-lg font-semibold text-surface-900 dark:text-white">Ready to use</h2>
        {isLoading && (
          <Card className="p-8 flex items-center justify-center gap-3 text-surface-500"><Spinner size="sm" /> Loading models...</Card>
        )}
        {error && (
          <Card className="p-8 text-center">
            <AlertTriangle className="w-8 h-8 mx-auto text-error-500 mb-3" />
            <p className="font-medium text-error-700 dark:text-error-300">
              {needsKey ? 'API key required to load models' : 'Unable to load models'}
            </p>
            <p className="mt-1 text-sm text-surface-500">
              {needsKey ? 'Enter your API key under Server Settings, then try again.' : message}
            </p>
            <Button className="mt-4" variant="secondary" size="sm" onClick={() => void refetch()}>
              <RefreshCw className="w-4 h-4" /> Try again
            </Button>
          </Card>
        )}
        {data && models.length === 0 && (
          <Card>
            <EmptyState title="No models loaded" description="Choose a file below, or load one from another place." />
          </Card>
        )}
        {models.map((model) => {
          const lastSpeed = speed(model.throughput_toks);
          const use = USE[model.type ?? 'llm'];
          const purpose = PURPOSE[model.type ?? ''];
          return (
            <Card key={`${model.server ?? ''}/${model.id}`} className="p-4 flex flex-wrap items-center gap-3">
              <div className="flex-1 min-w-[12rem]">
                <h3 className="flex items-center gap-2 font-semibold text-surface-900 dark:text-white">
                  <span className="truncate" title={model.name}>{model.name}</span>
                  {model.active && <Badge variant="success">Active</Badge>}
                </h3>
                <p className="text-sm text-surface-600 dark:text-surface-300">
                  {modelType(model.type)} · {modelPlace(model)}{lastSpeed && ` · ${lastSpeed} in the last answer`}
                </p>
                {purpose && <p className="text-sm text-surface-600 dark:text-surface-300">{purpose}</p>}
              </div>
              {use && <Link to={use.path} className="btn btn-secondary btn-sm">{use.label}</Link>}
              {!model.server && (
                <Button
                  variant="secondary" size="sm" disabled={unload.isPending} onClick={() => unload.mutate(model)}
                  aria-label={`Unload ${model.name}`} title="Frees its memory. The file stays."
                >
                  <Power className="w-4 h-4" /> Unload
                </Button>
              )}
            </Card>
          );
        })}
      </section>

      <section className="space-y-3" aria-labelledby="model-files">
        <div className="flex flex-wrap items-end justify-between gap-3">
          <div className="min-w-64 flex-1">
            <h2 id="model-files" className="text-lg font-semibold text-surface-900 dark:text-white">Files in the models folder</h2>
            <p className="text-sm text-surface-500 break-all">
              {folder
                ? <>{folder} on the computer that runs SnapLLM. <Link to="/settings" className="text-brand-600 dark:text-brand-400 underline">Change folder</Link></>
                : 'The server did not report its folder.'}
            </p>
          </div>
          <Button variant="secondary" size="sm" onClick={() => void scanAgain()} disabled={isFetching || !folder}>
            <RefreshCw className="w-4 h-4" /> Check again
          </Button>
        </div>
        {scanError && <p role="alert" className="text-sm text-error-700 dark:text-error-300">Could not read the folder: {handleApiError(scanError)}</p>}
        {files.length > 8 && (
          <SearchInput aria-label="Search files" placeholder="Search files" value={search} onChange={(e) => setSearch(e.target.value)} />
        )}
        {scan && files.length === 0 && (
          <Card>
            <EmptyState
              icon={<FolderOpen className="w-8 h-8" />}
              title={scan.missing ? 'This folder does not exist' : 'No model files here'}
              description={scan.missing
                ? 'Create it on the computer that runs SnapLLM, or choose another one in Server Settings.'
                : `${hub?.available ? 'Choose "Get a model" above, or put' : 'Put'} a GGUF or safetensors file into this folder. It then appears here by itself.`}
            />
          </Card>
        )}
        {shown.length > 0 && (
          <Card className="p-0 overflow-hidden">
            <ul className="divide-y divide-surface-200 dark:divide-surface-800">
              {shown.map((file) => {
                const isLoaded = models.some((model) => !model.server && model.id === modelIdFromPath(file.path));
                return (
                  <li key={file.path} className="p-4 flex flex-wrap items-center gap-3">
                    <div className="flex-1 min-w-[12rem]">
                      <p className="font-medium break-all text-surface-900 dark:text-white">{file.filename}</p>
                      <p className="text-sm text-surface-600 dark:text-surface-300">
                        {modelType(detectModelType(file.filename))}{file.size_bytes > 0 && ` · ${formatSize(file.size_bytes)}`}
                      </p>
                    </div>
                    {isLoaded ? <Badge variant="success">Loaded</Badge> : (
                      <Button variant="secondary" size="sm" onClick={() => setLoading(file.path)} aria-label={`Load ${file.filename}`}>
                        <Play className="w-4 h-4" /> Load
                      </Button>
                    )}
                  </li>
                );
              })}
            </ul>
          </Card>
        )}
      </section>

      {searching && hub && <FindModelDialog freeBytes={hub.free_bytes} account={hub.account} initialRepository={/^[\w.-]+\/[\w.-]+$/.test(linked) ? linked : ''}
        onClose={() => { setSearching(false); setParams({}, { replace: true }); }} />}
      {loading !== null && (
        <LoadModelDialog initialPath={loading} files={scan?.models ?? []} onClose={() => setLoading(null)} />
      )}
    </div>
  );
}
