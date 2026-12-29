// Tools that a model wants to use, with the decision of the person

import { Check, Wrench, X } from 'lucide-react';
import { readArguments, splitName, visible, type ToolCall } from '../lib/tools';
import { Badge, Button } from './ui';

const STATES = {
  waiting: { label: 'Waiting for you', variant: 'warning' },
  running: { label: 'Running', variant: 'info' },
  done: { label: 'Done', variant: 'success' },
  failed: { label: 'Failed', variant: 'error' },
  denied: { label: 'Not allowed', variant: 'default' },
} as const;

const shown = (value: unknown) => visible(typeof value === 'string' ? value : JSON.stringify(value, null, 2));

export default function ToolCalls({ calls, disabled, onAllow, onDeny }: {
  calls: ToolCall[];
  disabled: boolean;
  onAllow: (call: ToolCall) => void;
  onDeny: (call: ToolCall) => void;
}) {
  return (
    <ul className="space-y-3 mt-2 text-left" aria-label="Tools">
      {calls.map((call) => {
        const { server, tool } = splitName(call.name);
        const input = readArguments(call.arguments);
        const fields = Object.entries(input ?? {});
        return (
          <li key={call.id} className="rounded-xl border border-surface-200 dark:border-surface-700 bg-white dark:bg-surface-900 p-4 text-sm">
            <div className="flex flex-wrap items-center gap-2">
              <Wrench className="w-4 h-4 text-surface-500" aria-hidden />
              <span className="font-medium text-surface-900 dark:text-white break-all">{visible(tool)}</span>
              {server && <span className="text-surface-500 break-all">from {visible(server)}</span>}
              <Badge variant={STATES[call.state].variant}>{STATES[call.state].label}</Badge>
            </div>
            {fields.length > 0 ? (
              <dl className="mt-3 space-y-2 max-h-64 overflow-y-auto" tabIndex={0} aria-label="What is sent">
                {fields.map(([name, value]) => (
                  <div key={name}>
                    <dt className="text-surface-500 break-all">{visible(name)}</dt>
                    <dd className="font-mono text-xs whitespace-pre-wrap break-words text-surface-900 dark:text-surface-100">{shown(value)}</dd>
                  </div>
                ))}
              </dl>
            ) : (
              <p className="mt-2 text-surface-500">{input ? 'Nothing is sent with it.' : 'The model wrote something that is not valid, or a number that is too long.'}</p>
            )}
            {call.state === 'waiting' && (
              <div className="mt-3 flex flex-wrap items-center gap-2">
                <Button size="sm" disabled={disabled || !input} onClick={() => onAllow(call)}>
                  <Check className="w-4 h-4" />Allow once
                </Button>
                <Button size="sm" variant="secondary" disabled={disabled} onClick={() => onDeny(call)}>
                  <X className="w-4 h-4" />Do not allow
                </Button>
              </div>
            )}
            {call.result && (
              <details className="mt-3">
                <summary className="cursor-pointer text-surface-600 dark:text-surface-300">{call.state === 'failed' ? 'What went wrong' : 'Result'}</summary>
                <pre tabIndex={0} aria-label="Result" className="mt-2 max-h-64 overflow-auto whitespace-pre-wrap break-words font-mono text-xs text-surface-700 dark:text-surface-300">{visible(call.result)}</pre>
              </details>
            )}
          </li>
        );
      })}
    </ul>
  );
}
