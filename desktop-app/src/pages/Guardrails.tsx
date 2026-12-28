// ============================================================================
// SnapLLM - Guardrails
// What happens when a request has secrets or personal data
// ============================================================================

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import {
  getGuardrails, handleApiError, saveGuardrails, testGuardrails,
  type GuardrailAction, type GuardrailReach, type GuardrailRule, type GuardrailSettings,
} from '../lib/api';
import { Alert, Button, Card, Select, Spinner, Textarea } from '../components/ui';

const RULES: Array<{ id: GuardrailRule; label: string; text: string }> = [
  { id: 'secrets', label: 'API keys and other secrets', text: 'Keys of well-known services, private keys, sign-in tokens, and passwords in addresses' },
  { id: 'cards', label: 'Payment cards', text: 'Card numbers with a valid check digit' },
  { id: 'ibans', label: 'Bank accounts', text: 'IBANs with a valid check number' },
  { id: 'us_ssn', label: 'US social security numbers', text: 'Written as 123-45-6789' },
  { id: 'emails', label: 'Email addresses', text: 'For example ann@example.com' },
  { id: 'words', label: 'Your own words', text: 'The list below, such as names of projects or customers' },
];
const ACTIONS: Array<{ value: GuardrailAction; label: string }> = [
  { value: 'off', label: 'Allow' },
  { value: 'mask', label: 'Mask' },
  { value: 'block', label: 'Refuse request' },
];
const REACH: Array<{ value: GuardrailReach; label: string; hint: string }> = [
  { value: 'cloud', label: 'Models in the cloud', hint: 'Models on this server and in your network get the full text.' },
  { value: 'servers', label: 'All models on other servers', hint: 'Only models on this server get the full text.' },
  { value: 'all', label: 'All models', hint: 'Also those on this server.' },
];
const RECOMMENDED: Partial<Record<GuardrailRule, GuardrailAction>> = {
  secrets: 'mask', cards: 'mask', ibans: 'mask', us_ssn: 'mask',
};

