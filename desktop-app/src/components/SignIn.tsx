// Shown in place of the pages until somebody signs in or enters an API key

import { useEffect, useState } from 'react';
import { LogIn } from 'lucide-react';
import { signIn } from '../lib/api';
import ConnectWithKey from './ConnectWithKey';
import { Alert, Button, Card } from './ui';

const PROBLEMS: Record<string, string> = {
  not_allowed: 'Your account may not use SnapLLM. Ask an admin to allow your email address or group.',
  blocked: 'An admin has blocked your account.',
  expired: 'That took too long, or it began in another window. Please try again.',
  failed: 'Signing in did not work. Please try again. If it happens again, an admin finds the reason in the output of the server.',
};

export default function SignIn({ provider }: { provider: string }) {
  const [problem] = useState(() => {
    const word = new URLSearchParams(window.location.search).get('sign_in');
    return word === null ? undefined : PROBLEMS[word] ?? PROBLEMS.failed;
  });
  // The next reload should not show it again
  useEffect(() => { if (problem) window.history.replaceState(null, '', window.location.pathname); }, [problem]);

  return (
    <Card className="max-w-md mx-auto mt-8 p-6 space-y-5">
      <div>
        <h1 className="text-lg font-semibold text-surface-900 dark:text-white">Sign in to SnapLLM</h1>
        <p className="text-surface-500">Use your {provider} account.</p>
      </div>
      {problem && <Alert variant="error">{problem}</Alert>}
      <Button className="w-full" leftIcon={<LogIn className="w-4 h-4" />} onClick={signIn}>Sign in with {provider}</Button>
      <details>
        <summary className="cursor-pointer text-sm text-surface-600 dark:text-surface-300">Use an API key instead</summary>
        <div className="mt-3 space-y-3"><ConnectWithKey label="API key" /></div>
      </details>
    </Card>
  );
}
