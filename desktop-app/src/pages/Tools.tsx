// ============================================================================
// SnapLLM - Tools
// Tools of other programs (MCP servers), and which of them may be used
// ============================================================================

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Link } from 'react-router-dom';
import { Pencil, Plus, RefreshCw, Trash2, Wrench } from 'lucide-react';
import {
  checkToolServer, chooseTools, deleteToolServer, getApiTransportBaseUrl, handleApiError, listToolServers, saveToolServer,
  type OfferedTool, type ToolServer, type ToolServerSettings,
} from '../lib/api';
import { visible } from '../lib/tools';
import CopyField from '../components/CopyField';
import { Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Spinner, Toggle } from '../components/ui';

const STATES = {
  online: { label: 'Online', variant: 'success' },
  offline: { label: 'Offline', variant: 'error' },
  unknown: { label: 'Not checked yet', variant: 'default' },
  off: { label: 'Switched off', variant: 'default' },
} as const;

export default function Tools() {
  const queryClient = useQueryClient();
  const [editing, setEditing] = useState<ToolServer | 'new' | null>(null);
  const [deleting, setDeleting] = useState<ToolServer | null>(null);
  const { data, error, isLoading } = useQuery({ queryKey: ['toolServers'], queryFn: listToolServers, refetchInterval: 15000 });
  const reload = () => {
    void queryClient.invalidateQueries({ queryKey: ['toolServers'] });
    void queryClient.invalidateQueries({ queryKey: ['tools'] });
  };
  const check = useMutation({ mutationFn: checkToolServer, onSettled: reload });
  const remove = useMutation({ mutationFn: deleteToolServer, onSuccess: () => setDeleting(null), onSettled: reload });
  const servers = data?.tool_servers;
  const address = `${getApiTransportBaseUrl() || window.location.origin}/mcp`;

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="max-w-2xl">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Tools</h1>
          <p className="text-surface-500">
            Let models work with your files, calendars or databases. Connect an MCP server and choose which of its tools
            may be used. In Chat, you decide about each call.
          </p>
        </div>
        <Button onClick={() => setEditing('new')} disabled={!servers}>
          <Plus className="w-4 h-4" />
          Connect tools
        </Button>
      </div>

      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      {check.error && <Alert variant="error">{handleApiError(check.error)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {servers?.length === 0 && (
        <Card>
          <EmptyState
            icon={<Wrench className="w-8 h-8" />}
            title="No tools yet"
            description="You need the address of an MCP server that uses HTTP. Nothing can be used before you allow it."
          />
        </Card>
      )}

      {servers?.map((server) => (
        <Card key={server.name} className="p-5" data-testid={`tool-server-${server.name}`}>
          <div className="flex items-start justify-between gap-4">
            <div className="min-w-0">
              <div className="flex flex-wrap items-center gap-2">
                <h2 className="font-semibold text-surface-900 dark:text-white break-all">{server.name}</h2>
                <Badge variant={STATES[server.state].variant}>{STATES[server.state].label}</Badge>
                {server.internet && <Badge variant="info">Internet</Badge>}
              </div>
              <p className="text-sm text-surface-500 break-all">{server.url}</p>
            </div>
            <div className="flex items-center gap-2 flex-shrink-0">
              <IconButton icon={<RefreshCw className="w-4 h-4" />} label={`Check ${server.name}`}
                disabled={!server.enabled || check.isPending} onClick={() => check.mutate(server.name)} />
              <IconButton icon={<Pencil className="w-4 h-4" />} label={`Edit ${server.name}`} onClick={() => setEditing(server)} />
              <IconButton icon={<Trash2 className="w-4 h-4" />} label={`Delete ${server.name}`}
                onClick={() => { remove.reset(); setDeleting(server); }} />
            </div>
          </div>
          {server.error && server.enabled && <Alert variant="warning" className="mt-4">{server.error}</Alert>}
          {server.tools.length > 0 && <ToolList server={server} onChanged={reload} />}
          {server.state === 'online' && server.tools.length === 0 && <p className="mt-4 text-sm text-surface-500">It has no tools.</p>}
        </Card>
      ))}

      {servers && servers.length > 0 && (
        <Card className="p-5 space-y-3">
          <h2 className="font-semibold text-surface-900 dark:text-white">Use them in other programs</h2>
          <p className="text-sm text-surface-500">
            Programs such as Claude Code get all allowed tools from one address, with an{' '}
            <Link to="/keys" className="text-brand-600 dark:text-brand-400 underline">API key</Link> that may use them.
            These programs decide themselves whether they ask before a call.
          </p>
          <CopyField label="Address for MCP" value={address} />
          <CopyField label="Command for Claude Code" value={`claude mcp add --transport http snapllm ${address} --header "Authorization: Bearer YOUR_KEY"`} />
        </Card>
      )}

      {editing && (
        <ToolServerForm
          server={editing === 'new' ? null : editing}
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
            <Button variant="danger" isLoading={remove.isPending} onClick={() => deleting && remove.mutate(deleting.name)}>Delete tools</Button>
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-400">
          SnapLLM forgets the address, the key and which tools were allowed. Nothing changes on the server itself.
        </p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </div>
  );
}

const needsMore = ({ allowed_before, parameters }: OfferedTool) =>
  allowed_before !== null && JSON.stringify(allowed_before.parameters) !== JSON.stringify(parameters);

function ToolList({ server, onChanged }: { server: ToolServer; onChanged: () => void }) {
  const choose = useMutation({
    mutationFn: ({ allow, forbid }: { allow: OfferedTool[]; forbid: string[] }) => chooseTools(server.name, allow, forbid),
    onSettled: onChanged,
  });
  const allowed = server.tools.filter(({ state }) => state === 'allowed').length;
  const fresh = server.tools.filter(({ state }) => state === 'new');
  const set = (tool: OfferedTool, on: boolean) => choose.mutate(on ? { allow: [tool], forbid: [] } : { allow: [], forbid: [tool.name] });

  return (
    <div className="mt-4">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <p className="text-sm text-surface-500">{allowed} of {server.tools.length} tools allowed</p>
        {fresh.length > 1 && (
          <Button size="sm" variant="secondary" disabled={choose.isPending} onClick={() => choose.mutate({ allow: fresh, forbid: [] })}>
            Allow {fresh.length} new tools
          </Button>
        )}
      </div>
      {choose.error && <Alert variant="error" className="mt-2">{handleApiError(choose.error)}</Alert>}
      <ul className="mt-2 divide-y divide-surface-100 dark:divide-surface-800" aria-label={`Tools of ${server.name}`}>
        {server.tools.map((tool, i) => (
          <li key={`${tool.name}-${i}`} className="py-3 flex items-start justify-between gap-4">
            <div className="min-w-0 text-sm">
              <div className="flex flex-wrap items-center gap-2">
                <span className="font-medium text-surface-900 dark:text-white break-all">{visible(tool.name)}</span>
                {tool.state === 'changed' && <Badge variant="warning">Changed, so it is paused</Badge>}
                {tool.state === 'missing' && <Badge variant="warning">No longer offered</Badge>}
                {tool.state === 'unusable' && <Badge>Cannot be used</Badge>}
              </div>
              {tool.allowed_before && (
                <div className="mt-1 text-surface-500">
                  <p className="font-medium">You allowed</p>
                  <p className="whitespace-pre-wrap break-words">{visible(tool.allowed_before.description) || 'No description'}</p>
                  <p className="font-medium mt-2">Now it says</p>
                </div>
              )}
              <p className="text-surface-500 whitespace-pre-wrap break-words max-h-40 overflow-y-auto">{tool.problem ?? (visible(tool.description) || 'No description')}</p>
              {tool.parameters && tool.state !== 'unusable' && (
                <details className="mt-1" open={needsMore(tool)}>
                  <summary className="cursor-pointer text-surface-500">{needsMore(tool) ? 'What it needs has changed' : 'What it needs. Models read this too'}</summary>
                  {tool.allowed_before && (
                    <pre tabIndex={0} aria-label="Before" className="mt-1 max-h-48 overflow-auto text-xs whitespace-pre-wrap break-words text-surface-500">{visible(`Before: ${JSON.stringify(tool.allowed_before.parameters, null, 2)}`)}</pre>
                  )}
                  <pre tabIndex={0} aria-label="What it needs" className="mt-1 max-h-48 overflow-auto text-xs whitespace-pre-wrap break-words text-surface-700 dark:text-surface-300">{visible(JSON.stringify(tool.parameters, null, 2))}</pre>
                </details>
              )}
            </div>
            {tool.state === 'changed' ? (
              <div className="flex flex-col gap-2 flex-shrink-0">
                <Button size="sm" disabled={choose.isPending} onClick={() => set(tool, true)}>Allow again</Button>
                <Button size="sm" variant="secondary" disabled={choose.isPending} onClick={() => set(tool, false)}>Do not allow</Button>
              </div>
            ) : tool.state !== 'unusable' && (
              <Toggle
                checked={tool.state !== 'new'}
                onChange={(on) => set(tool, on)}
                disabled={choose.isPending}
                ariaLabel={`Allow ${tool.name}`}
              />
            )}
          </li>
        ))}
      </ul>
    </div>
  );
}

function ToolServerForm({ server, httpsSupported, onClose, onSaved }: {
  server: ToolServer | null;
  httpsSupported: boolean;
  onClose: () => void;
  onSaved: () => void;
}) {
  const [name, setName] = useState(server?.name ?? '');
  const [url, setUrl] = useState(server?.url ?? '');
  const [apiKey, setApiKey] = useState('');
  const [removeKey, setRemoveKey] = useState(false);
  const [internet, setInternet] = useState(server?.internet ?? false);
  const [enabled, setEnabled] = useState(server?.enabled ?? true);
  const save = useMutation({
    mutationFn: () => {
      const settings: ToolServerSettings = { name: name.trim(), url: url.trim(), enabled, internet };
      if (apiKey.trim() || removeKey) settings.api_key = removeKey ? '' : apiKey.trim();
      return saveToolServer(settings, server?.name);
    },
    onSuccess: onSaved,
  });
  const nameError = name.trim() && !/^[A-Za-z0-9-]+$/.test(name.trim()) ? 'Use only letters, digits and dashes' : undefined;
  const urlError = url.trim().startsWith('https://') && !httpsSupported ? 'This build of SnapLLM cannot use https:// addresses' : undefined;
  const moved = server !== null && url.trim() !== server.url;
  const renamed = server !== null && name.trim() !== server.name;
  const invalid = !name.trim() || !url.trim() || nameError !== undefined || urlError !== undefined;

  return (
    <Modal
      isOpen
      onClose={onClose}
      title={server ? `Edit ${server.name}` : 'Connect tools'}
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="tool-server-form" disabled={invalid} isLoading={save.isPending}>{server ? 'Save' : 'Connect'}</Button>
        </>
      )}
    >
      <form id="tool-server-form" className="space-y-5" onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}>
        <Input label="Name" value={name} onChange={(e) => setName(e.target.value)} placeholder="e.g. files" maxLength={32} error={nameError} autoFocus
          hint={renamed ? 'API keys and teams that may use these tools need the new name.' : 'Models see it in front of the names of the tools.'} />
        <Input label="Address" value={url} onChange={(e) => setUrl(e.target.value)} placeholder="http://127.0.0.1:8080/mcp" error={urlError} spellCheck={false}
          hint={moved ? 'With another address, you have to allow all tools again.' : 'The full address of the MCP server, often with /mcp at the end.'} />
        <Input label="API key" type="password" value={apiKey} onChange={(e) => setApiKey(e.target.value)} disabled={removeKey} autoComplete="off"
          placeholder={server?.has_api_key ? 'Leave empty to keep the saved key' : 'Only if the server asks for one'} />
        {server?.has_api_key && <Toggle checked={removeKey} onChange={setRemoveKey} label="Remove the saved key" />}
        <Toggle checked={internet} onChange={setInternet} label="This server is on the internet"
          description="When off, SnapLLM only connects to this computer and private networks." />
        <Toggle checked={enabled} onChange={setEnabled} label="Use these tools" description="Switch it off to keep the settings without using the tools." />
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}
