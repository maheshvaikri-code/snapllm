// ============================================================================
// SnapLLM - Audit Log
// Who changed what, and which keys were refused
// ============================================================================

import { useEffect, useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { Download, ScrollText, ShieldCheck } from 'lucide-react';
import { checkAudit, getAudit, getAuditCsv, handleApiError, type AuditCheck, type AuditEntry, type AuditProblem } from '../lib/api';
import { useMe } from '../lib/roles';
import AuditForwardingCard from '../components/AuditForwardingCard';
import { Alert, Badge, Button, Card, EmptyState, Input, Select, Spinner } from '../components/ui';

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
  'audit_forwarding.save': 'Changed where the audit log is copied to',
  'audit_forwarding.end': 'Ended copying the audit log to a place',
  'audit_forwarding.changed_outside': 'Settings for copies of the audit log were changed in the file or restored',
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
  'model.download': 'Started a model download',
  'model.download_remove': 'Removed a model download',
  'hugging_face_token.save': 'Saved a Hugging Face token',
  'hugging_face_token.delete': 'Deleted the Hugging Face token',
  'model.switch': 'Selected a model',
  'model.unload': 'Unloaded a model',
  'context.create': 'Added a context',
  'context.delete': 'Deleted a context',
  'access.wrong_key': 'Used a wrong API key',
  'access.many_wrong_keys': 'Used too many wrong API keys',
  'access.not_listed': 'More entries were left out',
  'access.ended_key': 'Used an API key that has ended',
  'access.key_from_wrong_address': 'Used an API key from an address that is not allowed',
};

/** The first part of the action */
const SUBJECTS = [
  ['', 'Everything'], ['access', 'Refused API keys'], ['key', 'API keys'], ['personal_key', 'Personal API keys'], ['sign_in', 'Sign-ins'],
  ['person', 'People'], ['scim', 'Reports of the login provider'], ['team', 'Teams'], ['config', 'Settings'], ['audit_forwarding', 'Copies of this log'], ['route', 'Routes'],
  ['server', 'Servers'], ['tool_server', 'Tool servers'], ['tool', 'Used tools'], ['model', 'Models'], ['backup', 'Backups'],
].map(([value, label]) => ({ value, label }));
const RESULTS = [
  { value: '', label: 'All' }, { value: 'done', label: 'Done' }, { value: 'refused', label: 'Refused' }, { value: 'failed', label: 'Failed' },
];
const PERIODS = [
  { value: '', label: 'All' }, { value: '1', label: 'Today' }, { value: '7', label: '7 days' }, { value: '30', label: '30 days' },
  { value: '90', label: '90 days' },
];
const LIMITS = [100, 500, 1000].map((limit) => ({ value: String(limit), label: `Latest ${limit.toLocaleString()}` }));

const result = ({ status }: AuditEntry): { label: string; variant: 'success' | 'warning' | 'error' } => {
  if (status < 400) return { label: 'Done', variant: 'success' };
  if (status === 401 || status === 403 || status === 429) return { label: 'Refused', variant: 'error' };
  return { label: 'Failed', variant: 'warning' };
};

const count = (number: number) => `${number.toLocaleString()} ${number === 1 ? 'entry' : 'entries'}`;

const describe = ({ kind, entries, after }: AuditProblem): string => {
  const what = {
    changed: `${count(entries)} changed`,
    missing: `${count(entries)} missing`,
    order: `${count(entries)} copied or moved`,
    restarted: 'The numbering starts again, so older entries may have been removed',
    start: 'The file that says where the log begins is missing or was changed, so older entries may have been removed',
    unprotected: `${count(entries)} added without a checksum`,
  }[kind];
  if (kind === 'start') return what;
  return `${what}, ${after ? `after ${new Date(after).toLocaleString()}` : 'at the beginning'}`;
};

