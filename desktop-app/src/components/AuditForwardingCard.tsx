// Sends new entries of the audit log to another place, such as Splunk

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Send, Settings2 } from 'lucide-react';
import {
  getAuditForwarding, handleApiError, saveAuditForwarding, testAuditForwarding, type AuditForwardingFormat, type AuditForwardingState,
} from '../lib/api';
import { readHeaders } from '../lib/headers';
import { Alert, Button, Card, Input, Modal, Select, Textarea, Toggle } from './ui';

const FORMATS: Record<AuditForwardingFormat, { label: string; address: string; hint: string; header: string }> = {
  opentelemetry: {
    label: 'OpenTelemetry or Grafana Loki', address: 'http://localhost:4318', header: 'Authorization: Bearer ...',
    hint: 'Of a collector with OTLP over HTTP. For Loki, end it with /otlp/v1/logs.',
  },
  splunk: {
    label: 'Splunk', address: 'https://splunk.example.com:8088', header: 'Authorization: Splunk ...',
    hint: 'Of the HTTP Event Collector. Its port is usually 8088.',
  },
  elasticsearch: {
    label: 'Elasticsearch or OpenSearch', address: 'https://elastic.example.com:9200', header: 'Authorization: ApiKey ...',
    hint: 'Entries go to logs-snapllm-default. For another index, add its name, like /my-index.',
  },
  json: {
    label: 'Another program (JSON)', address: 'https://logs.example.com/snapllm', header: 'Authorization: Bearer ...',
    hint: 'It gets a list of entries as JSON. Works with Vector, Fluent Bit and Logstash.',
  },
};

export default function AuditForwardingCard() {
  const queryClient = useQueryClient();
  const [editing, setEditing] = useState(false);
  const { data, error } = useQuery({ queryKey: ['audit-forwarding'], queryFn: getAuditForwarding, refetchInterval: 5000, retry: false });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['audit-forwarding'] });
  const toggle = useMutation({ mutationFn: (enabled: boolean) => saveAuditForwarding({ enabled }), onSettled: reload });
  const test = useMutation({ mutationFn: testAuditForwarding, onSettled: reload });
  const problem = error ?? toggle.error ?? test.error;
  const ready = Boolean(data?.url);

  return (
    <Card className="space-y-4">
      <div className="flex items-start justify-between gap-4">
        <div>
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Copy to another place</h2>
          <p className="text-sm text-surface-500">
            Send each new entry to Splunk, Elasticsearch, Grafana Loki or another program. Whoever changes the log here then cannot hide it there.
          </p>
        </div>
        {ready && (
          <Toggle
            checked={data?.enabled ?? false}
            onChange={(enabled) => toggle.mutate(enabled)}
            disabled={toggle.isPending}
            ariaLabel="Send new entries"
          />
        )}
      </div>

      {problem && <Alert variant="error">{handleApiError(problem)}</Alert>}
      {data?.problem && (
        <Alert variant="warning" title="Problem with sending entries">
          {data.problem}{data.enabled && data.waiting > 0 && '. SnapLLM keeps trying, and the entries wait'}
        </Alert>
      )}
      {test.isSuccess && (test.data === null
        ? <Alert variant="success">The test arrived.</Alert>
        : test.data !== data?.problem && <Alert variant="error" title="The test did not arrive">{test.data}</Alert>)}

      {data && ready && (
        <p className="text-sm text-surface-600 dark:text-surface-400 break-words">
          {data.enabled ? 'Sent to' : 'Off. Would be sent to'} {data.sends_to}.
          {data.enabled && ` Since the start: ${data.sent.toLocaleString()} sent`}
          {data.enabled && data.lost > 0 && `, ${data.lost.toLocaleString()} lost`}
          {data.enabled && '.'}
          {data.waiting > 0 && ` ${data.waiting.toLocaleString()} waiting${data.enabled ? '' : ' until you turn it on'}.`}
        </p>
      )}

      <div className="flex flex-wrap gap-2">
        <Button variant="secondary" disabled={!data} onClick={() => setEditing(true)}>
          <Settings2 className="w-4 h-4" />
          {ready ? 'Change place' : 'Choose a place'}
        </Button>
        {ready && (
          <Button variant="secondary" isLoading={test.isPending} onClick={() => test.mutate()}>
            <Send className="w-4 h-4" />
            Send test
          </Button>
        )}
      </div>

      {editing && data && (
        <ForwardingForm
          state={data}
          onClose={() => setEditing(false)}
          onSaved={() => { setEditing(false); test.reset(); reload(); }}
        />
      )}
    </Card>
  );
}

function ForwardingForm({ state, onClose, onSaved }: { state: AuditForwardingState; onClose: () => void; onSaved: () => void }) {
  const [format, setFormat] = useState(state.format);
  const [url, setUrl] = useState(state.url);
  const [text, setText] = useState('');
  const [remove, setRemove] = useState(false);
  const headers = readHeaders(text);
  const badHeaders = !remove && headers === null;
  const invalid = !url.trim() || badHeaders;
  const save = useMutation({
    mutationFn: () => saveAuditForwarding({
      format, url: url.trim(),
      ...(state.url ? {} : { enabled: true }),
      ...(remove ? { headers: {} } : text.trim() && headers ? { headers } : {}),
    }),
    onSuccess: onSaved,
  });

  return (
    <Modal
      isOpen
      onClose={onClose}
      title={state.url ? 'Change where entries go' : 'Copy the audit log to another place'}
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="forwarding-form" disabled={invalid} isLoading={save.isPending}>
            {state.url ? 'Save' : 'Send entries'}
          </Button>
        </>
      )}
    >
      <form
        id="forwarding-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}
      >
        {!state.https_supported && (
          <Alert variant="warning">This build of SnapLLM cannot use https:// addresses, only http:// in your own network.</Alert>
        )}
        <Select
          label="Program"
          value={format}
          onChange={(e) => setFormat(e.target.value as AuditForwardingFormat)}
          options={Object.entries(FORMATS).map(([value, { label }]) => ({ value, label }))}
        />
        <Input
          label="Address"
          value={url}
          onChange={(e) => setUrl(e.target.value)}
          placeholder={FORMATS[format].address}
          maxLength={2000}
          autoComplete="off"
          spellCheck={false}
          hint={FORMATS[format].hint}
        />
        <div>
          <Textarea
            label="Headers (optional)"
            rows={2}
            value={text}
            onChange={(e) => setText(e.target.value)}
            disabled={remove}
            placeholder={state.headers.length > 0 ? 'Leave empty to keep the current ones' : FORMATS[format].header}
            autoComplete="off"
            spellCheck={false}
            error={badHeaders ? 'Write each header in its own line, like "Name: value".' : undefined}
            hint={`For the key or token, like "${FORMATS[format].header}". Stored encrypted and not shown again.`}
          />
          {(state.headers.length > 0 || state.headers_unreadable) && (
            <label className="flex items-start gap-3 cursor-pointer mt-3">
              <input type="checkbox" className="mt-1" checked={remove} onChange={(e) => setRemove(e.target.checked)} />
              <span className="text-surface-900 dark:text-white">Delete the saved headers{state.headers.length > 0 && ` (${state.headers.join(', ')})`}</span>
            </label>
          )}
        </div>
        <p className="text-sm text-surface-500">
          Entries have names of people and keys, and addresses of clients, but no keys, prompts or replies.
          {!state.url && ' Sending begins with the next entry. For older ones, download the CSV.'}
        </p>
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}
