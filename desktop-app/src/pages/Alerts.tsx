// ============================================================================
// SnapLLM - Alerts
// Problems that SnapLLM noticed, and the webhooks that hear about them
// ============================================================================

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Bell, Pencil, Plus, Send, Trash2 } from 'lucide-react';
import {
  deleteWebhook, getAlerts, handleApiError, saveWebhook, setWarnAtPercent, testWebhook,
  type AlertTopic, type Webhook, type WebhookFormat,
} from '../lib/api';
import CopyField from '../components/CopyField';
import {
  Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Select, Spinner, Toggle,
} from '../components/ui';

const FORMATS: Array<{ value: WebhookFormat; label: string; hint: string }> = [
  { value: 'slack', label: 'Slack', hint: 'In Slack, create an app with "Incoming Webhooks" and copy its Webhook URL.' },
  { value: 'discord', label: 'Discord', hint: 'In Discord, open Channel settings > Integrations > Webhooks and copy the URL.' },
  { value: 'microsoft_teams', label: 'Microsoft Teams', hint: 'In Teams, add a workflow that posts to a channel when it gets a webhook request, and copy its URL.' },
  { value: 'json', label: 'Your own program', hint: 'It gets signed JSON. The Developer Guide shows how to check the signature.' },
];
const TOPICS: Array<{ value: AlertTopic; label: string; text: string }> = [
  { value: 'limits', label: 'Limits and budgets', text: 'Nearly used or reached, and API keys that expire' },
  { value: 'servers', label: 'Connected servers', text: 'Do not answer, or answer again' },
  { value: 'errors', label: 'Failing models', text: 'Many failed requests in 10 minutes' },
  { value: 'security', label: 'Wrong API keys', text: 'Many from one address, or a key from an address that is not allowed' },
];
const PERCENTS = [50, 60, 70, 80, 90, 95];

const labelOf = <T extends string>(list: Array<{ value: T; label: string }>, value: T) =>
  list.find((entry) => entry.value === value)?.label ?? value;

