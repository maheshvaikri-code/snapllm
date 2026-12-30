// What tokens cost, and what your own models save

import { useEffect, useRef, useState, type FormEvent } from 'react';
import { Link } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { getUsage, listServers } from '../lib/api';
import {
  compactNumber, costAt, dollars, exactDollars, groupUsage, percent, tokenEconomics, tokensOf, type ComparisonPrice,
} from '../lib/usage';
import Stat from './Stat';
import { UsageTable } from './UsageCharts';
import { Button, Card, Input } from './ui';

const STORED = 'snapllm-comparison-price';
const DAYS = 30;
const SHOWN = 5;

const isPrice = (value: unknown): value is number => typeof value === 'number' && Number.isFinite(value) && value >= 0 && value <= 10_000;

const storedPrice = (): ComparisonPrice | null => {
  try {
    const price = JSON.parse(localStorage.getItem(STORED) ?? 'null');
    return price && isPrice(price.input) && isPrice(price.output) ? { input: price.input, output: price.output } : null;
  } catch {
    return null;
  }
};

export default function TokenEconomics() {
  const [price, setPrice] = useState(storedPrice);
  const [editing, setEditing] = useState(false);
  const [by, setBy] = useState<'model' | 'key'>('model');
  const { data } = useQuery({ queryKey: ['usage', DAYS], queryFn: () => getUsage(DAYS), refetchInterval: 60_000, retry: false });
  // Without the list, models that have cost money still count as cloud models
  const { data: servers, isPending } = useQuery({ queryKey: ['servers'], queryFn: listServers, retry: false });
  const priceButton = useRef<HTMLButtonElement>(null);
  const wasEditing = useRef(false);
  useEffect(() => {
    if (wasEditing.current && !editing) priceButton.current?.focus();
    wasEditing.current = editing;
  }, [editing]);
  if (!data || isPending) return null;

  const cloudServers = (servers?.servers ?? []).filter((server) => server.cloud).map((server) => server.name);
  const { total, cloud, own, ownChats, costPerMillion, costIn30Days } = tokenEconomics(data.rows, data.to, cloudServers);
  if (tokensOf(total) === 0 && total.cost === 0) return null;  // Only pictures, or nothing at all
  const saved = price && dollars(costAt(ownChats, price));
  const groups = groupUsage(data.rows, by);
  if (cloud.cost > 0) groups.sort((a, b) => b.cost - a.cost || tokensOf(b) - tokensOf(a));

  const save = (next: ComparisonPrice | null) => {
    try {
      if (next) localStorage.setItem(STORED, JSON.stringify(next));
      else localStorage.removeItem(STORED);
    } catch {
      // A private window: the price is then kept until the page closes
    }
    setPrice(next);
    setEditing(false);
  };

  return (
    <section aria-labelledby="token-economics" className="space-y-4">
      <div>
        <h2 id="token-economics" className="text-lg font-semibold text-surface-900 dark:text-white">Token economics</h2>
        <p className="text-sm text-surface-500">What tokens cost in the last {DAYS} days, and what your own models save.</p>
      </div>

      <div className="grid grid-cols-2 lg:grid-cols-4 gap-4">
        <Stat
          label="Tokens used"
          value={tokensOf(total)}
          note={`${compactNumber(total.input_tokens)} read, ${compactNumber(total.output_tokens)} written`}
        />
        <Stat
          label="Cloud costs"
          value={dollars(cloud.cost)}
          note={costIn30Days !== null ? `About ${dollars(costIn30Days)} in ${DAYS} days at the current pace`
            : cloud.cost > 0 ? 'A forecast needs 3 full days'
              : cloud.requests > 0 ? 'Only free cloud models were used' : 'No cloud model was used'}
        />
        <Stat
          label="Input reused"
          value={percent(total.cached_tokens, total.input_tokens)}
          note={`${compactNumber(total.cached_tokens)} tokens were not read again`}
        />
        {saved
          ? <Stat label="Saved by your own models" value={saved} note="Estimate, with the price below" />
          : <Stat label="Handled by your own models" value={percent(tokensOf(own), tokensOf(total))} note="Of all tokens" />}
      </div>

      <p role="status" className="sr-only">{saved && `Your own models saved about ${saved}`}</p>
      <Card className="p-4">
        {editing
          ? <PriceForm price={price} onSave={save} onCancel={() => setEditing(false)} />
          : (
            <div className="flex flex-wrap items-center justify-between gap-3">
              <p className="text-sm text-surface-600 dark:text-surface-400">
                {price
                  ? <>Compared with a cloud model for {exactDollars(price.input)} per million tokens read and {exactDollars(price.output)} per million written. Reused input and models for search and ranking are not counted. Electricity is not included.</>
                  : 'What would your own models have cost in the cloud? Enter the price of a model to compare with.'}
              </p>
              <Button ref={priceButton} variant="secondary" size="sm" onClick={() => setEditing(true)}>{price ? 'Change price' : 'Enter a price'}</Button>
            </div>
          )}
      </Card>

      <Card className="usage-chart">
        <div className="flex flex-wrap items-center justify-between gap-3 mb-2">
          <h3 className="font-semibold text-surface-900 dark:text-white">{cloud.cost > 0 ? 'Where the money goes' : 'Where the tokens go'}</h3>
          <div className="flex gap-1" role="group" aria-label="Group by">
            {([['model', 'By model'], ['key', 'By API key']] as const).map(([value, label]) => (
              <Button key={value} size="sm" variant={by === value ? 'secondary' : 'ghost'} aria-pressed={by === value} onClick={() => setBy(value)}>
                {label}
              </Button>
            ))}
          </div>
        </div>
        <div tabIndex={0} role="region" aria-label="Costs table" className="overflow-x-auto">
          <UsageTable column={by === 'model' ? 'Model' : 'Key'} rows={groups.slice(0, SHOWN)} />
        </div>
        <p className="text-sm text-surface-500 mt-3">
          {costPerMillion !== null && <>Cloud models cost {dollars(costPerMillion)} per million tokens on average. </>}
          {groups.length > SHOWN && <>{groups.length - SHOWN} more are not shown. </>}
          <Link to="/usage" className="text-brand-600 dark:text-brand-400 underline">Open the usage report</Link>
        </p>
      </Card>
    </section>
  );
}

