// ============================================================================
// SnapLLM - Teams
// API keys and people who share limits and a budget
// ============================================================================

import { useState } from 'react';
import { Link } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Pencil, Plus, Trash2, Users2 } from 'lucide-react';
import { createTeam, deleteTeam, handleApiError, listTeams, updateTeam, type Team } from '../lib/api';
import { draftOf, isValid, limitsOf, toolsText } from '../lib/limits';
import LimitFields from '../components/LimitFields';
import Meter from '../components/Meter';
import { Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Spinner, Toggle } from '../components/ui';

export default function Teams() {
  const queryClient = useQueryClient();
  const [editing, setEditing] = useState<Team | 'new' | null>(null);
  const [deleting, setDeleting] = useState<Team | null>(null);

  const { data: teams, error, isLoading } = useQuery({ queryKey: ['teams'], queryFn: listTeams, refetchInterval: 10000 });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['teams'] });
  const toggle = useMutation({
    mutationFn: ({ id, enabled }: { id: string; enabled: boolean }) => updateTeam(id, { enabled }),
    onSettled: reload,
  });
  const remove = useMutation({ mutationFn: deleteTeam, onSuccess: () => setDeleting(null), onSettled: reload });

  const newTeamButton = (
    <Button onClick={() => setEditing('new')} disabled={!teams}>
      <Plus className="w-4 h-4" />
      New team
    </Button>
  );

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="min-w-64 flex-1">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Teams</h1>
          <p className="text-surface-500">
            Everybody in a team shares its limits and budget. Add members under{' '}
            <Link to="/keys" className="text-brand-600 dark:text-brand-400 underline">API Keys</Link> or{' '}
            <Link to="/sign-on" className="text-brand-600 dark:text-brand-400 underline">Single Sign-On</Link>.
          </p>
        </div>
        {(teams?.length ?? 0) > 0 && newTeamButton}
      </div>

      {(error || toggle.error) && <Alert variant="error">{handleApiError(error ?? toggle.error)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {teams?.length === 0 && (
        <Card>
          <EmptyState
            icon={<Users2 className="w-8 h-8" />}
            title="No teams yet"
            description="Create one to give a department or project one budget for all its keys and people."
            action={newTeamButton}
          />
        </Card>
      )}

      {teams?.map((team) => (
        <Card key={team.id} className="p-5" data-testid={`team-${team.name}`}>
          <div className="flex flex-wrap items-start justify-between gap-4">
            <div className="min-w-0">
              <div className="flex items-center gap-2">
                <h2 className="font-semibold text-surface-900 dark:text-white truncate">{team.name}</h2>
                {!team.enabled && <Badge variant="warning">Paused</Badge>}
              </div>
              <p className="text-sm text-surface-500 mt-1 break-words">
                {team.keys === 1 ? '1 API key' : `${team.keys} API keys`}
                {' · '}
                {team.allowed_models.length ? `Models: ${team.allowed_models.join(', ')}` : 'All models'}
                {team.requests_per_minute > 0 && ` · ${team.requests_per_minute.toLocaleString()} requests per minute`}
                {team.allow_cloud && ' · may use cloud providers'}
                {toolsText(team)}
              </p>
            </div>
            <div className="flex items-center gap-2">
              <span title={team.enabled ? 'Pause' : 'Continue'}>
                <Toggle
                  checked={team.enabled}
                  onChange={(enabled) => toggle.mutate({ id: team.id, enabled })}
                  disabled={toggle.isPending}
                  ariaLabel={`${team.name} may use models`}
                />
              </span>
              <IconButton icon={<Pencil className="w-4 h-4" />} label={`Edit ${team.name}`} onClick={() => setEditing(team)} />
              <IconButton
                icon={<Trash2 className="w-4 h-4" />}
                label={`Delete ${team.name}`}
                onClick={() => { remove.reset(); setDeleting(team); }}
              />
            </div>
          </div>
          <div className="grid grid-cols-1 sm:grid-cols-2 gap-6 mt-4">
            <Meter label="Tokens today" used={team.today.total_tokens} limit={team.tokens_per_day} />
            <Meter label="Tokens this month" used={team.this_month.total_tokens} limit={team.tokens_per_month} />
            {(team.allow_cloud || team.this_month.cost > 0) && (
              <Meter label="Cloud cost this month" used={team.this_month.cost} limit={team.cost_per_month} money />
            )}
          </div>
        </Card>
      ))}

      {editing && (
        <TeamForm
          team={editing === 'new' ? null : editing}
          onClose={() => setEditing(null)}
          onSaved={() => { setEditing(null); void reload(); }}
        />
      )}

      <Modal
        isOpen={deleting !== null}
        onClose={() => setDeleting(null)}
        title={`Delete ${deleting?.name}?`}
        footer={(
          <>
            <Button variant="secondary" onClick={() => setDeleting(null)}>Cancel</Button>
            <Button
              variant="danger"
              isLoading={remove.isPending}
              disabled={(deleting?.keys ?? 0) > 0}
              onClick={() => deleting && remove.mutate(deleting.id)}
            >
              Delete team
            </Button>
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-400">
          {(deleting?.keys ?? 0) > 0
            ? 'This team still has API keys, which would lose their shared limits. Move them to another team or delete them first. To stop them for now, pause the team instead.'
            : 'Its past usage stays on the Usage page.'}
        </p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </div>
  );
}

function TeamForm({ team, onClose, onSaved }: { team: Team | null; onClose: () => void; onSaved: () => void }) {
  const [name, setName] = useState(team?.name ?? '');
  const [draft, setDraft] = useState(() => draftOf(team));
  const invalid = !name.trim() || !isValid(draft);
  const save = useMutation({
    mutationFn: async () => {
      const settings = { name: name.trim(), ...limitsOf(draft) };
      await (team ? updateTeam(team.id, settings) : createTeam(settings));
    },
    onSuccess: onSaved,
  });
  return (
    <Modal
      isOpen
      onClose={onClose}
      title={team ? `Edit ${team.name}` : 'New team'}
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="team-form" disabled={invalid} isLoading={save.isPending}>
            {team ? 'Save' : 'Create team'}
          </Button>
        </>
      )}
    >
      <form
        id="team-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}
      >
        <Input
          label="Name"
          value={name}
          onChange={(e) => setName(e.target.value)}
          placeholder="e.g. Support"
          maxLength={100}
          autoFocus
        />
        <p className="text-sm text-surface-500">
          These limits are for the whole team together. The limits of each key count as well. They do not
          apply to admins.
        </p>
        <LimitFields draft={draft} onChange={setDraft} subject="chats of this team" />
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}