export default function Alerts() {
  const queryClient = useQueryClient();
  const [editing, setEditing] = useState<Webhook | 'new' | null>(null);
  const [deleting, setDeleting] = useState<Webhook | null>(null);
  const [secret, setSecret] = useState<string | null>(null);

  const { data, error, isLoading } = useQuery({ queryKey: ['alerts'], queryFn: getAlerts, refetchInterval: 10000 });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['alerts'] });
  const percent = useMutation({ mutationFn: setWarnAtPercent, onSettled: reload });
  const toggle = useMutation({
    mutationFn: ({ id, enabled }: { id: string; enabled: boolean }) => saveWebhook(id, { enabled }),
    onSettled: reload,
  });
  const test = useMutation({ mutationFn: ({ id }: Webhook) => testWebhook(id), onSettled: reload });
  const remove = useMutation({ mutationFn: deleteWebhook, onSuccess: () => setDeleting(null), onSettled: reload });

  const problem = error ?? percent.error ?? toggle.error ?? test.error;
  const percents = data && !PERCENTS.includes(data.warn_at_percent) ? [...PERCENTS, data.warn_at_percent].sort((a, b) => a - b) : PERCENTS;
  const addButton = (
    <Button onClick={() => setEditing('new')} disabled={!data}>
      <Plus className="w-4 h-4" />
      Add webhook
    </Button>
  );

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="min-w-64 flex-1">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Alerts</h1>
          <p className="text-surface-500">
            Hear about full budgets, servers that do not answer, and wrong API keys. A webhook sends them to
            your chat program.
          </p>
        </div>
        {(data?.webhooks.length ?? 0) > 0 && addButton}
      </div>

      {problem && <Alert variant="error">{handleApiError(problem)}</Alert>}
      {test.isSuccess && test.variables && (
        <Alert variant={test.data ? 'error' : 'success'}>
          {test.data ? `The test did not arrive at ${test.variables.name}. ${test.data}` : `${test.variables.name} got the test.`}
        </Alert>
      )}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {data?.problem && (
        <Alert variant="error" title="No alerts are sent">The saved webhooks could not be read. {data.problem}</Alert>
      )}
      {data?.webhooks.length === 0 && !data.problem && (
        <Card>
          <EmptyState
            icon={<Bell className="w-8 h-8" />}
            title="No webhooks yet"
            description="Alerts are shown below. Add a webhook to also get them in Slack, Discord, Microsoft Teams or your own program."
            action={addButton}
          />
        </Card>
      )}

      {data?.webhooks.map((webhook) => (
        <Card key={webhook.id} className="p-5">
          <div className="flex flex-wrap items-start justify-between gap-4">
            <div className="min-w-0">
              <div className="flex items-center gap-2">
                <h2 className="font-semibold text-surface-900 dark:text-white truncate">{webhook.name}</h2>
                {!webhook.enabled && <Badge variant="warning">Paused</Badge>}
              </div>
              <p className="text-sm text-surface-500 mt-1 break-words">
                {labelOf(FORMATS, webhook.format)}
                {' · '}
                {webhook.address ?? 'Address missing. Enter it again'}
              </p>
              <p className="text-sm text-surface-500 break-words">
                {webhook.topics.length === TOPICS.length ? 'All alerts' : webhook.topics.map((topic) => labelOf(TOPICS, topic)).join(', ')}
                {webhook.last_success !== null && ` · Last sent ${new Date(webhook.last_success * 1000).toLocaleString()}`}
                {webhook.waiting > 0 && ` · ${webhook.waiting} waiting`}
              </p>
              {webhook.problem && <p className="text-sm text-error-600 dark:text-error-400 mt-1 break-words">Last try: {webhook.problem}</p>}
            </div>
            <div className="flex flex-wrap items-center gap-2">
              <Button
                variant="secondary"
                size="sm"
                isLoading={test.isPending && test.variables?.id === webhook.id}
                disabled={test.isPending}
                onClick={() => test.mutate(webhook)}
              >
                <Send className="w-4 h-4" />
                Send test
              </Button>
              <span title={webhook.enabled ? 'Pause' : 'Continue'}>
                <Toggle
                  checked={webhook.enabled}
                  onChange={(enabled) => toggle.mutate({ id: webhook.id, enabled })}
                  disabled={toggle.isPending}
                  ariaLabel={`${webhook.name} gets alerts`}
                />
              </span>
              <IconButton icon={<Pencil className="w-4 h-4" />} label={`Edit ${webhook.name}`} onClick={() => setEditing(webhook)} />
              <IconButton
                icon={<Trash2 className="w-4 h-4" />}
                label={`Delete ${webhook.name}`}
                onClick={() => { remove.reset(); setDeleting(webhook); }}
              />
            </div>
          </div>
        </Card>
      ))}

      {data && (
        <Card className="p-5 space-y-4">
          <div className="flex flex-wrap items-end justify-between gap-4">
            <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Recent alerts</h2>
            <div className="w-64">
              <Select
                label="Warn when a limit is used to"
                value={String(data.warn_at_percent)}
                disabled={percent.isPending}
                onChange={(event) => percent.mutate(Number(event.target.value))}
                options={percents.map((value) => ({ value: String(value), label: `${value}%` }))}
              />
            </div>
          </div>
          {data.recent.length === 0 ? (
            <p className="text-surface-500">Nothing so far.</p>
          ) : (
            <ul className="divide-y divide-surface-200 dark:divide-surface-700">
              {data.recent.map((alert) => (
                <li key={alert.id} className="py-3 flex flex-wrap gap-x-4 gap-y-1">
                  <span className="text-sm text-surface-500 whitespace-nowrap">{new Date(alert.time * 1000).toLocaleString()}</span>
                  <span className="text-surface-700 dark:text-surface-300 min-w-0 flex-1 basis-64 break-words">{alert.message}</span>
                </li>
              ))}
            </ul>
          )}
        </Card>
      )}

      {editing && (
        <WebhookForm
          webhook={editing === 'new' ? null : editing}
          httpsSupported={data?.https_supported ?? true}
          onClose={() => setEditing(null)}
          onSaved={(created) => { setEditing(null); setSecret(created); test.reset(); void reload(); }}
        />
      )}

      <Modal
        isOpen={secret !== null}
        onClose={() => setSecret(null)}
        title="Signing secret"
        description="Copy it now. SnapLLM cannot show it again."
        footer={<Button onClick={() => setSecret(null)}>Done</Button>}
      >
        <CopyField label="Signing secret" value={secret ?? ''} />
        <p className="text-sm text-surface-500 mt-4">Your program uses it to check that an alert is from this server.</p>
      </Modal>

      <Modal
        isOpen={deleting !== null}
        onClose={() => setDeleting(null)}
        title={`Delete ${deleting?.name}?`}
        footer={(
          <>
            <Button variant="secondary" onClick={() => setDeleting(null)}>Cancel</Button>
            <Button variant="danger" isLoading={remove.isPending} onClick={() => deleting && remove.mutate(deleting.id)}>
              Delete webhook
            </Button>
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-400">It gets no more alerts. They are still shown on this page.</p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </div>
  );
}

