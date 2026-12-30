// ============================================================================
// SnapLLM - Audit Log
// Who changed what, and which keys were refused
// ============================================================================

import { useState } from 'react';
import { useQuery } from '@tanstack/react-query';
import { ScrollText } from 'lucide-react';
import { getAudit, handleApiError, type AuditEntry } from '../lib/api';
import { Alert, Badge, Card, EmptyState, Select, Spinner } from '../components/ui';

const ACTIONS: Record<string, string> = {
  'config.update': 'Changed settings',
  'admin_key.replace': 'Replaced the admin key',
  'sign_in': 'Signed in',
  'sign_out': 'Signed out',
  'sign_on.save': 'Changed single sign-on',
  'person.update': 'Changed a person',
  'scim.start': 'Made a token for the login provider',
  'scim.stop': 'Turned off messages from the login provider',
  'scim.access_ended': 'Ended the access of a person',
  'scim.access_restored': 'Allowed a person to sign in again',
  'server.restart': 'Restarted SnapLLM',
  'guardrails.save': 'Changed guardrails',
  'saved_replies.clear': 'Deleted saved answers',
  'alerts.save': 'Changed when limits are reported',
  'traces.save': 'Changed where traces are sent',
  'webhook.create': 'Added a webhook',
  'webhook.update': 'Changed a webhook',
  'webhook.delete': 'Deleted a webhook',
  'key.create': 'Created an API key',
  'key.update': 'Changed an API key',
  'key.renew': 'Renewed an API key',
  'key.delete': 'Deleted an API key',
  'personal_key.create': 'Created a personal API key',
  'personal_key.renew': 'Renewed a personal API key',
  'personal_key.delete': 'Deleted a personal API key',
  'route.save': 'Saved a route',
  'route.delete': 'Deleted a route',
  'collection.create': 'Created a document collection',
  'collection.update': 'Changed a document collection',
  'collection.delete': 'Deleted a document collection',
  'document.add': 'Added a document',
  'document.delete': 'Deleted a document',
  'server.save': 'Saved a server',
  'server.delete': 'Deleted a server',
  'tool_server.save': 'Saved a tool server',
  'tool_server.allow': 'Chose which tools are allowed',
  'tool_server.delete': 'Deleted a tool server',
  'tool.call': 'Used a tool',
  'backup.create': 'Created a backup',
  'backup.restore': 'Restored a backup',
  'model.load': 'Loaded a model',
  'model.switch': 'Selected a model',
  'model.unload': 'Unloaded a model',
  'context.create': 'Added a context',
  'context.delete': 'Deleted a context',
  'access.wrong_key': 'Used a wrong API key',
  'access.many_wrong_keys': 'Used too many wrong API keys',
  'access.ended_key': 'Used an API key that has ended',
  'access.key_from_wrong_address': 'Used an API key from an address that is not allowed',
};

const LIMITS = [100, 500, 1000].map((limit) => ({ value: String(limit), label: `Latest ${limit.toLocaleString()}` }));

const result = ({ status }: AuditEntry): { label: string; variant: 'success' | 'warning' | 'error' } => {
  if (status < 400) return { label: 'Done', variant: 'success' };
  if (status === 401 || status === 403 || status === 429) return { label: 'Refused', variant: 'error' };
  return { label: 'Failed', variant: 'warning' };
};

export default function Audit() {
  const [limit, setLimit] = useState('100');
  const { data: entries, error, isLoading } = useQuery({
    queryKey: ['audit', limit],
    queryFn: () => getAudit(Number(limit)),
    refetchInterval: 15000,
    placeholderData: (previous) => previous,
  });

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-end justify-between gap-4">
        <div className="max-w-2xl">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Audit Log</h1>
          <p className="text-surface-500">
            Changes to SnapLLM, used tools and refused API keys, newest first. Prompts, replies and keys are not recorded.
          </p>
        </div>
        <div className="w-44">
          <Select label="Entries" options={LIMITS} value={limit} onChange={(event) => setLimit(event.target.value)} />
        </div>
      </div>
      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}
      {entries?.length === 0 && (
        <Card>
          <EmptyState icon={<ScrollText className="w-8 h-8" />} title="Nothing yet" description="The first change appears here." />
        </Card>
      )}
      {entries && entries.length > 0 && (
        <Card tabIndex={0} role="region" aria-label="Audit log" className="p-0 overflow-x-auto">
          <table className="w-full text-sm text-left">
            <thead className="text-surface-500 border-b border-surface-200 dark:border-surface-700">
              <tr>
                {['Time', 'Who', 'What', 'Result', 'Address'].map((title) => (
                  <th key={title} scope="col" className="px-4 py-3 font-medium whitespace-nowrap">{title}</th>
                ))}
              </tr>
            </thead>
            <tbody className="divide-y divide-surface-100 dark:divide-surface-800">
              {entries.map((entry) => (
                <tr key={`${entry.request_id}-${entry.action}`} className="align-top text-surface-900 dark:text-surface-100">
                  <td className="px-4 py-3 whitespace-nowrap">{new Date(entry.time).toLocaleString()}</td>
                  <td className="px-4 py-3 break-words">{entry.actor_name || 'Unknown'}</td>
                  <td className="px-4 py-3">
                    {ACTIONS[entry.action] ?? entry.action}
                    {entry.target && <span className="block text-surface-500 break-all">{entry.target}</span>}
                  </td>
                  <td className="px-4 py-3">
                    <Badge variant={result(entry).variant}>{result(entry).label}</Badge>
                  </td>
                  <td className="px-4 py-3 font-mono text-xs whitespace-nowrap">{entry.address}</td>
                </tr>
              ))}
            </tbody>
          </table>
        </Card>
      )}
    </div>
  );
}
