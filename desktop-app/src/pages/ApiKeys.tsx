// ============================================================================
// SnapLLM - API Keys
// A key with its own models and limits for each person or app
// ============================================================================

import { useState } from 'react';
import { Link } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { KeyRound, Pencil, Plus, RefreshCw, Trash2 } from 'lucide-react';
import {
  createApiKey, deleteApiKey, getApiBaseUrl, handleApiError, listApiKeys, listTeams, renewApiKey, updateApiKey,
  type ApiKeySettings, type NamedApiKey, type Role, type Team,
} from '../lib/api';
import { ROLES, roleTitle } from '../lib/roles';
import { NO_LIMITS, draftOf, isValid, limitsOf, toolsText } from '../lib/limits';
import { expiresSoon, expiryOf, isExpiryValid, networksOf, timeLeft, type ExpiryDraft } from '../lib/keyAccess';
import CopyField from '../components/CopyField';
import ExpiryField from '../components/ExpiryField';
import LimitFields from '../components/LimitFields';
import Meter from '../components/Meter';
import TeamSelect from '../components/TeamSelect';
import {
  Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Select, Spinner, Textarea, Toggle,
} from '../components/ui';

export default function ApiKeys() {
  const queryClient = useQueryClient();
  const [editing, setEditing] = useState<NamedApiKey | 'new' | null>(null);
  const [created, setCreated] = useState<{ name: string; secret: string } | null>(null);
  const [deleting, setDeleting] = useState<NamedApiKey | null>(null);
  const [renewing, setRenewing] = useState<NamedApiKey | null>(null);

  const { data, error, isLoading } = useQuery({
    queryKey: ['apiKeys'],
    queryFn: listApiKeys,
    refetchInterval: 10000,
  });
  const { data: teams } = useQuery({ queryKey: ['teams'], queryFn: listTeams, refetchInterval: 10000 });
  const reload = () => {
    void queryClient.invalidateQueries({ queryKey: ['teams'] });
    return queryClient.invalidateQueries({ queryKey: ['apiKeys'] });
  };

  const toggle = useMutation({
    mutationFn: ({ id, enabled }: { id: string; enabled: boolean }) => updateApiKey(id, { enabled }),
    onSettled: reload,
  });
  const stopOld = useMutation({
    mutationFn: (id: string) => updateApiKey(id, { stop_old_key: true }),
    onSettled: reload,
  });
  const remove = useMutation({
    mutationFn: deleteApiKey,
    onSuccess: () => setDeleting(null),
    onSettled: reload,
  });

  const keys = data?.keys ?? [];
  const now = Date.now() / 1000;  // The list is fetched again every 10 seconds
  const newKeyButton = (
    <Button onClick={() => setEditing('new')} disabled={!data}>
      <Plus className="w-4 h-4" />
      New key
    </Button>
  );

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="min-w-64 flex-1">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">API Keys</h1>
          <p className="text-surface-500">
            Give each person or app its own key. The role decides what a key can do. The admin key is in{' '}
            <Link to="/settings" className="text-brand-600 dark:text-brand-400 underline">Server Settings</Link>.
          </p>
        </div>
        {keys.length > 0 && newKeyButton}
      </div>

      {data && !data.key_required && (
        <Alert title="Limits are voluntary on this server">
          SnapLLM accepts connections only from this computer and has no admin key, so a program
          here can leave out its key and has full access. Limits apply to programs that send
          their key.
        </Alert>
      )}
      {(error || toggle.error || stopOld.error) && (
        <Alert variant="error">{handleApiError(error ?? toggle.error ?? stopOld.error)}</Alert>
      )}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {data && keys.length === 0 && (
        <Card>
          <EmptyState
            icon={<KeyRound className="w-8 h-8" />}
            title="No API keys yet"
            description="Create one to see what an app uses, and to limit its models and tokens."
            action={newKeyButton}
          />
        </Card>
      )}

      {keys.map((key) => {
        const team = teams?.find(({ id }) => id === key.team);
        return <Card key={key.id} className="p-5" data-testid={`key-${key.name}`}>
          <div className="flex flex-wrap items-start justify-between gap-4">
            <div className="min-w-0">
              <div className="flex flex-wrap items-center gap-2">
                <h2 className="font-semibold text-surface-900 dark:text-white truncate">{key.name}</h2>
                {key.role !== 'user' && <Badge variant={key.role === 'admin' ? 'warning' : 'info'}>{roleTitle(key.role)}</Badge>}
                {!key.enabled && <Badge variant="warning">Off</Badge>}
                {key.expired && <Badge variant="error">Expired</Badge>}
                {key.expires_at && !key.expired && expiresSoon(key.expires_at, now) && (
                  <Badge variant="warning">Expires in {timeLeft(key.expires_at, now)}</Badge>
                )}
                {team && <Badge>{team.name}</Badge>}
                {team && !team.enabled && key.role !== 'admin' && <Badge variant="warning">Team paused</Badge>}
                {team?.enabled && key.role !== 'admin' && tokensUsedUp(team) && <Badge variant="error">Team limit reached</Badge>}
                {key.team && teams && !team && <Badge variant="error">Team is missing</Badge>}
              </div>
              <p className="text-sm text-surface-500">
                <span className="font-mono">snapllm_…{key.hint}</span>
                {' · '}
                {key.last_used_at
                  ? `last used ${new Date(key.last_used_at * 1000).toLocaleString()}`
                  : 'not used yet'}
                {key.expires_at && ` · ${key.expired ? 'expired' : 'expires'} ${new Date(key.expires_at * 1000).toLocaleDateString(undefined, { dateStyle: 'medium' })}`}
              </p>
              {key.old_key && <p className="text-sm text-surface-500 mt-1">
                The old key <span className="font-mono">…{key.old_key.hint}</span> still works for {timeLeft(key.old_key.works_until, now)}.{' '}
                <button
                  type="button"
                  className="text-brand-600 dark:text-brand-400 underline"
                  onClick={() => stopOld.mutate(key.id)}
                  disabled={stopOld.isPending}
                >
                  Stop it now
                </button>
              </p>}
              {key.allowed_networks && key.allowed_networks.length > 0 && <p className="text-sm text-surface-500 mt-1 break-words">
                Only from: {key.allowed_networks.join(', ')}
              </p>}
              {usesModels(key.role) && <p className="text-sm text-surface-500 mt-1 break-words">
                {key.allowed_models.length ? `Models: ${key.allowed_models.join(', ')}`
                  : team?.allowed_models.length ? `Models of the team: ${team.allowed_models.join(', ')}` : 'All models'}
                {key.requests_per_minute > 0 && ` · ${key.requests_per_minute.toLocaleString()} requests per minute`}
                {key.allow_cloud && (team && !team.allow_cloud
                  ? ' · the team may not use cloud providers' : ' · may use cloud providers')}
                {toolsText(key)}
              </p>}
            </div>
            <div className="flex items-center gap-2">
              <span title={key.enabled ? 'Turn off' : 'Turn on'}>
                <Toggle
                  checked={key.enabled}
                  onChange={(enabled) => toggle.mutate({ id: key.id, enabled })}
                  disabled={toggle.isPending}
                  ariaLabel={`${key.name} is on`}
                />
              </span>
              <IconButton icon={<Pencil className="w-4 h-4" />} label={`Edit ${key.name}`} onClick={() => setEditing(key)} />
              <IconButton icon={<RefreshCw className="w-4 h-4" />} label={`Renew ${key.name}`} onClick={() => setRenewing(key)} />
              <IconButton
                icon={<Trash2 className="w-4 h-4" />}
                label={`Delete ${key.name}`}
                onClick={() => { remove.reset(); setDeleting(key); }}
              />
            </div>
          </div>
          {key.role !== 'viewer' && <div className="grid grid-cols-1 sm:grid-cols-2 gap-6 mt-4">
            <Meter label="Tokens today" used={key.today.total_tokens} limit={key.role === 'admin' ? 0 : key.tokens_per_day} />
            <Meter label="Tokens this month" used={key.this_month.total_tokens} limit={key.role === 'admin' ? 0 : key.tokens_per_month} />
            {key.allow_cloud && key.role !== 'admin' && (
              <Meter label="Cloud cost this month" used={key.this_month.cost} limit={key.cost_per_month} money />
            )}
          </div>}
        </Card>;
      })}

      {editing && (
        <KeyForm
          apiKey={editing === 'new' ? null : editing}
          address={data?.your_address ?? null}
          onClose={() => setEditing(null)}
          onSaved={(secret, name) => {
            setEditing(null);
            if (secret) setCreated({ name, secret });
            void reload();
          }}
        />
      )}
      {renewing && (
        <RenewDialog
          apiKey={renewing}
          onClose={() => setRenewing(null)}
          onRenewed={(secret) => {
            setRenewing(null);
            setCreated({ name: renewing.name, secret });
            void reload();
          }}
        />
      )}
      {created && <SecretDialog {...created} onClose={() => setCreated(null)} />}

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
              onClick={() => deleting && remove.mutate(deleting.id)}
            >
              Delete key
            </Button>
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-400">
          Apps that use this key stop working at once, and it cannot be restored. Its past usage
          stays on the Usage page. To pause a key, turn it off instead. If somebody else may
          have it, renew it and stop the old key.
        </p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </div>
  );
}

