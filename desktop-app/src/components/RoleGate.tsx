// Shown in place of a page that the role of the key does not allow

import { useState } from 'react';
import { useQueryClient } from '@tanstack/react-query';
import { ShieldCheck } from 'lucide-react';
import {
  getMe, getRuntimeApiKey, getRuntimeApiKeyValidationError, handleApiError, setRuntimeApiKey, type Me,
} from '../lib/api';
import { roleTitle } from '../lib/roles';
import { Alert, Button, Card, Input } from './ui';

export default function RoleGate({ me }: { me: Me }) {
  const queryClient = useQueryClient();
  const [key, setKey] = useState('');
  const [error, setError] = useState<string | null>(null);

  const connect = async () => {
    const problem = getRuntimeApiKeyValidationError(key);
    if (problem) {
      setError(problem);
      return;
    }
    const previous = getRuntimeApiKey();
    setRuntimeApiKey(key);
    try {
      await getMe();
      setError(null);
      setKey('');
      await queryClient.invalidateQueries();
    } catch (reason) {
      setRuntimeApiKey(previous);
      setError(handleApiError(reason));
    }
  };

  return (
    <Card className="max-w-xl mx-auto mt-8 p-6 space-y-5">
      <div className="flex items-start gap-3">
        <ShieldCheck className="w-6 h-6 mt-0.5 flex-shrink-0 text-brand-600 dark:text-brand-400" />
        <div>
          <h1 className="text-lg font-semibold text-surface-900 dark:text-white">Your key does not include this page</h1>
          <p className="text-surface-500">
            You are connected as {me.name} with the role {roleTitle(me.role)}. An admin can change the
            role, or you can connect with another key.
          </p>
        </div>
      </div>
      <form className="space-y-3" onSubmit={(event) => { event.preventDefault(); if (key) void connect(); }}>
        <Input
          label="Another API key"
          type="password"
          value={key}
          onChange={(event) => setKey(event.target.value)}
          hint="It is kept only until you close or reload this page."
          autoComplete="off"
        />
        <Button type="submit" disabled={!key}>Connect</Button>
      </form>
      {error && <Alert variant="error">{error}</Alert>}
    </Card>
  );
}
