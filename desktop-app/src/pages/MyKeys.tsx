// ============================================================================
// SnapLLM - My API Keys
// People who sign in make their own keys for editors, scripts and other apps
// ============================================================================

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { KeyRound, Plus, RefreshCw, Trash2 } from 'lucide-react';
import { createOwnKey, deleteOwnKey, handleApiError, listOwnKeys, renewOwnKey, type KeyState } from '../lib/api';
import {
  areNetworksValid, chosenFrom, expiresSoon, expiryOf, isExpiryValid, networksDraft, timeLeft, type ExpiryDraft,
} from '../lib/keyAccess';
import { useMe } from '../lib/roles';
import ExpiryField from '../components/ExpiryField';
import { RenewDialog, SecretDialog } from '../components/KeyDialogs';
import NetworksField from '../components/NetworksField';
import { Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Spinner } from '../components/ui';

/** As many as the server allows for one person */
const MOST = 10;

export default function MyKeys() {
  const queryClient = useQueryClient();
  const me = useMe();
  const available = me?.personal_keys === true;
  const [creating, setCreating] = useState(false);
  const [created, setCreated] = useState<{ name: string; secret: string } | null>(null);
  const [renewing, setRenewing] = useState<KeyState | null>(null);
  const [deleting, setDeleting] = useState<KeyState | null>(null);
  const { data, error, isLoading } = useQuery({
    queryKey: ['ownKeys', me?.id], queryFn: listOwnKeys, enabled: available, refetchInterval: 10000,
  });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['ownKeys'] });
  const remove = useMutation({
    mutationFn: deleteOwnKey,
    onSuccess: () => setDeleting(null),
    onSettled: reload,
  });

  const keys = data?.keys ?? [];
  const now = Date.now() / 1000;
  const stopped = !!data?.sign_in_before && data.sign_in_before <= now;
  const day = (time: number) => new Date(time * 1000).toLocaleDateString(undefined, { dateStyle: 'medium' });
  const newKeyButton = (
    <Button onClick={() => setCreating(true)} disabled={!data || stopped || keys.length >= MOST}>
      <Plus className="w-4 h-4" />
      New key
    </Button>
  );

  return (
    <div className="space-y-6 max-w-4xl">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="min-w-64 flex-1">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">My API Keys</h1>
          <p className="text-surface-500">
            For your editor, scripts and other apps. They use models in your name and share your limits.
          </p>
        </div>
        {keys.length > 0 && newKeyButton}
      </div>

      {me && !available && (
        <Alert title="You cannot make personal keys here">
          {me.signed_in
            ? 'An admin can allow them on the Single Sign-On page. Viewers cannot have any.'
            : 'They are for people who sign in with their company account, and an admin has to allow them.'}
        </Alert>
      )}
      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {available && data && (
        <>
          {stopped && (
            <Alert variant="warning" title="Your keys have stopped">
              They work for {data.days} {data.days === 1 ? 'day' : 'days'} after you sign in. Sign out and in again to use them.
            </Alert>
          )}
          {data.sign_in_before && !stopped && (
            <p className="text-sm text-surface-500">
              Your keys work until {day(data.sign_in_before)}, which is {data.days} {data.days === 1 ? 'day' : 'days'} after
              your last sign-in. Sign in again before then to keep them working.
              {keys.length >= MOST && ` You have ${MOST} keys, and more are not possible. Delete one to make another.`}
            </p>
          )}
          {keys.length === 0 && (
            <Card>
              <EmptyState
                icon={<KeyRound className="w-8 h-8" />}
                title="No keys yet"
                description="Make one for each app, so that you can delete it without stopping the others."
                action={newKeyButton}
              />
            </Card>
          )}
          {keys.map((key) => (
            <Card key={key.id} className="p-5" data-testid={`own-key-${key.name}`}>
              <div className="flex flex-wrap items-start justify-between gap-4">
                <div className="min-w-0">
                  <div className="flex flex-wrap items-center gap-2">
                    <h2 className="font-semibold text-surface-900 dark:text-white truncate">{key.name}</h2>
                    {!key.enabled && <Badge variant="warning">Turned off by an admin</Badge>}
                    {key.expired && <Badge variant="error">Expired</Badge>}
                    {key.expires_at && !key.expired && expiresSoon(key.expires_at, now) && (
                      <Badge variant="warning">Expires in {timeLeft(key.expires_at, now)}</Badge>
                    )}
                  </div>
                  <p className="text-sm text-surface-500">
                    <span className="font-mono">snapllm_…{key.hint}</span>
                    {' · '}
                    {key.last_used_at ? `last used ${new Date(key.last_used_at * 1000).toLocaleString()}` : 'not used yet'}
                    {key.expires_at && ` · ${key.expired ? 'expired' : 'expires'} ${day(key.expires_at)}`}
                  </p>
                  {key.old_key && (
                    <p className="text-sm text-surface-500 mt-1">
                      The old key <span className="font-mono">…{key.old_key.hint}</span> still works for {timeLeft(key.old_key.works_until, now)}.
                    </p>
                  )}
                  {key.allowed_networks && key.allowed_networks.length > 0 && (
                    <p className="text-sm text-surface-500 mt-1 break-words">Only from: {key.allowed_networks.join(', ')}</p>
                  )}
                </div>
                <div className="flex items-center gap-2">
                  <IconButton icon={<RefreshCw className="w-4 h-4" />} label={`Renew ${key.name}`} onClick={() => setRenewing(key)} />
                  <IconButton
                    icon={<Trash2 className="w-4 h-4" />}
                    label={`Delete ${key.name}`}
                    onClick={() => { remove.reset(); setDeleting(key); }}
                  />
                </div>
              </div>
            </Card>
          ))}
        </>
      )}

      {creating && (
        <NewKey
          address={data?.your_address ?? null}
          onClose={() => setCreating(false)}
          onCreated={(name, secret) => {
            setCreating(false);
            setCreated({ name, secret });
            void reload();
          }}
        />
      )}
      {renewing && (
        <RenewDialog
          apiKey={renewing}
          renew={(renewal) => renewOwnKey(renewing.id, renewal)}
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
            <Button variant="danger" isLoading={remove.isPending} onClick={() => deleting && remove.mutate(deleting.id)}>Delete key</Button>
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-400">
          Apps that use this key stop working at once, and it cannot be restored.
        </p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </div>
  );
}

function NewKey({ address, onClose, onCreated }: {
  /** Of this browser, to suggest it */
  address: string | null;
  onClose: () => void;
  onCreated: (name: string, secret: string) => void;
}) {
  const [name, setName] = useState('');
  const [now] = useState(() => Math.floor(Date.now() / 1000));
  const [expiry, setExpiry] = useState<ExpiryDraft>({ choice: '90', date: '' });
  const [networks, setNetworks] = useState(() => networksDraft());
  const save = useMutation({
    mutationFn: () => createOwnKey({
      name: name.trim(), expires_at: expiryOf(expiry, now), allowed_networks: chosenFrom(networks),
    }),
    onSuccess: ({ api_key }) => onCreated(name.trim(), api_key),
  });
  const invalid = !name.trim() || !isExpiryValid(expiry, now) || !areNetworksValid(networks);
  return (
    <Modal
      isOpen
      onClose={onClose}
      title="New API key"
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="own-key-form" disabled={invalid} isLoading={save.isPending}>Create key</Button>
        </>
      )}
    >
      <form
        id="own-key-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}
      >
        <Input
          label="Name"
          value={name}
          onChange={(event) => setName(event.target.value)}
          placeholder="e.g. Editor on my laptop"
          maxLength={100}
          autoFocus
        />
        <ExpiryField draft={expiry} onChange={setExpiry} now={now} />
        <NetworksField draft={networks} onChange={setNetworks} address={address} />
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}