const tokensUsedUp = (team: Team): boolean =>
  (team.tokens_per_day > 0 && team.today.total_tokens >= team.tokens_per_day) ||
  (team.tokens_per_month > 0 && team.this_month.total_tokens >= team.tokens_per_month);

/** Whether the models, limits and cloud permission of a key mean anything */
const usesModels = (role: Role) => role === 'user' || role === 'operator';

// ----------------------------------------------------------------------------
// Create and edit
// ----------------------------------------------------------------------------

/** What nobody changes here is not sent, since somebody else may have changed it meanwhile */
const expiryDraft = (key: NamedApiKey | null): ExpiryDraft => ({ choice: key && !key.expired ? 'keep' : 'never', date: '' });

function KeyForm({ apiKey, address, onClose, onSaved }: {
  apiKey: NamedApiKey | null;
  /** Of this browser, to suggest it */
  address: string | null;
  onClose: () => void;
  onSaved: (secret: string | null, name: string) => void;
}) {
  const [name, setName] = useState(apiKey?.name ?? '');
  const [role, setRole] = useState<Role>(apiKey?.role ?? 'user');
  const limited = usesModels(role);
  const [draft, setDraft] = useState(() => draftOf(apiKey));
  const [team, setTeam] = useState(apiKey?.team ?? null);
  const [now] = useState(() => Math.floor(Date.now() / 1000));
  const expired = apiKey?.expired === true;
  const [expiry, setExpiry] = useState(() => expiryDraft(apiKey));
  const [everywhere, setEverywhere] = useState(!apiKey?.allowed_networks?.length);
  const [networks, setNetworks] = useState(apiKey?.allowed_networks?.join('\n') ?? '');

  const chosenNetworks = everywhere ? [] : networksOf(networks);
  const networksChanged = !apiKey || chosenNetworks.join() !== (apiKey.allowed_networks ?? []).join();

  const save = useMutation({
    mutationFn: async () => {
      const settings: ApiKeySettings = {
        name: name.trim(),
        role,
        team,
        ...(limited ? limitsOf(draft) : NO_LIMITS),
        ...(networksChanged ? { allowed_networks: chosenNetworks } : {}),
        // An expired key gets a new end by renewing it, so that nobody revives an old one by accident
        ...(expired ? {} : { expires_at: expiryOf(expiry, now) }),
      };
      if (!apiKey) return (await createApiKey(settings)).api_key;
      await updateApiKey(apiKey.id, settings);
      return null;
    },
    onSuccess: (secret) => onSaved(secret, name.trim()),
  });

  const invalid = !name.trim() || (limited && !isValid(draft)) || (!expired && !isExpiryValid(expiry, now)) ||
    (!everywhere && networksOf(networks).length === 0);

  return (
    <Modal
      isOpen
      onClose={onClose}
      title={apiKey ? `Edit ${apiKey.name}` : 'New API key'}
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="key-form" disabled={invalid} isLoading={save.isPending}>
            {apiKey ? 'Save' : 'Create key'}
          </Button>
        </>
      )}
    >
      <form
        id="key-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}
      >
        <Input
          label="Name"
          value={name}
          onChange={(e) => setName(e.target.value)}
          placeholder="e.g. Website chatbot"
          maxLength={100}
          autoFocus
        />

        <fieldset className="space-y-2">
          <legend className="label">Role</legend>
          {ROLES.map(({ value, title, text }) => (
            <label key={value} className="flex items-start gap-2 text-sm text-surface-700 dark:text-surface-300">
              <input type="radio" name="role" className="mt-1" checked={role === value} onChange={() => setRole(value)} />
              <span>
                <span className="font-medium text-surface-900 dark:text-surface-100">{title}</span>
                <span className="block text-surface-500">{text}</span>
              </span>
            </label>
          ))}
        </fieldset>

        <TeamSelect
          label="Team"
          value={team}
          onChange={setTeam}
          hint={role === 'admin' ? 'Usage counts for the team, but admins have no limits.' : 'The key shares the limits and budget of its team.'}
        />

        {limited && <LimitFields draft={draft} onChange={setDraft} subject="chats with this key" />}

        {expired
          ? <Alert>This key has expired. Close this window and renew the key to use it again.</Alert>
          : <ExpiryField draft={expiry} onChange={setExpiry} current={apiKey ? apiKey.expires_at ?? null : undefined} now={now} />}

        <fieldset className="space-y-2">
          <legend className="label">Works from</legend>
          {[true, false].map((all) => (
            <label key={String(all)} className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
              <input type="radio" name="networks" checked={everywhere === all} onChange={() => setEverywhere(all)} />
              {all ? 'Everywhere' : 'Some addresses'}
            </label>
          ))}
          {!everywhere && (
            <div className="pl-6 space-y-2">
              <Textarea
                aria-label="Allowed addresses"
                rows={3}
                value={networks}
                onChange={(event) => setNetworks(event.target.value)}
                placeholder={'192.168.1.20\n10.0.0.0/8'}
                hint="One address or network on each line."
              />
              {address
                ? !networksOf(networks).includes(address) && (
                  <Button size="sm" variant="secondary" onClick={() => setNetworks([...networksOf(networks), address].join('\n'))}>
                    Add this computer ({address})
                  </Button>
                )
                : (
                  <Alert variant="warning">
                    A proxy hides where requests come from, so SnapLLM would refuse this key. Start SnapLLM
                    with <code>--trusted-proxy</code> and the address of the proxy first.
                  </Alert>
                )}
            </div>
          )}
        </fieldset>
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}

