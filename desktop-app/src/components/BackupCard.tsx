// Backup and restore of settings, API keys, single sign-on, routes, servers, alerts, traces and usage

import { useState } from 'react';
import { useMutation } from '@tanstack/react-query';
import { Download, Upload } from 'lucide-react';
import {
  checkBackup, createBackup, handleApiError, restoreBackup, type BackupContent, type BackupPart,
} from '../lib/api';
import { Alert, Button, Card, Input, Modal } from './ui';

const MIN_PASSPHRASE = 12;

const PARTS: Record<BackupPart, { label: string; note: string; unit?: [string, string] }> = {
  settings: { label: 'Settings', note: 'Address, port and folders of this computer stay as they are.' },
  keys: { label: 'API keys', note: 'Keys that were deleted after the backup work again.', unit: ['key', 'keys'] },
  sign_on: { label: 'Single sign-on', note: 'With the client secret and who is blocked.', unit: ['person', 'people'] },
  routes: { label: 'Routes', note: 'Replaces the current routes.', unit: ['route', 'routes'] },
  servers: { label: 'Servers', note: 'With their API keys.', unit: ['server', 'servers'] },
  tool_servers: { label: 'Tools', note: 'Tool servers with their keys, and which tools are allowed.', unit: ['server', 'servers'] },
  usage: { label: 'Usage', note: 'Replaces what was counted since the backup.', unit: ['entry', 'entries'] },
  guardrails: { label: 'Guardrails', note: 'Replaces the current rules and words.', unit: ['word', 'words'] },
  alerts: { label: 'Alerts', note: 'Webhooks with their addresses.', unit: ['webhook', 'webhooks'] },
  traces: { label: 'Traces', note: 'Address of the monitoring tool, with its headers.' },
  audit_forwarding: { label: 'Copies of the audit log', note: 'Where they are sent, with the headers. Not the log itself.' },
  document_keys: { label: 'Key for documents', note: 'Opens copied documents and contexts. Those that are here stay readable.' },
};

export default function BackupCard({ disabled, canRestart, onRestart }: {
  disabled: boolean;
  canRestart: boolean;
  onRestart: () => Promise<void>;
}) {
  const [open, setOpen] = useState<'create' | 'restore' | null>(null);
  const [message, setMessage] = useState<string | null>(null);
  const show = (dialog: 'create' | 'restore') => { setMessage(null); setOpen(dialog); };

  return (
    <Card className="space-y-4">
      <div>
        <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Backup</h2>
        <p className="text-sm text-surface-500">
          One encrypted file with settings, API keys, single sign-on, routes, servers, tools, guardrails, alerts, traces and usage. Models
          and contexts are not in it. It has the key for your documents, but not the documents: copy the folder
          "documents" of the workspace as well.
        </p>
      </div>
      {message && <Alert variant="success">{message}</Alert>}
      <div className="flex flex-wrap gap-2">
        <Button variant="secondary" disabled={disabled} onClick={() => show('create')}>
          <Download className="w-4 h-4" />
          Create backup
        </Button>
        <Button variant="secondary" disabled={disabled} onClick={() => show('restore')}>
          <Upload className="w-4 h-4" />
          Restore backup
        </Button>
      </div>
      {open === 'create' && (
        <CreateDialog
          onClose={() => setOpen(null)}
          onSaved={() => { setOpen(null); setMessage('Backup created. Keep the file and its passphrase in different places.'); }}
        />
      )}
      {open === 'restore' && (
        <RestoreDialog
          canRestart={canRestart}
          onClose={() => setOpen(null)}
          onRestored={() => {
            setOpen(null);
            if (canRestart) void onRestart();
            else setMessage('The backup is ready. Stop the server and start it again to restore it.');
          }}
        />
      )}
    </Card>
  );
}

