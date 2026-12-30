// ============================================================================
// SnapLLM - Routes
// Names such as "fast" that stand for a list of models
// ============================================================================

import { useRef, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import clsx from 'clsx';
import { ArrowDown, ArrowUp, Pencil, Plus, Trash2, Waypoints, X } from 'lucide-react';
import {
  deleteRoute, handleApiError, listModels, listRoutes, listServers, saveRoute,
  type ModelRoute, type ModelRouteSettings, type RemoteServer, type RouteMode,
} from '../lib/api';
import { useMe } from '../lib/roles';
import {
  Alert, Badge, Button, Card, EmptyState, IconButton, Input, Modal, Spinner,
} from '../components/ui';

const EXAMPLES = [
  { name: 'fast', title: 'fast', text: 'A small model for quick answers' },
  { name: 'best', title: 'best', text: 'Your strongest model, with a smaller one as fallback' },
  { name: 'claude-*', title: 'Claude Code', text: 'Answers every model name that starts with claude-' },
];

const MODES: Array<{ value: RouteMode; title: string; text: string }> = [
  { value: 'order', title: 'In order', text: 'The first model answers. The others step in if it fails.' },
  { value: 'overflow', title: 'Overflow', text: 'The first model answers until it is full, then the next one.' },
  { value: 'share', title: 'Share', text: 'Chats are spread over all models. A conversation stays with the one that knows it.' },
  { value: 'cheapest', title: 'Cheapest', text: 'The model with the lowest price answers. Your own models cost nothing.' },
  { value: 'fastest', title: 'Fastest', text: 'The model with the quickest replies lately answers. SnapLLM measures them while you chat.' },
  { value: 'split', title: 'By percent', text: 'Each model gets a part of the new conversations, for example 10% to try a new model. A conversation stays with its model.' },
];

const MODE_SUMMARY: Record<RouteMode, string> = {
  order: '',
  overflow: ' · goes to the next one when full',
  share: ' · shares chats between all',
  cheapest: ' · chooses the lowest price',
  fastest: ' · chooses the quickest replies',
  split: '',
};

/** Why a route with this mode chooses a model or not */
const reasonFor = (mode: RouteMode, { usual_cost: cost, usual_seconds: seconds, share }: ModelRoute['models'][number]): string | null => {
  if (mode === 'split') {
    if (!share) return 'Only if the others cannot answer';
    return seconds == null ? null : reasonFor('fastest', { name: '', loaded: true, usual_seconds: seconds });
  }
  if (mode === 'cheapest') {
    if (cost == null) return 'Price not known';
    if (cost === 0) return 'No cost';
    return cost < 0.0001 ? 'Less than $0.0001 per chat' : `About $${cost.toFixed(4)} per chat`;
  }
  if (mode === 'fastest') return seconds == null ? 'Not measured yet' : `About ${seconds < 10 ? seconds.toFixed(1) : Math.round(seconds)} s per reply`;
  return null;
};

/** 100% in equal parts, as whole numbers: 34, 33, 33 */
const equalShares = (models: string[]): Record<string, string> => Object.fromEntries(
  models.map((model, index) => [model, String(Math.floor(100 / models.length) + (index < 100 % models.length ? 1 : 0))]),
);
const percent = (text: string | undefined) => (/^\d{1,3}$/.test(text ?? '') ? Number(text) : NaN);

type Editing = { route: ModelRoute | null; name: string; models?: string[]; mode?: RouteMode };

/** Models that several servers have, with a name for a route over them. */
const sharedModels = (servers: RemoteServer[]) => {
  const found = new Map<string, string[]>();
  for (const server of servers) {
    for (const model of server.models) {
      found.set(model, [...(found.get(model) ?? []), `${server.name}/${model}`]);
    }
  }
  return [...found]
    .filter(([, models]) => models.length > 1)
    .map(([model, models]) => ({ name: model.slice(model.lastIndexOf('/') + 1), models }));
};

export default function Routes() {
  const queryClient = useQueryClient();
  const canChange = useMe()?.role !== 'viewer';
  const [editing, setEditing] = useState<Editing | null>(null);
  const [deleting, setDeleting] = useState<ModelRoute | null>(null);

  const { data: routes, error, isLoading } = useQuery({
    queryKey: ['routes'],
    queryFn: listRoutes,
    refetchInterval: 10000,
  });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['routes'] });
  const remove = useMutation({
    mutationFn: deleteRoute,
    onSuccess: () => setDeleting(null),
    onSettled: reload,
  });

  const { data: servers } = useQuery({ queryKey: ['servers'], queryFn: listServers });
  const shared = sharedModels(servers?.servers ?? [])
    .filter(({ name }) => !routes?.some((route) => route.name === name))
    .slice(0, 3);
  const examples = EXAMPLES.filter(({ name }) => !routes?.some((route) => route.name === name));

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="max-w-2xl">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Routes</h1>
          <p className="text-surface-500">
            A route is a name that apps can use in place of a model. Change the models behind it
            here, and the apps need no change. If a model is not loaded or fails, another one of the
            route answers.
          </p>
        </div>
        <Button onClick={() => setEditing({ route: null, name: '' })} disabled={!routes || !canChange}>
          <Plus className="w-4 h-4" />
          New route
        </Button>
      </div>

      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}

      {routes?.length === 0 && (
        <Card>
          <EmptyState
            icon={<Waypoints className="w-8 h-8" />}
            title="No routes yet"
            description="Start with one of the examples below, or create your own."
          />
        </Card>
      )}

      {routes?.map((route) => (
        <Card key={route.name} className="p-5" data-testid={`route-${route.name}`}>
          <div className="flex items-start justify-between gap-4">
            <div className="min-w-0">
              <h2 className="font-semibold font-mono text-surface-900 dark:text-white break-all">{route.name}</h2>
              <p className="text-sm text-surface-500 break-words">
                {route.mode === 'split' && route.active_model
                  ? 'New conversations are split by percent'
                  : route.active_model
                  ? <>Now answered by <span className="text-surface-900 dark:text-surface-100">{route.active_model}</span></>
                  : 'None of its models is loaded, so requests fail'}
                {MODE_SUMMARY[route.mode]}
              </p>
            </div>
            {canChange && <div className="flex items-center gap-2 flex-shrink-0">
              <IconButton
                icon={<Pencil className="w-4 h-4" />}
                label={`Edit ${route.name}`}
                onClick={() => setEditing({ route, name: route.name })}
              />
              <IconButton
                icon={<Trash2 className="w-4 h-4" />}
                label={`Delete ${route.name}`}
                onClick={() => { remove.reset(); setDeleting(route); }}
              />
            </div>}
          </div>
          <ol className="mt-4 space-y-2">
            {route.models.map((model, index) => (
              <li key={model.name} className="flex items-center gap-3 text-sm">
                <span className="w-5 text-right text-surface-500">{index + 1}.</span>
                <span className="min-w-0 break-all text-surface-900 dark:text-surface-100">{model.name}</span>
                {model.share != null && <span className="font-medium text-surface-900 dark:text-white">{model.share}%</span>}
                <Badge variant={model.loaded ? 'success' : 'default'}>{model.loaded ? 'Loaded' : 'Not loaded'}</Badge>
                {reasonFor(route.mode, model) && <span className="text-surface-500">{reasonFor(route.mode, model)}</span>}
              </li>
            ))}
          </ol>
        </Card>
      ))}

      {routes && canChange && examples.length + shared.length > 0 && (
        <section aria-label="Examples" className="space-y-3">
          <h2 className="text-sm font-medium text-surface-500">Examples to start from</h2>
          <div className="grid grid-cols-1 md:grid-cols-3 gap-4">
            {shared.map(({ name, models }) => (
              <button
                key={`shared-${name}`}
                type="button"
                onClick={() => setEditing({ route: null, name, models, mode: 'share' })}
                className="card p-4 flex flex-col justify-start text-left hover:border-brand-400 dark:hover:border-brand-500"
              >
                <span className="block font-medium text-surface-900 dark:text-white break-all">Share {name}</span>
                <span className="block text-sm text-surface-500 mt-1">
                  {models.length} servers have this model. Spread the chats over them.
                </span>
              </button>
            ))}
            {examples.map(({ name, title, text }) => (
              <button
                key={name}
                type="button"
                onClick={() => setEditing({ route: null, name })}
                className="card p-4 flex flex-col justify-start text-left hover:border-brand-400 dark:hover:border-brand-500"
              >
                <span className="block font-medium text-surface-900 dark:text-white">{title}</span>
                <span className="block text-sm text-surface-500 mt-1">{text}</span>
              </button>
            ))}
          </div>
        </section>
      )}

      {editing && (
        <RouteForm
          {...editing}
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
              onClick={() => deleting && remove.mutate(deleting.name)}
            >
              Delete route
            </Button>
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-400">
          Apps that use this name get an error until it exists again. The models themselves stay.
        </p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </div>
  );
}