function CheckResult({ check, onClose }: { check: AuditCheck; onClose: () => void }) {
  const total = check.logs.reduce((sum, log) => sum + log.good, 0);
  const earlier = check.logs.reduce((sum, log) => sum + log.earlier, 0);
  const problems = check.logs.flatMap((log) => log.problems.map((problem) => ({ log: log.log, text: describe(problem) })));
  const more = check.logs.reduce((sum, log) => sum + log.problem_count, 0) - Math.min(problems.length, 10);
  const since = check.logs[0]?.protected_since;
  if (check.intact === null) {
    return (
      <Alert variant="warning" title="The log cannot be checked" onClose={onClose}>
        The encryption key cannot be read, so new entries have no checksums. The output of the server has the reason.
      </Alert>
    );
  }
  return (
    <Alert
      variant={check.intact ? 'success' : 'error'}
      title={check.intact ? 'No tampering found' : 'The log is not as SnapLLM wrote it'}
      onClose={onClose}
    >
      <div className="space-y-2">
        {problems.length > 0 && (
          <ul className="list-disc pl-5">
            {problems.slice(0, 10).map(({ log, text }, index) => (
              <li key={index}>{log === 'tools' ? 'Everyday use: ' : ''}{text}</li>
            ))}
            {more > 0 && <li>And {more.toLocaleString()} more</li>}
          </ul>
        )}
        {!check.intact && (
          <p>Somebody may have changed the files. A crash, a full disk or a new encryption key can also be the reason.</p>
        )}
        <p>
          {count(total)} checked{since && `, protected since ${new Date(since).toLocaleString()}`}.
          {earlier > 0 && ` ${count(earlier)} from before that cannot be checked.`}
          {check.logs[0]?.last_number > 0 && ` The last change has number ${check.logs[0].last_number.toLocaleString()}. Note it elsewhere to notice later if the end was cut off.`}
        </p>
      </div>
    </Alert>
  );
}

export default function Audit() {
  const role = useMe()?.role;
  const [limit, setLimit] = useState('100');
  const [text, setText] = useState('');
  const [action, setAction] = useState('');
  const [outcome, setOutcome] = useState('');
  const [period, setPeriod] = useState('');
  const [searched, setSearched] = useState('');
  useEffect(() => {
    const timer = setTimeout(() => setSearched(text.trim()), 300);  // Not for each letter
    return () => clearTimeout(timer);
  }, [text]);
  const midnight = new Date();
  midnight.setHours(0, 0, 0, 0);
  midnight.setDate(midnight.getDate() - Number(period || 1) + 1);
  const search = {
    text: searched,
    action,
    result: outcome,
    from: period ? `${midnight.toISOString().slice(0, 19)}Z` : '',
  };
  const filtered = Object.values(search).some(Boolean);
  const { data: entries, error, isLoading } = useQuery({
    queryKey: ['audit', limit, search],
    queryFn: ({ signal }) => getAudit(Number(limit), search, signal),
    refetchInterval: 15000,
    placeholderData: (previous) => previous,
  });
  const check = useMutation({ mutationFn: checkAudit });
  const download = useMutation({
    mutationFn: () => getAuditCsv(search),
    onSuccess: (file) => {
      const url = URL.createObjectURL(file);
      const link = document.createElement('a');
      link.href = url;
      link.download = `snapllm-audit-${new Date().toISOString().slice(0, 10)}.csv`;
      link.click();
      setTimeout(() => URL.revokeObjectURL(url), 1000);
    },
  });
  const problem = error ?? check.error ?? download.error;

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-end justify-between gap-4">
        <div className="max-w-2xl">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Audit Log</h1>
          <p className="text-surface-500">
            Changes to SnapLLM, used tools and refused API keys, newest first. Prompts, replies and keys are not recorded.
          </p>
        </div>
        <div className="flex flex-wrap gap-3">
          <Button variant="secondary" leftIcon={<ShieldCheck className="w-4 h-4" />} isLoading={check.isPending} onClick={() => check.mutate()}>
            Check for tampering
          </Button>
          <Button variant="secondary" leftIcon={<Download className="w-4 h-4" />} isLoading={download.isPending} disabled={!entries?.length}
            onClick={() => download.mutate()}>
            Download CSV
          </Button>
        </div>
      </div>
      {role === 'admin' && <AuditForwardingCard />}
      <div className="flex flex-wrap items-end gap-3">
        <div className="w-64">
          <Input label="Search" type="search" maxLength={100} placeholder="Name, address or request" value={text} onChange={(event) => setText(event.target.value)} />
        </div>
        <div className="w-56">
          <Select label="About" options={SUBJECTS} value={action} onChange={(event) => setAction(event.target.value)} />
        </div>
        <div className="w-32">
          <Select label="Result" options={RESULTS} value={outcome} onChange={(event) => setOutcome(event.target.value)} />
        </div>
        <div className="w-32">
          <Select label="Period" options={PERIODS} value={period} onChange={(event) => setPeriod(event.target.value)} />
        </div>
        <div className="w-40">
          <Select label="Entries" options={LIMITS} value={limit} onChange={(event) => setLimit(event.target.value)} />
        </div>
      </div>
      {problem && <Alert variant="error">{handleApiError(problem)}</Alert>}
      {check.data && <CheckResult check={check.data} onClose={() => check.reset()} />}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}
      {entries?.length === 0 && (
        <Card>
          <EmptyState
            icon={<ScrollText className="w-8 h-8" />}
            title={filtered ? 'Nothing found' : 'Nothing yet'}
            description={filtered ? 'Try fewer or other filters.' : 'The first change appears here.'}
          />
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
