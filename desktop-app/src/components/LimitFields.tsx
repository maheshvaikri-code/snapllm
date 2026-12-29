// Models, cloud permission and limits of an API key, or of each person who signs in

import { useState } from 'react';
import { useQuery } from '@tanstack/react-query';
import { listModels, listRoutes, listToolServers } from '../lib/api';
import { LIMITS, budgetError, limitError, type LimitDraft } from '../lib/limits';
import { Badge, Button, Input, Toggle } from './ui';

export default function LimitFields({ draft, onChange, subject }: {
  draft: LimitDraft;
  onChange: (draft: LimitDraft) => void;
  /** For example "chats with this key" */
  subject: string;
}) {
  const change = (part: Partial<LimitDraft>) => onChange({ ...draft, ...part });
  const [otherModel, setOtherModel] = useState('');
  const { data: models } = useQuery({ queryKey: ['models'], queryFn: () => listModels() });
  const loaded = (models?.models ?? []).filter((model) => model.status === 'loaded').map((model) => model.id);
  const { data: routes } = useQuery({ queryKey: ['routes'], queryFn: listRoutes });
  const routeNames = (routes ?? []).map((route) => route.name);
  const { data: toolServers } = useQuery({ queryKey: ['toolServers'], queryFn: listToolServers });
  const toolChoices = [...new Set([...(toolServers?.tool_servers ?? []).map(({ name }) => name), ...draft.toolServers])];
  const choices = [...new Set([...routeNames, ...loaded, ...draft.allowed])];

  const addModel = () => {
    const model = otherModel.trim();
    if (model && !draft.allowed.includes(model)) change({ allowed: [...draft.allowed, model] });
    setOtherModel('');
  };

  return (
    <>
      <fieldset className="space-y-2">
        <legend className="label">Models</legend>
        {[false, true].map((some) => (
          <label key={String(some)} className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
            <input type="radio" name="models" checked={draft.onlySome === some} onChange={() => change({ onlySome: some })} />
            {some ? 'Only these' : 'All models'}
          </label>
        ))}
        {draft.onlySome && (
          <div className="pl-6 space-y-2">
            {choices.map((model) => (
              <label key={model} className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
                <input
                  type="checkbox"
                  checked={draft.allowed.includes(model)}
                  onChange={(e) => change({ allowed: e.target.checked
                    ? [...draft.allowed, model] : draft.allowed.filter((name) => name !== model) })}
                />
                <span className="break-all">{model}</span>
                {routeNames.includes(model) && <Badge>Route</Badge>}
              </label>
            ))}
            <div className="flex gap-2">
              <Input
                aria-label="Name of another model"
                placeholder="Name of a model that is not loaded"
                value={otherModel}
                onChange={(e) => setOtherModel(e.target.value)}
                onKeyDown={(e) => { if (e.key === 'Enter') { e.preventDefault(); addModel(); } }}
              />
              <Button type="button" variant="secondary" onClick={addModel} disabled={!otherModel.trim()}>Add</Button>
            </div>
          </div>
        )}
      </fieldset>

      {(toolChoices.length > 0 || draft.tools !== 'none') && (
        <fieldset className="space-y-2">
          <legend className="label">Tools</legend>
          {([['none', 'No tools'], ['all', 'All allowed tools'], ['some', 'Only tools of these servers']] as const).map(([value, label]) => (
            <label key={value} className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
              <input type="radio" name="tools" checked={draft.tools === value} onChange={() => change({ tools: value })} />
              {label}
            </label>
          ))}
          {draft.tools === 'some' && (
            <div className="pl-6 space-y-2">
              {toolChoices.map((name) => (
                <label key={name} className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
                  <input
                    type="checkbox"
                    checked={draft.toolServers.includes(name)}
                    onChange={(e) => change({ toolServers: e.target.checked
                      ? [...draft.toolServers, name] : draft.toolServers.filter((one) => one !== name) })}
                  />
                  <span className="break-all">{name}</span>
                </label>
              ))}
            </div>
          )}
        </fieldset>
      )}

      <div className="space-y-3">
        <Toggle
          checked={draft.allowCloud}
          onChange={(allowCloud) => change({ allowCloud })}
          label="Allow cloud providers"
          description={`When off, ${subject} never go to a provider on the internet.`}
        />
        {draft.allowCloud && (
          <Input
            label="Cloud budget per month (US dollars)"
            inputMode="decimal"
            value={draft.cost_per_month}
            onChange={(e) => change({ cost_per_month: e.target.value })}
            error={budgetError(draft.cost_per_month)}
            hint="Empty means no limit."
          />
        )}
      </div>

      <fieldset className="space-y-3">
        <legend className="label">Limits (empty means no limit)</legend>
        {LIMITS.map(({ field, label, maximum }) => (
          <Input
            key={field}
            label={label}
            inputMode="numeric"
            value={draft[field]}
            onChange={(e) => change({ [field]: e.target.value })}
            error={limitError(draft[field], maximum)}
          />
        ))}
        <p className="text-sm text-surface-500">
          Tokens are input plus output. A reply that is being written when a limit is reached
          is still finished.
        </p>
      </fieldset>
    </>
  );
}
