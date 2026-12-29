// Sends to a monitoring tool how long requests took and which models were tried

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Send, Settings2 } from 'lucide-react';
import { getTraces, handleApiError, saveTraces, testTraces, type TraceState } from '../lib/api';
import { Alert, Button, Card, Input, Modal, Select, Textarea, Toggle } from './ui';

const PERCENTS = [1, 5, 10, 25, 50, 100];

/** Lines of "Name: value". Returns null if one is not like that. */
const readHeaders = (text: string): Record<string, string> | null => {
  const headers: Record<string, string> = {};
  for (const line of text.split('\n').map((each) => each.trim()).filter(Boolean)) {
    const colon = line.indexOf(':');
    const value = line.slice(colon + 1).trim();
    if (colon < 1 || !value) return null;
    headers[line.slice(0, colon).trim()] = value;
  }
  return headers;
};

export default function TracesCard() {
  const queryClient = useQueryClient();
  const [editing, setEditing] = useState(false);
  const { data, error } = useQuery({ queryKey: ['traces'], queryFn: getTraces, refetchInterval: 5000, retry: false });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['traces'] });
  const toggle = useMutation({ mutationFn: (enabled: boolean) => saveTraces({ enabled }), onSettled: reload });
  const test = useMutation({ mutationFn: testTraces, onSettled: reload });
  const problem = error ?? toggle.error ?? test.error;
  const ready = Boolean(data?.url);

  return (
    <Card className="space-y-4">
      <div className="flex items-start justify-between gap-4">
        <div>
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Traces</h2>
          <p className="text-sm text-surface-500">
            Show in Jaeger, Grafana or another tool with OpenTelemetry how long each request took and which models were tried.
            Traces have no prompts, no replies and no API keys.
          </p>
        </div>
        {ready && (
          <Toggle
            checked={data?.enabled ?? false}
            onChange={(enabled) => toggle.mutate(enabled)}
            disabled={toggle.isPending}
            ariaLabel="Send traces"
          />
        )}
      </div>

      {problem && <Alert variant="error">{handleApiError(problem)}</Alert>}
      {data?.problem && <Alert variant="warning" title="Problem with the last traces">{data.problem}</Alert>}
      {test.isSuccess && test.data === null && !data?.problem && <Alert variant="success">The test arrived.</Alert>}

      {data && ready && (
        <p className="text-sm text-surface-600 dark:text-surface-400 break-words">
          {data.enabled ? 'Sent to' : 'Off. Would be sent to'} {data.sends_to}
          {data.percent < 100 && ` for ${data.percent}% of requests`}.
          {data.enabled && ` Since the start: ${data.sent.toLocaleString()} sent`}
          {data.enabled && data.waiting > 0 && `, ${data.waiting.toLocaleString()} waiting`}
          {data.enabled && data.dropped > 0 && `, ${data.dropped.toLocaleString()} lost`}
          {data.enabled && '.'}
        </p>
      )}

      <div className="flex flex-wrap gap-2">
        <Button variant="secondary" disabled={!data} onClick={() => setEditing(true)}>
          <Settings2 className="w-4 h-4" />
          {ready ? 'Change traces' : 'Set up traces'}
        </Button>
        {ready && (
          <Button variant="secondary" isLoading={test.isPending} onClick={() => test.mutate()}>
            <Send className="w-4 h-4" />
            Send test
          </Button>
        )}
      </div>

      {editing && data && (
        <TracesForm
          state={data}
          onClose={() => setEditing(false)}
          onSaved={() => { setEditing(false); test.reset(); reload(); }}
        />
      )}
    </Card>
  );
}

function TracesForm({ state, onClose, onSaved }: { state: TraceState; onClose: () => void; onSaved: () => void }) {
  const [url, setUrl] = useState(state.url);
  const [percent, setPercent] = useState(state.percent);
  const [text, setText] = useState('');
  const [remove, setRemove] = useState(false);
  const headers = readHeaders(text);
  const badHeaders = !remove && headers === null;
  const invalid = !url.trim() || badHeaders;
  const percents = PERCENTS.includes(percent) ? PERCENTS : [...PERCENTS, percent].sort((a, b) => a - b);
  const save = useMutation({
    mutationFn: () => saveTraces({
      url: url.trim(), percent,
      ...(state.url ? {} : { enabled: true }),
      ...(remove ? { headers: {} } : text.trim() && headers ? { headers } : {}),
    }),
    onSuccess: onSaved,
  });

  return (
    <Modal
      isOpen
      onClose={onClose}
      title={state.url ? 'Change traces' : 'Set up traces'}
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="traces-form" disabled={invalid} isLoading={save.isPending}>
            {state.url ? 'Save' : 'Send traces'}
          </Button>
        </>
      )}
    >
      <form
        id="traces-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}
      >
        {!state.https_supported && (
          <Alert variant="warning">This build of SnapLLM cannot use https:// addresses, only http:// in your own network.</Alert>
        )}
        <Input
          label="Address"
          value={url}
          onChange={(e) => setUrl(e.target.value)}
          placeholder="http://localhost:4318"
          maxLength={2000}
          autoComplete="off"
          spellCheck={false}
          autoFocus
          hint="Of a tool that reads OTLP over HTTP. Its port is usually 4318, not 4317."
        />
        <Select
          label="Requests to record"
          value={String(percent)}
          onChange={(e) => setPercent(Number(e.target.value))}
          options={percents.map((value) => ({ value: String(value), label: value === 100 ? 'All' : `${value}%` }))}
          hint="Fewer keep the tool small when there are many requests."
        />
        <div>
          <Textarea
            label="Headers (optional)"
            rows={2}
            value={text}
            onChange={(e) => setText(e.target.value)}
            disabled={remove}
            placeholder={state.headers.length > 0 ? 'Leave empty to keep the current ones' : 'Authorization: Bearer ...'}
            autoComplete="off"
            spellCheck={false}
            error={badHeaders ? 'Write each header in its own line, like "Name: value".' : undefined}
            hint="For tools that need a key. One in each line. Stored encrypted and not shown again."
          />
          {(state.headers.length > 0 || state.headers_unreadable) && (
            <label className="flex items-start gap-3 cursor-pointer mt-3">
              <input type="checkbox" className="mt-1" checked={remove} onChange={(e) => setRemove(e.target.checked)} />
              <span className="text-surface-900 dark:text-white">Delete the saved headers{state.headers.length > 0 && ` (${state.headers.join(', ')})`}</span>
            </label>
          )}
        </div>
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}
