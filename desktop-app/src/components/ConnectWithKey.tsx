// Connects the web UI with an API key that somebody enters

import { useState } from 'react';
import { useQueryClient } from '@tanstack/react-query';
import {
  getMe, getRuntimeApiKey, getRuntimeApiKeyValidationError, handleApiError, setRuntimeApiKey,
} from '../lib/api';
import { Alert, Button, Input } from './ui';

export default function ConnectWithKey({ label }: { label: string }) {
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
    <>
      <form className="space-y-3" onSubmit={(event) => { event.preventDefault(); if (key) void connect(); }}>
        <Input
          label={label}
          type="password"
          value={key}
          onChange={(event) => setKey(event.target.value)}
          hint="It is kept only until you close or reload this page."
          autoComplete="off"
        />
        <Button type="submit" disabled={!key}>Connect</Button>
      </form>
      {error && <Alert variant="error">{error}</Alert>}
    </>
  );
}
