// The token of a Hugging Face account, for models whose makers want people to accept conditions

import { useState, type FormEvent } from 'react';
import { useMutation, useQueryClient } from '@tanstack/react-query';
import { ExternalLink } from 'lucide-react';
import { deleteHubToken, handleApiError, saveHubToken, type HubAccount } from '../lib/api';
import { Alert, Button, Input } from './ui';

export default function HuggingFaceToken({ account }: { account: HubAccount | null }) {
  const queryClient = useQueryClient();
  const [token, setToken] = useState('');
  const onSettled = () => queryClient.invalidateQueries({ queryKey: ['modelDownloads'] });
  const save = useMutation({ mutationFn: saveHubToken, onSuccess: () => setToken(''), onSettled });
  const remove = useMutation({ mutationFn: deleteHubToken, onSettled });
  const error = save.error ?? remove.error;

  const submit = (event: FormEvent) => {
    event.preventDefault();
    remove.reset();
    save.mutate(token.trim());
  };

  if (account) {
    return (
      <div className="space-y-3">
        <div className="flex flex-wrap items-center justify-between gap-3">
          <p className="text-sm text-surface-700 dark:text-surface-200">
            A token {account.name ? <>of the account <strong>{account.name}</strong></> : 'of your account'} is saved.
          </p>
          <Button variant="secondary" size="sm" isLoading={remove.isPending} onClick={() => remove.mutate()}>Delete token</Button>
        </div>
        {account.can_write && (
          <Alert variant="warning">This token can also change things in your account. SnapLLM only reads, so a token of the type "Read" is safer.</Alert>
        )}
        {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      </div>
    );
  }
  return (
    <form onSubmit={submit} className="space-y-3">
      <p className="text-sm text-surface-600 dark:text-surface-300">
        <a href="https://huggingface.co/settings/tokens/new?tokenType=read" target="_blank" rel="noopener noreferrer"
          className="inline-flex items-center gap-1 underline text-brand-600 dark:text-brand-400">
          Create a token of the type "Read" <ExternalLink className="w-4 h-4" aria-hidden />
        </a>{' '}
        with a free Hugging Face account, and paste it here.
      </p>
      <div className="flex items-end gap-2">
        <div className="flex-1">
          <Input label="Hugging Face token" type="password" placeholder="hf_..." value={token} maxLength={500} autoComplete="off"
            onChange={(event) => setToken(event.target.value)} />
        </div>
        <Button type="submit" disabled={!token.trim()} isLoading={save.isPending}>Save</Button>
      </div>
      <p className="text-xs text-surface-500">It is encrypted on the server and only sent to Hugging Face. Everybody who may download models can then get those that this account may have.</p>
      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
    </form>
  );
}