function CreateDialog({ onClose, onSaved }: { onClose: () => void; onSaved: () => void }) {
  const [passphrase, setPassphrase] = useState('');
  const [repeated, setRepeated] = useState('');
  const create = useMutation({
    mutationFn: async () => {
      const url = URL.createObjectURL(await createBackup(passphrase));
      const link = document.createElement('a');
      link.href = url;
      link.download = `snapllm-${new Date().toISOString().slice(0, 10)}.snapbackup`;
      link.click();
      setTimeout(() => URL.revokeObjectURL(url), 1000);
    },
    onSuccess: onSaved,
  });
  const tooShort = passphrase !== '' && passphrase.length < MIN_PASSPHRASE;
  const different = repeated !== '' && repeated !== passphrase;
  const invalid = passphrase.length < MIN_PASSPHRASE || repeated !== passphrase;

  return (
    <Modal
      isOpen
      onClose={onClose}
      title="Create a backup"
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="backup-form" disabled={invalid} isLoading={create.isPending}>
            Download backup
          </Button>
        </>
      )}
    >
      <form
        id="backup-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) create.mutate(); }}
      >
        <Alert variant="warning">
          Without the passphrase nobody can open the backup, not even you. Several random words work well.
        </Alert>
        <Input
          label="Passphrase"
          type="password"
          value={passphrase}
          onChange={(e) => setPassphrase(e.target.value)}
          error={tooShort ? `Use at least ${MIN_PASSPHRASE} characters` : undefined}
          autoComplete="new-password"
          autoFocus
        />
        <Input
          label="Repeat it"
          type="password"
          value={repeated}
          onChange={(e) => setRepeated(e.target.value)}
          error={different ? 'The passphrases are different' : undefined}
          autoComplete="new-password"
        />
        {create.error && <Alert variant="error">{handleApiError(create.error)}</Alert>}
      </form>
    </Modal>
  );
}

function RestoreDialog({ canRestart, onClose, onRestored }: {
  canRestart: boolean;
  onClose: () => void;
  onRestored: () => void;
}) {
  const [file, setFile] = useState<File | null>(null);
  const [passphrase, setPassphrase] = useState('');
  const [backup, setBackup] = useState('');
  const [content, setContent] = useState<BackupContent | null>(null);
  const [chosen, setChosen] = useState<BackupPart[]>([]);

  const check = useMutation({
    mutationFn: async (selected: File) => {
      const text = await selected.text();
      return { text, content: await checkBackup(text, passphrase) };
    },
    onSuccess: ({ text, content: found }) => {
      setBackup(text);
      setContent(found);
      setChosen(found.parts.map((part) => part.name));
    },
  });
  const restore = useMutation({
    mutationFn: () => restoreBackup(backup, passphrase, chosen),
    onSuccess: onRestored,
  });
  const error = check.error ?? restore.error;

  return (
    <Modal
      isOpen
      onClose={onClose}
      title="Restore a backup"
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          {content ? (
            <Button disabled={chosen.length === 0} isLoading={restore.isPending} onClick={() => restore.mutate()}>
              {canRestart ? 'Restore and restart' : 'Restore'}
            </Button>
          ) : (
            <Button type="submit" form="restore-form" disabled={!file || !passphrase} isLoading={check.isPending}>
              Open backup
            </Button>
          )}
        </>
      )}
    >
      {content ? (
        <div className="space-y-4">
          <p className="text-sm text-surface-600 dark:text-surface-400">
            Made on {new Date(content.created_at * 1000).toLocaleString()} with SnapLLM {content.snapllm_version}.
          </p>
          <fieldset className="space-y-3">
            <legend className="label">What to restore</legend>
            {content.parts.map(({ name, count }) => {
              const { label, note, unit } = PARTS[name];
              return (
                <label key={name} className="flex items-start gap-3 cursor-pointer">
                  <input
                    type="checkbox"
                    className="mt-1"
                    checked={chosen.includes(name)}
                    onChange={(e) => setChosen(e.target.checked
                      ? [...chosen, name] : chosen.filter((part) => part !== name))}
                  />
                  <span>
                    <span className="block text-surface-900 dark:text-white">
                      {label}{unit && count !== null && ` (${count} ${unit[count === 1 ? 0 : 1]})`}
                    </span>
                    <span className="block text-sm text-surface-500">{note}</span>
                  </span>
                </label>
              );
            })}
          </fieldset>
          <Alert variant="info">
            {canRestart
              ? 'The server restarts, so loaded models have to be loaded again. '
              : 'It takes effect when the server is stopped and started again. '}
            The current files are kept in a folder next to the config file.
          </Alert>
          {error && <Alert variant="error">{handleApiError(error)}</Alert>}
        </div>
      ) : (
        <form
          id="restore-form"
          className="space-y-5"
          onSubmit={(event) => { event.preventDefault(); if (file && passphrase) check.mutate(file); }}
        >
          <Input
            label="Backup file"
            type="file"
            accept=".snapbackup"
            onChange={(e) => setFile(e.target.files?.[0] ?? null)}
          />
          <Input
            label="Passphrase"
            type="password"
            value={passphrase}
            onChange={(e) => setPassphrase(e.target.value)}
            hint="The one that was chosen for this backup."
            autoComplete="off"
          />
          {error && <Alert variant="error">{handleApiError(error)}</Alert>}
        </form>
      )}
    </Modal>
  );
}