export default function Guardrails() {
  const queryClient = useQueryClient();
  const [words, setWords] = useState<string | null>(null);  // Null while there are no changes
  const [text, setText] = useState('');

  const { data, error, isLoading } = useQuery({ queryKey: ['guardrails'], queryFn: getGuardrails, refetchInterval: 10000 });
  const save = useMutation({
    mutationFn: (settings: GuardrailSettings) => saveGuardrails(settings),
    onSuccess: (_, settings) => { if (settings.words) setWords(null); },
    onSettled: () => { test.reset(); return queryClient.invalidateQueries({ queryKey: ['guardrails'] }); },
  });
  const test = useMutation({ mutationFn: testGuardrails });

  const problem = error ?? save.error;
  const locked = save.isPending || Boolean(data?.problem);
  const allOff = data && RULES.every(({ id }) => data.rules[id] === 'off');

  return (
    <div className="space-y-6">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Guardrails</h1>
        <p className="text-surface-500 max-w-3xl">
          Keep secrets and personal data away from models. A masked value is replaced before the model gets the
          text, for example with [email address 1 removed].
        </p>
      </div>

      {problem && <Alert variant="error">{handleApiError(problem)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}
      {data?.problem && (
        <Alert variant="error" title="Nothing is sent to other servers">The saved rules could not be read. {data.problem}</Alert>
      )}

      {data && !data.problem && allOff && (
        <Alert variant="info" title="All rules are off">
          <p>Requests are not checked. A good start is to mask secrets, cards, bank accounts and social security numbers.</p>
          <Button className="mt-3" size="sm" disabled={locked} onClick={() => save.mutate({ rules: RECOMMENDED })}>Turn on these rules</Button>
        </Alert>
      )}

      {data && (
        <Card className="p-5">
          <div className="max-w-md mb-4">
            <Select
              label="Check requests to"
              value={data.applies_to}
              disabled={locked}
              onChange={(event) => save.mutate({ applies_to: event.target.value as GuardrailReach })}
              options={REACH}
              hint={REACH.find(({ value }) => value === data.applies_to)?.hint}
            />
          </div>
          <ul className="divide-y divide-surface-200 dark:divide-surface-700">
            {RULES.map(({ id, label, text: description }) => {
              const { masked, blocked } = data.counts[id];
              return (
                <li key={id} className="py-4 flex flex-wrap items-center justify-between gap-4">
                  <div className="min-w-0 flex-1 basis-64">
                    <h2 className="font-medium text-surface-900 dark:text-white">{label}</h2>
                    <p className="text-sm text-surface-500">{description}</p>
                    {(masked > 0 || blocked > 0) && (
                      <p className="text-sm text-surface-500">
                        Since the server started: {[
                          masked > 0 && `${masked.toLocaleString()} masked`,
                          blocked > 0 && `${blocked.toLocaleString()} ${blocked === 1 ? 'request' : 'requests'} refused`,
                        ].filter(Boolean).join(', ')}
                      </p>
                    )}
                  </div>
                  <div className="w-44">
                    <Select
                      aria-label={label}
                      value={data.rules[id]}
                      disabled={locked}
                      onChange={(event) => save.mutate({ rules: { [id]: event.target.value as GuardrailAction } })}
                      options={ACTIONS}
                    />
                  </div>
                </li>
              );
            })}
          </ul>
        </Card>
      )}

      {data && (
        <Card className="p-5">
          <form
            className="space-y-4"
            onSubmit={(event) => { event.preventDefault(); if (words !== null) save.mutate({ words: words.split('\n').filter((word) => word.trim()) }); }}
          >
            <Textarea
              label="Words and phrases"
              rows={4}
              value={words ?? data.words.join('\n')}
              disabled={locked}
              onChange={(event) => setWords(event.target.value)}
              placeholder="One word or phrase per line"
              spellCheck={false}
              hint="Capital and small letters are the same. Parts of longer words are not found."
            />
            {data.rules.words === 'off' && (words ?? data.words.join('')).trim() !== '' && (
              <p className="text-sm text-surface-500">These words are allowed at the moment. Choose Mask or Refuse request above.</p>
            )}
            <Button type="submit" disabled={words === null || locked} isLoading={save.isPending && Boolean(save.variables?.words)}>Save words</Button>
          </form>
        </Card>
      )}

      {data && !data.problem && (
        <Card className="p-5">
          <form className="space-y-4" onSubmit={(event) => { event.preventDefault(); if (text.trim()) test.mutate(text); }}>
            <Textarea
              label="Try it"
              rows={3}
              value={text}
              onChange={(event) => { setText(event.target.value); test.reset(); }}
              placeholder="Paste a text to see what a model would get"
              maxLength={20000}
              hint="No model gets this text, and it is not stored."
            />
            <Button type="submit" variant="secondary" disabled={!text.trim()} isLoading={test.isPending}>Check text</Button>
          </form>
          <div role="status" className="mt-4 empty:mt-0">
            {test.data && (test.data.blocked ? (
              <Alert variant="warning" title="The request would be refused">{test.data.message}</Alert>
            ) : Object.keys(test.data.found).length === 0 ? (
              <Alert variant="info">Nothing was found. The model would get the text as it is.</Alert>
            ) : (
              <Alert variant="success" title="The model would get">
                <p className="whitespace-pre-wrap break-words">{test.data.text}</p>
              </Alert>
            ))}
          </div>
          {test.error && <Alert variant="error" className="mt-4">{handleApiError(test.error)}</Alert>}
        </Card>
      )}

      <p className="text-sm text-surface-500 max-w-3xl">
        Guardrails help against mistakes. They do not find everything, such as most passwords, names and phone numbers,
        and they do not check pictures or the replies of models.
      </p>
    </div>
  );
}