function WebhookForm({ webhook, httpsSupported, onClose, onSaved }: {
  webhook: Webhook | null;
  httpsSupported: boolean;
  onClose: () => void;
  onSaved: (secret: string | null) => void;
}) {
  const [name, setName] = useState(webhook?.name ?? '');
  const [format, setFormat] = useState<WebhookFormat>(webhook?.format ?? 'slack');
  const [url, setUrl] = useState('');
  const [topics, setTopics] = useState<AlertTopic[]>(webhook?.topics ?? TOPICS.map(({ value }) => value));
  const [newSecret, setNewSecret] = useState(false);
  const needsUrl = !webhook?.address;
  const invalid = !name.trim() || (needsUrl && !url.trim()) || topics.length === 0;
  const save = useMutation({
    mutationFn: () => saveWebhook(webhook?.id ?? null, {
      name: name.trim(), format, topics,
      ...(url.trim() ? { url: url.trim() } : {}),
      ...(newSecret && format === 'json' ? { new_signing_secret: true } : {}),
    }),
    onSuccess: onSaved,
  });

  return (
    <Modal
      isOpen
      onClose={onClose}
      title={webhook ? `Edit ${webhook.name}` : 'Add webhook'}
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="webhook-form" disabled={invalid} isLoading={save.isPending}>
            {webhook ? 'Save' : 'Add webhook'}
          </Button>
        </>
      )}
    >
      <form
        id="webhook-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}
      >
        {!httpsSupported && (
          <Alert variant="warning">This build of SnapLLM cannot use https:// addresses, only http:// in your own network.</Alert>
        )}
        <Input label="Name" value={name} onChange={(e) => setName(e.target.value)} placeholder="e.g. Ops channel" maxLength={100} autoFocus />
        <Select
          label="Sends to"
          value={format}
          onChange={(e) => setFormat(e.target.value as WebhookFormat)}
          options={FORMATS}
          hint={FORMATS.find(({ value }) => value === format)?.hint}
        />
        <Input
          label="Address"
          value={url}
          onChange={(e) => setUrl(e.target.value)}
          placeholder={needsUrl ? 'https://' : 'Leave empty to keep the current one'}
          maxLength={2000}
          autoComplete="off"
          spellCheck={false}
          hint="Stored encrypted and not shown again, because whoever knows it can post there."
        />
        <fieldset>
          <legend className="label">Alerts about</legend>
          <div className="space-y-2">
            {TOPICS.map(({ value, label, text }) => (
              <label key={value} className="flex items-start gap-3 cursor-pointer">
                <input
                  type="checkbox"
                  className="mt-1"
                  checked={topics.includes(value)}
                  onChange={(e) => setTopics(TOPICS.map((topic) => topic.value)
                    .filter((topic) => (topic === value ? e.target.checked : topics.includes(topic))))}
                />
                <span>
                  <span className="text-surface-900 dark:text-white">{label}</span>
                  <span className="block text-sm text-surface-500">{text}</span>
                </span>
              </label>
            ))}
          </div>
        </fieldset>
        {webhook?.format === 'json' && format === 'json' && (
          <label className="flex items-start gap-3 cursor-pointer">
            <input type="checkbox" className="mt-1" checked={newSecret} onChange={(e) => setNewSecret(e.target.checked)} />
            <span className="text-surface-900 dark:text-white">Create a new signing secret. The current one stops working.</span>
          </label>
        )}
        <p className="text-sm text-surface-500">
          Alerts contain names of API keys, teams, people and servers, but no chats and no keys.
        </p>
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}
