// What tokens cost, and what your own models save

import { useState, type FormEvent } from 'react';
import { Link } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { getUsage } from '../lib/api';
import {
  compactNumber, costAt, dollars, groupUsage, percent, tokenEconomics, tokensOf, type ComparisonPrice,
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
  if (!data || data.rows.length === 0) return null;

  const { total, cloud, own, costPerMillion, costIn30Days } = tokenEconomics(data.rows, data.to);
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
          note={costIn30Days !== null ? `About ${dollars(costIn30Days)} in ${DAYS} days at this pace`
            : cloud.cost > 0 ? 'A forecast needs 3 days' : 'Nothing was sent to paid models'}
        />
        <Stat
          label="Input reused"
          value={percent(total.cached_tokens, total.input_tokens)}
          note={`${compactNumber(total.cached_tokens)} tokens were still loaded`}
        />
        {price
          ? <Stat label="Saved by your own models" value={dollars(costAt(own, price))} note="Estimate, with the price below" />
          : <Stat label="Answered by your own models" value={percent(tokensOf(own), tokensOf(total))} note="Of all tokens" />}
      </div>

      <Card className="p-4">
        {editing
          ? <PriceForm price={price} onSave={save} onCancel={() => setEditing(false)} />
          : (
            <div className="flex flex-wrap items-center justify-between gap-3">
              <p className="text-sm text-surface-600 dark:text-surface-400">
                {price
                  ? <>Compared with a cloud model for {dollars(price.input)} per million tokens read and {dollars(price.output)} per million written. Tokens that were still loaded are not counted. Electricity is not included.</>
                  : 'What would your own models have cost in the cloud? Enter the price of a model to compare with.'}
              </p>
              <Button variant="secondary" size="sm" onClick={() => setEditing(true)}>{price ? 'Change price' : 'Enter a price'}</Button>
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
  const submit = (event: FormEvent) => {
    event.preventDefault();
    if (valid) onSave(next);
  };
  return (
    <form onSubmit={submit} className="space-y-3">
      <p className="text-sm text-surface-600 dark:text-surface-400">
        Copy the prices from the price list of a provider, in US dollars per million tokens. They stay in this browser and change no bill or limit.
      </p>
      <div className="flex flex-wrap items-end gap-3">
        <div className="w-40"><Input label="Tokens read" type="number" min="0" max="10000" step="any" value={input} onChange={(e) => setInput(e.target.value)} autoFocus /></div>
        <div className="w-40"><Input label="Tokens written" type="number" min="0" max="10000" step="any" value={output} onChange={(e) => setOutput(e.target.value)} /></div>
        <Button type="submit" disabled={!valid}>Compare</Button>
        <Button type="button" variant="ghost" onClick={onCancel}>Cancel</Button>
        {price && <Button type="button" variant="ghost" onClick={() => onSave(null)}>Remove price</Button>}
      </div>
    </form>
  );
}
