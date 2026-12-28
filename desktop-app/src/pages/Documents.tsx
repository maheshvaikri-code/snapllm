// ============================================================================
// SnapLLM - Documents
// Collections of files that can be searched, and used in chats
// ============================================================================

import { useRef, useState } from 'react';
import { Link, useNavigate, useSearchParams } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { useDropzone } from 'react-dropzone';
import { clsx } from 'clsx';
import { AlertCircle, ArrowLeft, Check, Download, FileSearch, FileText, FolderOpen, MessageSquare, Plus, Search, Trash2, Upload } from 'lucide-react';
import {
  addDocument, createCollection, deleteCollection, deleteDocument, getCollection, getConfig, getFolderScan, handleApiError,
  listCollections, loadModel, searchDocuments, updateCollection, type DocumentCollection,
} from '../lib/api';
import { SUGGESTED_EMBEDDING_MODELS, embeddingFiles, isEmbeddingModel } from '../lib/embeddingModels';
import { formatSize, modelIdFromPath } from '../lib/firstModel';
import { UnreadableFile, readDocument } from '../lib/readDocument';
import { canOpen, useMe } from '../lib/roles';
import { useModels } from '../hooks/useApi';
import PassageList from '../components/PassageList';
import { Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Select, Spinner, Toggle } from '../components/ui';

const count = (number: number, word: string) => `${number.toLocaleString()} ${word}${number === 1 ? '' : 's'}`;
const kilobytes = (bytes: number) => (bytes < 1e6 ? `${Math.max(1, Math.round(bytes / 1000)).toLocaleString()} KB` : formatSize(bytes));

/** Shown until there is a model that can find passages */
function GetModel() {
  const queryClient = useQueryClient();
  const mayLoad = canOpen(useMe()?.role, '/models');
  const { data: folder } = useQuery({
    queryKey: ['config'], queryFn: getConfig, enabled: mayLoad, select: (config) => config.default_models_path,
  });
  const { data: scan } = useQuery({
    queryKey: ['folderScan', folder], queryFn: () => getFolderScan(folder!), enabled: mayLoad && !!folder, refetchInterval: 10000, retry: false,
  });
  const load = useMutation({
    mutationFn: (path: string) => loadModel({ model_id: modelIdFromPath(path), file_path: path, strategy: 'auto', model_type: 'auto' }),
    onSuccess: () => queryClient.invalidateQueries({ queryKey: ['models'] }),
  });
  const files = scan ? embeddingFiles(scan.models) : [];

  return (
    <Card className="p-6 space-y-4 max-w-3xl">
      <div>
        <h2 className="text-lg font-semibold text-surface-900 dark:text-white">One more model is needed</h2>
        <p className="text-surface-600 dark:text-surface-300">
          Documents need a small model that finds passages by their meaning. It works next to the model that you chat with.
          {!mayLoad && ' Ask an admin or operator of this server to load one, such as nomic-embed-text.'}
        </p>
      </div>
      {load.error && <Alert variant="error">{handleApiError(load.error)}</Alert>}
      {mayLoad && files.map(({ path, filename, size_bytes }) => (
        <div key={path} className="flex flex-wrap items-center justify-between gap-3">
          <p className="min-w-0 break-all">{filename} <span className="text-sm text-surface-500">{formatSize(size_bytes)}</span></p>
          <Button size="sm" isLoading={load.isPending && load.variables === path} disabled={load.isPending} onClick={() => load.mutate(path)} aria-label={`Load ${filename}`}>Load</Button>
        </div>
      ))}
      {mayLoad && scan && files.length === 0 && (
        <>
          <ul className="grid sm:grid-cols-2 gap-3">
            {SUGGESTED_EMBEDDING_MODELS.map(({ name, text, size, url }) => (
              <li key={url} className="p-4 rounded-xl border border-surface-200 dark:border-surface-700 flex flex-col gap-2">
                <p className="font-medium text-surface-900 dark:text-white">{name}</p>
                <p className="text-sm text-surface-500 flex-1">{text}</p>
                <a href={url} target="_blank" rel="noopener noreferrer"
                  className="inline-flex items-center gap-2 text-sm font-medium text-brand-600 dark:text-brand-400 underline">
                  <Download className="w-4 h-4" aria-hidden /> <span>Download <span className="sr-only">{name}, </span>{formatSize(size)}</span>
                </a>
              </li>
            ))}
          </ul>
          <p className="text-sm text-surface-500">From Hugging Face, with the free Apache 2.0 license. Move the file into this folder on the computer that runs SnapLLM. It then appears here by itself.</p>
          <p className="flex items-start gap-2 text-sm"><FolderOpen className="w-4 h-4 mt-0.5 shrink-0 text-surface-500" aria-hidden /><code className="break-all">{folder}</code></p>
        </>
      )}
    </Card>
  );
}

