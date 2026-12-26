// ============================================================================
// SnapLLM - Servers
// Models on other computers or in other programs: vLLM, SGLang, Ollama, SnapLLM
// ============================================================================

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Network, Pencil, Plus, RefreshCw, Trash2 } from 'lucide-react';
import {
  checkServer, deleteServer, handleApiError, listServers, saveServer,
  type RemoteServer, type RemoteServerSettings,
} from '../lib/api';
import {
  Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Spinner, Toggle,
} from '../components/ui';

const PROGRAMS = [
  { title: 'vLLM', name: 'vllm', port: 8000, text: 'Fast answers for many people at once, on NVIDIA and AMD cards' },
  { title: 'SGLang', name: 'sglang', port: 30000, text: 'Fast when many chats start with the same text' },
  { title: 'Ollama', name: 'ollama', port: 11434, text: 'Models that you already have in Ollama' },
  { title: 'Another SnapLLM', name: 'office', port: 6930, text: 'Use the models of a second computer' },
];

const STATES = {
  online: { label: 'Online', variant: 'success' },
  offline: { label: 'Offline', variant: 'error' },
  checking: { label: 'Checking', variant: 'default' },
  off: { label: 'Switched off', variant: 'default' },
} as const;

const SHOWN_MODELS = 12;

type Editing = { server: RemoteServer | null; name: string; url: string };