function RouteForm({ route, name: initialName, models: initialModels, mode: initialMode, onClose, onSaved }: Editing & {
  onClose: () => void;
  onSaved: () => void;
}) {
  const [name, setName] = useState(initialName);
  const [chosen, setChosen] = useState<string[]>(route?.models.map((model) => model.name) ?? initialModels ?? []);
  const [mode, setMode] = useState<RouteMode>(route?.mode ?? initialMode ?? 'order');
  const [otherModel, setOtherModel] = useState('');
  const sharesForm = useRef<HTMLDivElement>(null);
  // Null: nobody has typed a number yet, so that all get the same
  const [typed, setTyped] = useState<Record<string, string> | null>(route?.mode === 'split'
    ? Object.fromEntries(route.models.map((model) => [model.name, String(model.share ?? 0)])) : null);
  const shares = typed ?? equalShares(chosen);
  const total = chosen.reduce((sum, model) => sum + percent(shares[model]), 0);
  const sharesError = mode !== 'split' || chosen.length === 0 || total === 100 ? undefined
    : Number.isNaN(total) || chosen.some((model) => percent(shares[model]) > 100) ? 'Each share must be a whole number from 0 to 100.'
      : `The shares add up to ${total}%. They must be 100% together.`;
  const setShare = (model: string, text: string) => {
    const next = { ...shares, [model]: text };
    const value = percent(text);
    const other = chosen.find((name) => name !== model);
    if (chosen.length === 2 && other && value <= 100) next[other] = String(100 - value);
    setTyped(next);
  };

  const { data: models } = useQuery({ queryKey: ['models'], queryFn: () => listModels() });
  const loaded = (models?.models ?? []).filter((model) => model.status === 'loaded').map((model) => model.id);
  const available = loaded.filter((model) => !chosen.includes(model));

  const save = useMutation({
    mutationFn: () => {
      const settings: ModelRouteSettings = { name: name.trim(), models: chosen, mode };
      if (mode === 'split') settings.shares = chosen.map((model) => percent(shares[model]));
      return saveRoute(settings, route?.name);
    },
    onSuccess: onSaved,
  });

  const add = (model: string) => {
    if (!model || chosen.includes(model)) return;
    setChosen([...chosen, model]);
    if (typed) setTyped({ ...typed, [model]: String(Math.max(0, 100 - total) || 0) });
  };
  const addOther = () => {
    add(otherModel.trim());
    setOtherModel('');
  };
  const swap = (index: number, other: number) => {
    const next = [...chosen];
    [next[index], next[other]] = [next[other], next[index]];
    setChosen(next);
  };

  const trimmed = name.trim();
  const nameError = trimmed.slice(0, -1).includes('*') ? 'A * can only be at the end' : undefined;
  const invalid = !trimmed || nameError !== undefined || chosen.length === 0 || sharesError !== undefined;

  return (
    <Modal
      isOpen
      onClose={onClose}
      title={route ? `Edit ${route.name}` : 'New route'}
      footer={(
        <>
          <Button variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" form="route-form" disabled={invalid} isLoading={save.isPending}>
            {route ? 'Save' : 'Create route'}
          </Button>
        </>
      )}
    >
      <form
        id="route-form"
        className="space-y-5"
        onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}
      >
        <Input
          label="Name"
          value={name}
          onChange={(e) => setName(e.target.value)}
          placeholder="e.g. fast"
          hint="End it with * to match every name that starts this way, e.g. claude-*"
          error={nameError}
          maxLength={200}
          autoFocus
        />

        <fieldset className="space-y-3">
          <legend className="label">{mode === 'order' || mode === 'overflow' ? 'Models, first choice at the top' : 'Models'}</legend>
          {chosen.length === 0 && <p className="text-sm text-surface-500">Add at least one model.</p>}
          <ol className="space-y-2" aria-label="Chosen models">
            {chosen.map((model, index) => (
              <li
                key={model}
                className="flex items-center gap-1 pl-3 rounded-lg border border-surface-200 dark:border-surface-700"
              >
                <span className="flex-1 min-w-0 py-2 text-sm break-all text-surface-900 dark:text-surface-100">
                  {index + 1}. {model}
                  {models && !loaded.includes(model) && <span className="text-surface-500"> (not loaded)</span>}
                </span>
                <IconButton
                  type="button" size="sm" icon={<ArrowUp className="w-4 h-4" />} label={`Move ${model} up`}
                  disabled={index === 0} onClick={() => swap(index, index - 1)}
                />
                <IconButton
                  type="button" size="sm" icon={<ArrowDown className="w-4 h-4" />} label={`Move ${model} down`}
                  disabled={index === chosen.length - 1} onClick={() => swap(index, index + 1)}
                />
                <IconButton
                  type="button" size="sm" icon={<X className="w-4 h-4" />} label={`Remove ${model}`}
                  onClick={() => setChosen(chosen.filter((other) => other !== model))}
                />
              </li>
            ))}
          </ol>
          {available.length > 0 && (
            <div className="flex flex-wrap gap-2">
              {available.map((model) => (
                <Button key={model} type="button" variant="secondary" size="sm" onClick={() => add(model)}>
                  <Plus className="w-4 h-4 flex-shrink-0" />
                  <span className="break-all">{model}</span>
                </Button>
              ))}
            </div>
          )}
          <div className="flex gap-2">
            <Input
              aria-label="Name of another model"
              placeholder="Name of a model that is not loaded"
              value={otherModel}
              onChange={(e) => setOtherModel(e.target.value)}
              onKeyDown={(e) => { if (e.key === 'Enter') { e.preventDefault(); addOther(); } }}
            />
            <Button type="button" variant="secondary" onClick={addOther} disabled={!otherModel.trim()}>Add</Button>
          </div>
        </fieldset>

        <fieldset className="space-y-2">
          <legend className="label">Who answers</legend>
          {MODES.map(({ value, title, text }) => (
            <div
              key={value}
              className={clsx('rounded-lg border', mode === value ? 'border-brand-500' : 'border-surface-200 dark:border-surface-700')}
            >
              <label className="flex items-start gap-3 p-3 cursor-pointer">
                <input
                  type="radio"
                  name="mode"
                  className="mt-1"
                  checked={mode === value}
                  onChange={() => {
                    setMode(value);
                    // The percentages open below, maybe outside of the visible part
                    if (value === 'split') setTimeout(() => sharesForm.current?.scrollIntoView({ block: 'nearest' }));
                  }}
                />
                <span>
                  <span className="block text-sm font-medium text-surface-900 dark:text-white">{title}</span>
                  <span className="block text-sm text-surface-500">{text}</span>
                </span>
              </label>
              {value === 'split' && mode === value && (
                <div ref={sharesForm} className="px-3 pb-3 space-y-2 scroll-mb-4">
                  {chosen.map((model) => (
                    <label key={model} className="flex items-center gap-2 text-sm text-surface-900 dark:text-surface-100">
                      <span className="flex-1 min-w-0 break-all">{model}</span>
                      <input
                        type="number" min={0} max={100} step={1} inputMode="numeric"
                        className="input w-20 py-1 text-right"
                        aria-label={`Percent for ${model}`}
                        aria-invalid={sharesError !== undefined}
                        aria-describedby="shares-hint"
                        value={shares[model] ?? ''}
                        onChange={(e) => setShare(model, e.target.value)}
                      />
                      %
                    </label>
                  ))}
                  <p id="shares-hint" role="status" className={clsx('text-sm', sharesError ? 'text-error-600 dark:text-error-400' : 'text-surface-500')}>
                    {chosen.length === 0 ? 'Add models above first.' : sharesError ?? 'A model with 0% answers only if the others cannot.'}
                  </p>
                </div>
              )}
            </div>
          ))}
        </fieldset>
        {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      </form>
    </Modal>
  );
}