function NewCollection({ models, onClose, onCreated }: { models: string[]; onClose: () => void; onCreated: (id: string) => void }) {
  const [name, setName] = useState('');
  const [model, setModel] = useState(models[0]);
  const [shared, setShared] = useState(false);
  const create = useMutation({
    mutationFn: () => createCollection({ name: name.trim(), embedding_model: model, shared }),
    onSuccess: ({ id }) => onCreated(id),
  });
  return (
    <Modal isOpen onClose={onClose} title="New collection" description="A collection holds documents that belong together."
      footer={<>
        <Button variant="secondary" onClick={onClose}>Cancel</Button>
        <Button type="submit" form="new-collection" isLoading={create.isPending} disabled={!name.trim() || create.isPending}>Create</Button>
      </>}>
      <form id="new-collection" className="space-y-4" onSubmit={(event) => { event.preventDefault(); if (name.trim()) create.mutate(); }}>
        {create.error && <Alert variant="error">{handleApiError(create.error)}</Alert>}
        <Input label="Name" value={name} maxLength={100} autoFocus placeholder="For example: Contracts" onChange={(event) => setName(event.target.value)} />
        {models.length > 1 && (
          <Select label="Model that finds passages" value={model} onChange={(event) => setModel(event.target.value)}
            options={models.map((value) => ({ value, label: value }))} />
        )}
        <Toggle checked={shared} onChange={setShared} label="Share with everybody" description="Everybody who may chat on this server can search the documents. Only you can change them." />
      </form>
    </Modal>
  );
}

interface Upload {
  id: string;
  name: string;
  state: 'waiting' | 'reading' | 'learning' | 'done' | 'failed';
  problem?: string;
}

const STATES: Record<Upload['state'], string> = {
  waiting: 'Waiting', reading: 'Reading the file', learning: 'Making it searchable', done: 'Added', failed: 'Not added',
};