const OLD_KEY_TIMES = [
  { value: '0', label: 'Stop it now' },
  { value: '3600', label: 'Keep it for 1 hour' },
  { value: '86400', label: 'Keep it for 1 day' },
  { value: '604800', label: 'Keep it for 7 days' },
  { value: '2592000', label: 'Keep it for 30 days' },
];

function RenewDialog({ apiKey, onClose, onRenewed }: {
  apiKey: NamedApiKey;
  onClose: () => void;
  onRenewed: (secret: string) => void;
}) {
  const [now] = useState(() => Math.floor(Date.now() / 1000));
  const [keepOld, setKeepOld] = useState('');
  // With only a few days left, the same end would hardly help
  const soon = !!apiKey.expires_at && expiresSoon(apiKey.expires_at, now);
  const [expiry, setExpiry] = useState<ExpiryDraft>(() => (soon ? { choice: '90', date: '' } : expiryDraft(apiKey)));
  const renew = useMutation({
    mutationFn: () => renewApiKey(apiKey.id, {
      keep_old_seconds: apiKey.expired ? 0 : Number(keepOld),
      expires_at: expiryOf(expiry, now),
    }),
    onSuccess: ({ api_key }) => onRenewed(api_key),
  });
  return (
    <Modal
      isOpen
      onClose={onClose}
      title={`Renew ${apiKey.name}?`}
      description="You get a new key with the same name, limits and usage."
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button onClick={() => renew.mutate()} disabled={!isExpiryValid(expiry, now) || (!apiKey.expired && !keepOld)} isLoading={renew.isPending}>Renew key</Button>
        </>
      )}
    >
      <div className="space-y-5">
        {apiKey.expired
          ? <p className="text-surface-600 dark:text-surface-400">The old key has expired and stays unusable.</p>
          : (
            <Select
              label="Old key"
              options={OLD_KEY_TIMES}
              placeholder="Choose…"
              value={keepOld}
              onChange={(event) => setKeepOld(event.target.value)}
              hint={!keepOld ? 'Stop it now if somebody else may have it.' : keepOld === '0'
                ? 'Apps stop working until they get the new key.'
                : 'Both keys work during this time, so that you can change your apps without a break.'}
            />
          )}
        {apiKey.old_key && (
          <Alert variant="warning">The key before this one (…{apiKey.old_key.hint}) stops working now.</Alert>
        )}
        <ExpiryField draft={expiry} onChange={setExpiry} current={apiKey.expired ? undefined : apiKey.expires_at ?? null} now={now} />
        {renew.error && <Alert variant="error">{handleApiError(renew.error)}</Alert>}
      </div>
    </Modal>
  );
}

function SecretDialog({ name, secret, onClose }: { name: string; secret: string; onClose: () => void }) {
  return (
    <Modal
      isOpen
      onClose={onClose}
      dismissible={false}  // The key cannot be shown again
      title={`Key for ${name}`}
      description="Copy it now. SnapLLM does not store it and cannot show it again."
      footer={<Button onClick={onClose}>I have copied the key</Button>}
    >
      <div className="space-y-4">
        <CopyField label="API key" value={secret} />
        <CopyField label="Address for OpenAI-compatible apps" value={`${getApiBaseUrl()}/v1`} />
        <CopyField label="Address for Anthropic-compatible apps" value={getApiBaseUrl()} />
      </div>
    </Modal>
  );
}
