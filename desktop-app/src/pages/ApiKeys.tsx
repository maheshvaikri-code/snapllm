// ============================================================================
// SnapLLM - API Keys
// A key with its own models and limits for each person or app
// ============================================================================

import { useState } from 'react';
import { Link } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { clsx } from 'clsx';
import { Check, Copy, KeyRound, Pencil, Plus, Trash2 } from 'lucide-react';
import {
  createApiKey, deleteApiKey, getApiBaseUrl, handleApiError, listApiKeys, listModels, listRoutes, updateApiKey,
  type ApiKeySettings, type NamedApiKey, type Role,
} from '../lib/api';
import { ROLES, roleTitle } from '../lib/roles';
import { compactNumber, dollars } from '../lib/usage';
import {
  Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Spinner, Toggle,
} from '../components/ui';

export default function ApiKeys() {
  const queryClient = useQueryClient();
  const [editing, setEditing] = useState<NamedApiKey | 'new' | null>(null);
  const [created, setCreated] = useState<{ name: string; secret: string } | null>(null);
  const [deleting, setDeleting] = useState<NamedApiKey | null>(null);

  const { data, error, isLoading } = useQuery({
    queryKey: ['apiKeys'],
    queryFn: listApiKeys,
    refetchInterval: 10000,
  });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['apiKeys'] });

  const toggle = useMutation({
    mutationFn: ({ id, enabled }: { id: string; enabled: boolean }) => updateApiKey(id, { enabled }),
    onSettled: reload,
  });
  const remove = useMutation({
    mutationFn: deleteApiKey,
    onSuccess: () => setDeleting(null),
    onSettled: reload,
  });

  const keys = data?.keys ?? [];
  const newKeyButton = (
    <Button onClick={() => setEditing('new')} disabled={!data}>
      <Plus className="w-4 h-4" />
      New key
    </Button>
  );

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div>
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">API Keys</h1>
          <p className="text-surface-500">
            Give each person or app its own key. The role decides what a key can do. The admin key is in{' '}
            <Link to="/settings" className="text-brand-600 dark:text-brand-400 hover:underline">Server Settings</Link>.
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
      {(error || toggle.error) && (
        <Alert variant="error">{handleApiError(error ?? toggle.error)}</Alert>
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

      {keys.map((key) => (
        <Card key={key.id} className="p-5" data-testid={`key-${key.name}`}>
          <div className="flex flex-wrap items-start justify-between gap-4">
            <div className="min-w-0">
              <div className="flex items-center gap-2">
                <h2 className="font-semibold text-surface-900 dark:text-white truncate">{key.name}</h2>
                {key.role !== 'user' && <Badge variant={key.role === 'admin' ? 'warning' : 'info'}>{roleTitle(key.role)}</Badge>}
                {!key.enabled && <Badge variant="warning">Off</Badge>}
              </div>
              <p className="text-sm text-surface-500">
                <span className="font-mono">snapllm_…{key.hint}</span>
                {' · '}
                {key.last_used_at
                  ? `last used ${new Date(key.last_used_at * 1000).toLocaleString()}`
                  : 'not used yet'}
              </p>
              {usesModels(key.role) && <p className="text-sm text-surface-500 mt-1 break-words">
                {key.allowed_models.length ? `Models: ${key.allowed_models.join(', ')}` : 'All models'}
                {key.requests_per_minute > 0 && ` · ${key.requests_per_minute.toLocaleString()} requests per minute`}
                {key.allow_cloud && ' · may use cloud providers'}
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
        </Card>
      ))}

      {editing && (
        <KeyForm
          apiKey={editing === 'new' ? null : editing}
          onClose={() => setEditing(null)}
          onSaved={(secret, name) => {
            setEditing(null);
            if (secret) setCreated({ name, secret });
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
          stays on the Usage page. To pause a key, turn it off instead.
        </p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </div>
  );
}

/** Whether the models, limits and cloud permission of a key mean anything */
const usesModels = (role: Role) => role === 'user' || role === 'operator';

function Meter({ label, used, limit, money }: { label: string; used: number; limit: number; money?: boolean }) {
  const show = money ? dollars : compactNumber;
  const share = limit > 0 ? Math.min(used / limit, 1) : 0;
  const full = limit > 0 && used >= limit;
  return (
    <div>
      <div className="flex justify-between text-sm">
        <span className="text-surface-500">{label}</span>
        <span className="text-surface-900 dark:text-surface-100" title={money ? undefined : `${used.toLocaleString()} tokens`}>
          {show(used)}
          {limit > 0 ? ` of ${show(limit)}` : ''}
          {full && <strong className="font-medium"> · limit reached</strong>}
        </span>
      </div>
      {limit > 0 && (
        <div className={clsx(
          'h-2 mt-1.5 rounded-full overflow-hidden',
          full ? 'bg-error-100 dark:bg-error-900/40'
            : share >= 0.8 ? 'bg-warning-100 dark:bg-warning-900/40' : 'bg-brand-100 dark:bg-brand-900/40',
        )}>
          <div
            className={clsx(
              'h-full rounded-full',
              full ? 'bg-error-500' : share >= 0.8 ? 'bg-warning-500' : 'bg-brand-500',
            )}
            style={{ width: `${share * 100}%` }}
          />
        </div>
      )}
    </div>
  );
}

// ----------------------------------------------------------------------------
// Create and edit
// ----------------------------------------------------------------------------

const LIMITS = [
  { field: 'requests_per_minute', label: 'Requests per minute', maximum: 100_000 },
  { field: 'tokens_per_day', label: 'Tokens per day', maximum: 1_000_000_000_000 },
  { field: 'tokens_per_month', label: 'Tokens per month', maximum: 1_000_000_000_000 },
] as const;

type LimitField = (typeof LIMITS)[number]['field'];

const limitError = (text: string, maximum: number): string | undefined => {
  if (text.trim() === '') return undefined;
  return /^\d+$/.test(text.trim()) && Number(text) <= maximum
    ? undefined : `Enter a whole number up to ${maximum.toLocaleString()}`;
};

/** Empty means no limit */
const isAmount = (text: string): boolean => /^(\d{1,9}(\.\d{1,2})?)?$/.test(text.trim());

function KeyForm({ apiKey, onClose, onSaved }: {
  apiKey: NamedApiKey | null;
  onClose: () => void;
  onSaved: (secret: string | null, name: string) => void;
}) {
  const [name, setName] = useState(apiKey?.name ?? '');
  const [role, setRole] = useState<Role>(apiKey?.role ?? 'user');
  const limited = usesModels(role);
  const [onlySome, setOnlySome] = useState((apiKey?.allowed_models.length ?? 0) > 0);
  const [allowed, setAllowed] = useState<string[]>(apiKey?.allowed_models ?? []);
  const [otherModel, setOtherModel] = useState('');
  const [limits, setLimits] = useState<Record<LimitField, string>>(() => {
    const text = (value?: number) => (value ? String(value) : '');
    return {
      requests_per_minute: text(apiKey?.requests_per_minute),
      tokens_per_day: text(apiKey?.tokens_per_day),
      tokens_per_month: text(apiKey?.tokens_per_month),
    };
  });

  const [allowCloud, setAllowCloud] = useState(apiKey?.allow_cloud ?? false);
  const [budget, setBudget] = useState(apiKey?.cost_per_month ? String(apiKey.cost_per_month) : '');
  const budgetError = isAmount(budget) ? undefined : 'Enter an amount such as 20 or 7.50';

  const { data: models } = useQuery({ queryKey: ['models'], queryFn: () => listModels() });
  const loaded = (models?.models ?? []).filter((model) => model.status === 'loaded').map((model) => model.id);
  const { data: routes } = useQuery({ queryKey: ['routes'], queryFn: listRoutes });
  const routeNames = (routes ?? []).map((route) => route.name);
  const choices = [...new Set([...routeNames, ...loaded, ...allowed])];

  const save = useMutation({
    mutationFn: async () => {
      const settings: ApiKeySettings = {
        name: name.trim(),
        role,
        allowed_models: limited && onlySome ? allowed : [],
        requests_per_minute: limited ? Number(limits.requests_per_minute) : 0,
        tokens_per_day: limited ? Number(limits.tokens_per_day) : 0,
        tokens_per_month: limited ? Number(limits.tokens_per_month) : 0,
        allow_cloud: limited && allowCloud,
        cost_per_month: limited && allowCloud ? Number(budget) : 0,
      };
      if (!apiKey) return (await createApiKey(settings)).api_key;
      await updateApiKey(apiKey.id, settings);
      return null;
    },
    onSuccess: (secret) => onSaved(secret, name.trim()),
  });

  const addModel = () => {
    const model = otherModel.trim();
    if (model && !allowed.includes(model)) setAllowed([...allowed, model]);
    setOtherModel('');
  };
  const invalid = !name.trim() || (limited && (
    (allowCloud && budgetError !== undefined) || (onlySome && allowed.length === 0) ||
    LIMITS.some(({ field, maximum }) => limitError(limits[field], maximum))));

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

        {limited && <>
        <fieldset className="space-y-2">
          <legend className="label">Models</legend>
          {[false, true].map((some) => (
            <label key={String(some)} className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
              <input type="radio" name="models" checked={onlySome === some} onChange={() => setOnlySome(some)} />
              {some ? 'Only these' : 'All models'}
            </label>
          ))}
          {onlySome && (
            <div className="pl-6 space-y-2">
              {choices.map((model) => (
                <label key={model} className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
                  <input
                    type="checkbox"
                    checked={allowed.includes(model)}
                    onChange={(e) => setAllowed(e.target.checked
                      ? [...allowed, model] : allowed.filter((name) => name !== model))}
                  />
                  <span className="break-all">{model}</span>
                  {routeNames.includes(model) && <Badge>Route</Badge>}
                </label>
              ))}
              <div className="flex gap-2">
                <Input
                  aria-label="Name of another model"
                  placeholder="Name of a model that is not loaded"
                  value={otherModel}
                  onChange={(e) => setOtherModel(e.target.value)}
                  onKeyDown={(e) => { if (e.key === 'Enter') { e.preventDefault(); addModel(); } }}
                />
                <Button type="button" variant="secondary" onClick={addModel} disabled={!otherModel.trim()}>Add</Button>
              </div>
            </div>
          )}
        </fieldset>

        <div className="space-y-3">
          <Toggle
            checked={allowCloud}
            onChange={setAllowCloud}
            label="Allow cloud providers"
            description="When off, chats with this key never go to a provider on the internet."
          />
          {allowCloud && (
            <Input
              label="Cloud budget per month (US dollars)"
              inputMode="decimal"
              value={budget}
              onChange={(e) => setBudget(e.target.value)}
              error={budgetError}
              hint="Empty means no limit."
            />
          )}
        </div>

        <fieldset className="space-y-3">
          <legend className="label">Limits (empty means no limit)</legend>
          {LIMITS.map(({ field, label, maximum }) => (
            <Input
              key={field}
              label={label}
              inputMode="numeric"
              value={limits[field]}
              onChange={(e) => setLimits({ ...limits, [field]: e.target.value })}
              error={limitError(limits[field], maximum)}
            />
          ))}
          <p className="text-sm text-surface-500">
            Tokens are input plus output. A reply that is being written when a limit is reached
            is still finished.
          </p>
        </fieldset>
        </>}
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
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

function CopyField({ label, value }: { label: string; value: string }) {
  const [copied, setCopied] = useState(false);
  const copy = async () => {
    try {
      await navigator.clipboard.writeText(value);
      setCopied(true);
      setTimeout(() => setCopied(false), 2000);
    } catch {
      // Browsers block this on plain http; the text can still be selected
    }
  };
  return (
    <div className="flex items-end gap-2">
      <Input label={label} value={value} readOnly onFocus={(e) => e.target.select()} className="font-mono text-sm" />
      <IconButton
        icon={copied ? <Check className="w-4 h-4" /> : <Copy className="w-4 h-4" />}
        label={copied ? 'Copied' : `Copy ${label}`}
        onClick={() => void copy()}
      />
    </div>
  );
}