function AddFiles({ collection, onAdded }: { collection: DocumentCollection; onAdded: () => void }) {
  const [uploads, setUploads] = useState<Upload[]>([]);
  // One after the other, so that chats of others do not have to wait for long
  const queue = useRef<Promise<void>>(Promise.resolve());
  const change = (id: string, changes: Partial<Upload>) =>
    setUploads((all) => all.map((upload) => (upload.id === id ? { ...upload, ...changes } : upload)));

  const add = async (id: string, file: File) => {
    try {
      change(id, { state: 'reading' });
      const text = await readDocument(file);
      change(id, { state: 'learning' });
      await addDocument(collection.id, file.name, text);
      change(id, { state: 'done' });
      onAdded();
    } catch (error) {
      change(id, { state: 'failed', problem: error instanceof UnreadableFile ? error.message : handleApiError(error) });
    }
  };
  const { getRootProps, getInputProps, isDragActive, open } = useDropzone({
    noClick: true, noKeyboard: true,
    onDrop: (files) => {
      const added = files.map((file) => ({ file, id: crypto.randomUUID() }));
      setUploads((all) => [...all.filter(({ state }) => state !== 'done'), ...added.map(({ id, file }) => ({ id, name: file.name, state: 'waiting' as const }))]);
      for (const { id, file } of added) queue.current = queue.current.then(() => add(id, file));
    },
  });

  return (
    <div className="space-y-3">
      <div {...getRootProps()} className={clsx('rounded-xl border-2 border-dashed p-6 text-center space-y-3',
        isDragActive ? 'border-brand-500 bg-brand-50 dark:bg-brand-900/20' : 'border-surface-300 dark:border-surface-600')}>
        <input {...getInputProps()} aria-label="Files to add" data-testid="document-files" />
        <p className="text-surface-700 dark:text-surface-300">Drop files here, or choose them from your computer.</p>
        <Button onClick={open}><Upload className="w-4 h-4" aria-hidden /> Choose files</Button>
        <p className="text-sm text-surface-500">PDF, Word (.docx), web pages and text files. A file with the same name is replaced.</p>
      </div>
      {uploads.length > 0 && (
        <ul className="space-y-1" aria-label="Files being added" aria-live="polite">
          {uploads.map(({ id, name, state, problem }) => (
            <li key={id} className="flex items-start gap-2 text-sm">
              {state === 'failed' ? <AlertCircle className="w-4 h-4 mt-0.5 shrink-0 text-error-600 dark:text-error-400" aria-hidden />
                : state === 'done' ? <Check className="w-4 h-4 mt-0.5 shrink-0 text-success-600 dark:text-success-400" aria-hidden />
                  : <Spinner size="sm" className="mt-0.5 shrink-0" />}
              <span className="min-w-0 break-words"><span className="font-medium">{name}</span>{' · '}{STATES[state]}{problem && `: ${problem}`}</span>
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}

function SearchPassages({ id }: { id: string }) {
  const [question, setQuestion] = useState('');
  const search = useMutation({ mutationFn: (text: string) => searchDocuments(id, text) });
  return (
    <Card className="p-5 space-y-3">
      <h2 className="font-semibold text-surface-900 dark:text-white">Find passages</h2>
      <form className="flex flex-wrap items-end gap-3" onSubmit={(event) => { event.preventDefault(); if (question.trim()) search.mutate(question); }}>
        <div className="flex-1 min-w-[14rem]"><Input label="Question or words" value={question} onChange={(event) => setQuestion(event.target.value)} /></div>
        <Button type="submit" variant="secondary" isLoading={search.isPending} disabled={!question.trim() || search.isPending}><Search className="w-4 h-4" aria-hidden /> Search</Button>
      </form>
      {search.error && <Alert variant="error">{handleApiError(search.error)}</Alert>}
      {search.data && <div role="status" aria-label="Passages that were found" className="space-y-2">
        <p className="text-sm text-surface-500">The best passages first. Open one to read it.</p>
        <PassageList passages={search.data} />
      </div>}
    </Card>
  );
}

function Collection({ id, onClose }: { id: string; onClose: () => void }) {
  const navigate = useNavigate();
  const queryClient = useQueryClient();
  const [deleting, setDeleting] = useState<{ id: string; name: string } | 'all' | null>(null);
  const { data: collection, error } = useQuery({ queryKey: ['collections', id], queryFn: () => getCollection(id), retry: false });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['collections'] });
  const share = useMutation({ mutationFn: (shared: boolean) => updateCollection(id, { shared }), onSettled: reload });
  const remove = useMutation({
    mutationFn: async (target: { id: string } | 'all') => {
      if (target === 'all') await deleteCollection(id);
      else await deleteDocument(id, target.id);
    },
    onSuccess: async (_, target) => {
      setDeleting(null);
      if (target === 'all') {
        onClose();
        queryClient.removeQueries({ queryKey: ['collections', id] });
      }
      await reload();
    },
  });

  const documents = collection?.documents ?? [];
  return (
    <div className="space-y-6">
      <Button variant="ghost" size="sm" onClick={onClose}><ArrowLeft className="w-4 h-4" aria-hidden /> All collections</Button>
      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      {!collection && !error && <div className="flex justify-center py-16"><Spinner /></div>}
      {collection && (
        <>
          <div className="flex flex-wrap items-start justify-between gap-4">
            <div className="min-w-0">
              <h2 className="text-xl font-semibold break-words text-surface-900 dark:text-white">{collection.name}</h2>
              <p className="text-sm text-surface-500 break-words">
                {count(collection.document_count, 'document')} · found with {collection.embedding_model}
                {collection.owner_name && ` · from ${collection.owner_name}`}
              </p>
            </div>
            <div className="flex flex-wrap items-center gap-2">
              <Button disabled={documents.length === 0} onClick={() => navigate('/chat', { state: { collection: id } })}>
                <MessageSquare className="w-4 h-4" aria-hidden /> Ask in a chat
              </Button>
              {collection.can_change && <IconButton icon={<Trash2 className="w-4 h-4" />} label={`Delete ${collection.name}`} onClick={() => setDeleting('all')} />}
            </div>
          </div>
          {share.error && <Alert variant="error">{handleApiError(share.error)}</Alert>}
          {collection.can_change && (
            <>
              <Toggle checked={collection.shared} onChange={(shared) => share.mutate(shared)} disabled={share.isPending} label="Share with everybody"
                description="Everybody who may chat on this server can search these documents." />
              <AddFiles collection={collection} onAdded={reload} />
            </>
          )}
          {documents.length > 0 && <SearchPassages id={id} />}
          {documents.length > 0 && (
            <Card className="p-5">
              <h2 className="font-semibold text-surface-900 dark:text-white mb-2">Documents</h2>
              <ul className="divide-y divide-surface-200 dark:divide-surface-700">
                {documents.map((document) => (
                  <li key={document.id} className="py-2 flex items-center gap-3">
                    <FileText className="w-5 h-5 shrink-0 text-surface-500" aria-hidden />
                    <div className="flex-1 min-w-0">
                      <p className="break-words text-surface-900 dark:text-white">{document.name}</p>
                      <p className="text-sm text-surface-500">
                        {kilobytes(document.bytes)} of text · {count(document.passages, 'passage')} · added {new Date(document.created_at * 1000).toLocaleDateString()}
                      </p>
                    </div>
                    {collection.can_change && <IconButton icon={<Trash2 className="w-4 h-4" />} label={`Delete ${document.name}`} onClick={() => setDeleting(document)} />}
                  </li>
                ))}
              </ul>
            </Card>
          )}
          {deleting && (
            <Modal isOpen onClose={() => setDeleting(null)} title={deleting === 'all' ? `Delete ${collection.name}?` : `Delete ${deleting.name}?`}
              footer={<>
                <Button variant="secondary" onClick={() => setDeleting(null)}>Cancel</Button>
                <Button variant="danger" isLoading={remove.isPending} onClick={() => remove.mutate(deleting)}>Delete</Button>
              </>}>
              {remove.error && <Alert variant="error">{handleApiError(remove.error)}</Alert>}
              <p className="text-surface-600 dark:text-surface-300">
                {deleting === 'all' ? `SnapLLM forgets this collection with ${count(collection.document_count, 'document')}.` : 'SnapLLM forgets this document.'}
                {' '}Your own files stay where they are.
              </p>
            </Modal>
          )}
        </>
      )}
    </div>
  );
}

export default function Documents() {
  const [params, setParams] = useSearchParams();
  const queryClient = useQueryClient();
  const [creating, setCreating] = useState(false);
  const { data: models } = useModels();
  const { data, error, isLoading } = useQuery({ queryKey: ['collections'], queryFn: listCollections, retry: false });
  const collections = data?.collections;
  const unreadable = data?.unreadable ?? 0;
  const embedding = (models?.models ?? []).filter((model) => model.status === 'loaded' && isEmbeddingModel(model)).map(({ id }) => id);
  const open = params.get('collection');
  const show = (id: string | null) => setParams(id ? { collection: id } : {});
  const newButton = <Button onClick={() => setCreating(true)} disabled={embedding.length === 0}><Plus className="w-4 h-4" aria-hidden /> New collection</Button>;

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="min-w-64 flex-1 max-w-3xl">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Documents</h1>
          <p className="text-surface-500">
            Add your files and ask questions about them in a <Link to="/chat" className="text-brand-600 dark:text-brand-400 underline">chat</Link>.
            Answers show the passages they are based on. The documents stay on the computer that runs SnapLLM, as long as you use models that run there too.
          </p>
        </div>
        {!open && collections && collections.length > 0 && newButton}
      </div>

      {models && embedding.length === 0 && <GetModel />}
      {open ? <Collection key={open} id={open} onClose={() => show(null)} /> : (
        <>
          {error && <Alert variant="error">{handleApiError(error)}</Alert>}
          {unreadable > 0 && (
            <Alert variant="warning" title={`${count(unreadable, 'collection')} cannot be opened`}>
              The key for these documents is missing, or their files are damaged. If you have a backup from the computer
              they come from, restore the part "Key for documents" on the <Link to="/settings" className="underline">Settings page</Link>.
              Nothing was deleted.
            </Alert>
          )}
          {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}
          {collections?.length === 0 && embedding.length > 0 && (
            <Card>
              <EmptyState icon={<FileSearch className="w-8 h-8" />} title="No documents yet"
                description="Create a collection for documents that belong together, such as contracts or manuals. Then add your files." action={newButton} />
            </Card>
          )}
          {collections && collections.length > 0 && (
            <ul className="grid sm:grid-cols-2 xl:grid-cols-3 gap-4">
              {collections.map((collection) => (
                <li key={collection.id}>
                  <button type="button" onClick={() => show(collection.id)} className="card w-full h-full p-5 text-left hover:border-brand-500 transition-colors">
                    <span className="flex items-center gap-2">
                      <span className="font-semibold break-words min-w-0 text-surface-900 dark:text-white">{collection.name}</span>
                      {collection.shared && <Badge variant="info">Shared</Badge>}
                    </span>
                    <span className="block text-sm text-surface-500 mt-1">
                      {count(collection.document_count, 'document')}{collection.owner_name && ` · from ${collection.owner_name}`}
                    </span>
                  </button>
                </li>
              ))}
            </ul>
          )}
        </>
      )}
      {creating && (
        <NewCollection models={embedding} onClose={() => setCreating(false)} onCreated={(id) => {
          setCreating(false);
          void queryClient.invalidateQueries({ queryKey: ['collections'] });
          show(id);
        }} />
      )}
    </div>
  );
}