function PriceForm({ price, onSave, onCancel }: {
  price: ComparisonPrice | null; onSave: (price: ComparisonPrice | null) => void; onCancel: () => void;
}) {
  const [input, setInput] = useState(price ? String(price.input) : '');
  const [output, setOutput] = useState(price ? String(price.output) : '');
  const next = { input: Number(input), output: Number(output) };
  const valid = input.trim() !== '' && output.trim() !== '' && isPrice(next.input) && isPrice(next.output);
  const problem = (text: string) => (text.trim() !== '' && !isPrice(Number(text)) ? 'From 0 to 10,000' : undefined);
  const submit = (event: FormEvent) => {
    event.preventDefault();
    if (valid) onSave(next);
  };
  return (
    <form onSubmit={submit} className="space-y-3">
      <p className="text-sm text-surface-600 dark:text-surface-400">
        Copy the prices from the price list of a provider, in US dollars per million tokens. They stay in this browser and change no bill or limit.
      </p>
      <div className="flex flex-wrap items-start gap-3">
        <div className="w-40"><Input label="Tokens read" type="number" min="0" max="10000" step="any" value={input} onChange={(e) => setInput(e.target.value)} error={problem(input)} autoFocus /></div>
        <div className="w-40"><Input label="Tokens written" type="number" min="0" max="10000" step="any" value={output} onChange={(e) => setOutput(e.target.value)} error={problem(output)} /></div>
        <div className="flex flex-wrap gap-3 sm:pt-7">
          <Button type="submit" disabled={!valid}>Compare</Button>
          <Button type="button" variant="ghost" onClick={onCancel}>Cancel</Button>
          {price && <Button type="button" variant="ghost" onClick={() => onSave(null)}>Remove price</Button>}
        </div>
      </div>
    </form>
  );
}
