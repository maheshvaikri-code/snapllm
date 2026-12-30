// Renewing an API key, and showing a new one for the only time

import { useState } from 'react';
import { useMutation } from '@tanstack/react-query';
import { getApiBaseUrl, handleApiError, type KeyState } from '../lib/api';
import { expiresSoon, expiryDraft, expiryOf, isExpiryValid, type ExpiryDraft } from '../lib/keyAccess';
import CopyField from './CopyField';
import ExpiryField from './ExpiryField';
import { Alert, Button, Modal, Select } from './ui';

const OLD_KEY_TIMES = [
  { value: '0', label: 'Stop it now' },
  { value: '3600', label: 'Keep it for 1 hour' },
  { value: '86400', label: 'Keep it for 1 day' },
  { value: '604800', label: 'Keep it for 7 days' },
  { value: '2592000', label: 'Keep it for 30 days' },
];

export function RenewDialog({ apiKey, renew: send, onClose, onRenewed }: {
  apiKey: KeyState;
  renew: (renewal: { keep_old_seconds: number; expires_at?: number | null }) => Promise<{ api_key: string }>;
  onClose: () => void;
  onRenewed: (secret: string) => void;
}) {
  const [now] = useState(() => Math.floor(Date.now() / 1000));
  const [keepOld, setKeepOld] = useState('');
  // With only a few days left, the same end would hardly help
  const soon = !!apiKey.expires_at && expiresSoon(apiKey.expires_at, now);
  const [expiry, setExpiry] = useState<ExpiryDraft>(() => (soon ? { choice: '90', date: '' } : expiryDraft(apiKey)));
  const renew = useMutation({
    mutationFn: () => send({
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

export function SecretDialog({ name, secret, onClose }: { name: string; secret: string; onClose: () => void }) {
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
