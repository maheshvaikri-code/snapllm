// Lets the login provider report who has left, with SCIM

import { useState } from 'react';
import { useMutation, useQueryClient } from '@tanstack/react-query';
import { handleApiError, startScim, stopScim, type SignOnReply } from '../lib/api';
import CopyField from './CopyField';
import { Alert, Badge, Button, Card, Modal } from './ui';

export default function ScimCard({ scim }: { scim: NonNullable<SignOnReply['scim']> }) {
  const queryClient = useQueryClient();
  const [token, setToken] = useState<string | null>(null);
  const [asking, setAsking] = useState<'replace' | 'stop' | null>(null);
  const reload = () => {
    void queryClient.invalidateQueries({ queryKey: ['people'] });
    return queryClient.invalidateQueries({ queryKey: ['signOn'] });
  };
  const start = useMutation({
    mutationFn: startScim,
    onSuccess: (reply) => { setAsking(null); setToken(reply.token); },
    onSettled: reload,
  });
  const stop = useMutation({ mutationFn: stopScim, onSuccess: () => setAsking(null), onSettled: reload });
  const local = /^http:/.test(scim.url);

  return (
    <Card className="p-6 space-y-4">
      <div>
        <div className="flex flex-wrap items-center gap-2">
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white">When somebody leaves</h2>
          {scim.enabled && <Badge variant={scim.last_request ? 'success' : 'info'}>{scim.last_request ? 'Connected' : 'Waiting for the provider'}</Badge>}
        </div>
        <p className="text-surface-500">
          Okta, Microsoft Entra and others can tell SnapLLM when an account is deactivated or deleted. The person
          then loses access at once, also with personal keys. This is called SCIM. It gives nobody access.
        </p>
      </div>
      {scim.enabled ? (
        <>
          <CopyField label="Address for the provider" value={scim.url} />
          <p className="text-sm text-surface-500">
            {scim.accounts.toLocaleString()} {scim.accounts === 1 ? 'account' : 'accounts'}
            {scim.last_request ? ` · last message ${new Date(scim.last_request * 1000).toLocaleString()}` : ' · no message since SnapLLM was started'}
          </p>
          <div className="flex flex-wrap gap-2">
            <Button variant="secondary" onClick={() => { start.reset(); setAsking('replace'); }}>New token</Button>
            <Button variant="secondary" onClick={() => { stop.reset(); setAsking('stop'); }}>Turn off</Button>
          </div>
        </>
      ) : (
        <>
          {local && (
            <Alert variant="warning">
              The provider has to reach SnapLLM from the internet with https://. The address of SnapLLM above starts with http://.
            </Alert>
          )}
          {start.error && <Alert variant="error">{handleApiError(start.error)}</Alert>}
          <Button variant="secondary" onClick={() => start.mutate()} isLoading={start.isPending}>Turn on</Button>
        </>
      )}

      <Modal
        isOpen={asking !== null}
        onClose={() => setAsking(null)}
        title={asking === 'stop' ? 'Turn off messages from the provider?' : 'Make a new token?'}
        footer={(
          <>
            <Button variant="secondary" onClick={() => setAsking(null)}>Cancel</Button>
            {asking === 'stop'
              ? <Button variant="danger" onClick={() => stop.mutate()} isLoading={stop.isPending}>Turn off</Button>
              : <Button onClick={() => start.mutate()} isLoading={start.isPending}>Make token</Button>}
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-400">
          {asking === 'stop'
            ? 'SnapLLM forgets the accounts, and no longer hears when somebody leaves. From then on, block people by hand.'
            : 'The present token stops working at once. SnapLLM hears nothing until you enter the new one at the provider.'}
        </p>
        {(start.error || stop.error) && <Alert variant="error" className="mt-4">{handleApiError(start.error ?? stop.error)}</Alert>}
      </Modal>
      <Modal
        isOpen={token !== null}
        onClose={() => setToken(null)}
        dismissible={false}  // The token cannot be shown again
        title="Token for the provider"
        description="Copy it now. SnapLLM does not store it and cannot show it again."
        footer={<Button onClick={() => setToken(null)}>I have copied the token</Button>}
      >
        <div className="space-y-4">
          <CopyField label="Token" value={token ?? ''} />
          <CopyField label="Address" value={scim.url} />
          <p className="text-sm text-surface-500">
            Enter both at the provider, where it asks for provisioning. Send users, but no groups.
          </p>
        </div>
      </Modal>
    </Card>
  );
}