export default function Servers() {
  const queryClient = useQueryClient();
  const [editing, setEditing] = useState<Editing | null>(null);
  const [deleting, setDeleting] = useState<RemoteServer | null>(null);

  const { data, error, isLoading } = useQuery({
    queryKey: ['servers'],
    queryFn: listServers,
    refetchInterval: 10000,
  });
  const reload = () => {
    void queryClient.invalidateQueries({ queryKey: ['servers'] });
    void queryClient.invalidateQueries({ queryKey: ['models'] });
  };
  const check = useMutation({ mutationFn: checkServer, onSettled: reload });
  const remove = useMutation({
    mutationFn: deleteServer,
    onSuccess: () => setDeleting(null),
    onSettled: reload,
  });

  const servers = data?.servers;

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="max-w-2xl">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Servers</h1>
          <p className="text-surface-500">
            Connect other programs that run models, here or on another computer. Their models appear
            next to your own in Chat, Routes and API keys.
          </p>
        </div>
        <Button onClick={() => setEditing({ server: null, name: '', url: '' })} disabled={!servers}>
          <Plus className="w-4 h-4" />
          Connect server
        </Button>
      </div>

      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      {check.error && <Alert variant="error">{handleApiError(check.error)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {servers?.length === 0 && (
        <Card>
          <EmptyState
            icon={<Network className="w-8 h-8" />}
            title="No servers yet"
            description="Choose the program you use below. SnapLLM works without any, too."
          />
        </Card>
      )}

      {servers?.map((server) => (
        <Card key={server.name} className="p-5" data-testid={`server-${server.name}`}>
          <div className="flex items-start justify-between gap-4">
            <div className="min-w-0">
              <div className="flex flex-wrap items-center gap-2">
                <h2 className="font-semibold text-surface-900 dark:text-white break-all">{server.name}</h2>
                <Badge variant={STATES[server.state].variant}>{STATES[server.state].label}</Badge>
                {server.enabled && server.paused_seconds > 0 && <Badge variant="warning">Paused</Badge>}
              </div>
              <p className="text-sm text-surface-500 break-all">
                {server.url}
                {server.state === 'online' && ` · answers in ${Math.max(1, Math.round(server.latency_ms))} ms`}
                {server.state === 'online' && ` · ${server.active_chats} of ${server.parallel} chats`}
              </p>
            </div>
            <div className="flex items-center gap-2 flex-shrink-0">
              <IconButton
                icon={<RefreshCw className="w-4 h-4" />}
                label={`Check ${server.name}`}
                disabled={!server.enabled || check.isPending}
                onClick={() => check.mutate(server.name)}
              />
              <IconButton
                icon={<Pencil className="w-4 h-4" />}
                label={`Edit ${server.name}`}
                onClick={() => setEditing({ server, name: server.name, url: server.url })}
              />
              <IconButton
                icon={<Trash2 className="w-4 h-4" />}
                label={`Delete ${server.name}`}
                onClick={() => { remove.reset(); setDeleting(server); }}
              />
            </div>
          </div>
          {server.state === 'offline' && server.error && (
            <Alert variant="warning" className="mt-4">{server.error}</Alert>
          )}
          {server.enabled && server.paused_seconds > 0 && (
            <Alert variant="warning" className="mt-4">
              Routes use other servers for {server.paused_seconds} s, because it {server.pause_reason}
            </Alert>
          )}
          {server.state === 'online' && (
            server.models.length === 0
              ? <p className="mt-4 text-sm text-surface-500">It has no models yet.</p>
              : (
                <ul className="mt-4 flex flex-wrap gap-2" aria-label={`Models of ${server.name}`}>
                  {server.models.slice(0, SHOWN_MODELS).map((model) => (
                    <li key={model} className="break-all"><Badge>{model}</Badge></li>
                  ))}
                  {server.models.length > SHOWN_MODELS && (
                    <li className="text-sm text-surface-500">and {server.models.length - SHOWN_MODELS} more</li>
                  )}
                </ul>
              )
          )}
        </Card>
      ))}

      {servers && (
        <section aria-label="Programs" className="space-y-3">
          <h2 className="text-sm font-medium text-surface-500">Programs you can connect</h2>
          <div className="grid grid-cols-1 md:grid-cols-2 xl:grid-cols-4 gap-4">
            {PROGRAMS.map(({ title, name, port, text }) => (
              <button
                key={name}
                type="button"
                onClick={() => setEditing({ server: null, name, url: `http://localhost:${port}` })}
                className="card p-4 flex flex-col justify-start text-left hover:border-brand-400 dark:hover:border-brand-500"
              >
                <span className="block font-medium text-surface-900 dark:text-white">{title}</span>
                <span className="block text-sm text-surface-500 mt-1">{text}</span>
              </button>
            ))}
          </div>
        </section>
      )}

      {editing && (
        <ServerForm
          {...editing}
          httpsSupported={data?.https_supported ?? false}
          onClose={() => setEditing(null)}
          onSaved={() => { setEditing(null); reload(); }}
        />
      )}

      <Modal
        isOpen={deleting !== null}
        onClose={() => setDeleting(null)}
        title={`Delete ${deleting?.name}?`}
        footer={(
          <>
            <Button variant="secondary" onClick={() => setDeleting(null)}>Cancel</Button>
            <Button
              variant="danger"
              isLoading={remove.isPending}
              onClick={() => deleting && remove.mutate(deleting.name)}
            >
              Delete server
            </Button>
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-400">
          SnapLLM forgets the address and the key. Routes skip its models. Nothing changes on the server itself.
        </p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </div>
  );
}

function ServerForm({ server, name: initialName, url: initialUrl, httpsSupported, onClose, onSaved }: Editing & {
  httpsSupported: boolean;
  onClose: () => void;
  onSaved: () => void;
}) {
  const [name, setName] = useState(initialName);
  const [url, setUrl] = useState(initialUrl);
  const [apiKey, setApiKey] = useState('');
  const [removeKey, setRemoveKey] = useState(false);
  const [enabled, setEnabled] = useState(server?.enabled ?? true);
  const [parallel, setParallel] = useState(String(server?.parallel ?? 8));

  const save = useMutation({
    mutationFn: () => {
      const settings: RemoteServerSettings = { name: name.trim(), url: url.trim(), enabled, parallel: Number(parallel) };
      if (apiKey.trim() || removeKey) settings.api_key = removeKey ? '' : apiKey.trim();
      return saveServer(settings, server?.name);
    },
    onSuccess: onSaved,
  });

  const trimmed = name.trim();
  const nameError = trimmed && !/^[\w.-]+$/.test(trimmed)
    ? 'Use only letters, digits, dots, dashes and underscores' : undefined;
  const address = url.trim();
  const urlError = address.startsWith('https://') && !httpsSupported
    ? 'This build of SnapLLM cannot use https:// addresses' : undefined;
  const renamed = server !== null && trimmed !== server.name;
  const parallelError = /^\d{1,4}$/.test(parallel) && Number(parallel) >= 1 && Number(parallel) <= 1000
    ? undefined : 'Use a whole number from 1 to 1000';
  const invalid = !trimmed || !address || [nameError, urlError, parallelError].some((error) => error !== undefined);

  return (
    <Modal
      isOpen
      onClose={onClose}
      title={server ? `Edit ${server.name}` : 'Connect a server'}
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="server-form" disabled={invalid} isLoading={save.isPending}>
            {server ? 'Save' : 'Connect'}
          </Button>
        </>
      )}
    >
      <form
        id="server-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}
      >
        <Input
          label="Name"
          value={name}
          onChange={(e) => setName(e.target.value)}
          placeholder="e.g. gpu-box"
          hint={renamed
            ? 'Its models get a new name too. Change it in routes and API keys that use them.'
            : `Its models are called ${nameError || !trimmed ? 'gpu-box' : trimmed}/model-name`}
          error={nameError}
          maxLength={64}
          autoFocus
        />
        <Input
          label="Address"
          value={url}
          onChange={(e) => setUrl(e.target.value)}
          placeholder="http://192.168.1.20:8000"
          hint="Chats are sent to this address. On http:// they are not encrypted, so SnapLLM allows it only on this computer and in private networks."
          error={urlError}
          spellCheck={false}
        />
        <Input
          label="API key"
          type="password"
          value={apiKey}
          onChange={(e) => setApiKey(e.target.value)}
          placeholder={server?.has_api_key ? 'Leave empty to keep the saved key' : 'Only if the server asks for one'}
          disabled={removeKey}
          autoComplete="off"
        />
        {server?.has_api_key && (
          <Toggle checked={removeKey} onChange={setRemoveKey} label="Remove the saved key" />
        )}
        <Input
          label="Chats at the same time"
          type="number"
          min={1}
          max={1000}
          value={parallel}
          onChange={(e) => setParallel(e.target.value)}
          hint="Routes that share chats give a server with a higher number more of them. 8 suits one graphics card."
          error={parallelError}
        />
        <Toggle
          checked={enabled}
          onChange={setEnabled}
          label="Use this server"
          description="Switch it off to keep the settings without using its models."
        />
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}
