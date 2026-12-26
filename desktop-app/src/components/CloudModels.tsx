// The models of a cloud provider that may be used, with their prices

import { useState } from 'react';
import { Plus, X } from 'lucide-react';
import type { CloudModel } from '../lib/api';
import { Button, IconButton, Input } from './ui';

export interface ModelRow {
  name: string;
  input: string;
  cached: string;
  output: string;
}

const PRICE = /^\d{1,5}(\.\d{1,6})?$/;

export const toRows = (models: CloudModel[]): ModelRow[] => models.map((model) => ({
  name: model.name,
  input: String(model.input_price),
  cached: model.cached_price === model.input_price ? '' : String(model.cached_price),
  output: String(model.output_price),
}));

/** The models, or null while a price is missing or wrong. */
export const readModels = (rows: ModelRow[]): CloudModel[] | null => {
  const valid = rows.every(({ input, cached, output }) => (
    PRICE.test(input) && PRICE.test(output) && (cached === '' || PRICE.test(cached))));
  return valid ? rows.map(({ name, input, cached, output }) => ({
    name, input_price: Number(input), cached_price: Number(cached || input), output_price: Number(output),
  })) : null;
};

const FIELDS = [
  { field: 'input', label: 'Input' },
  { field: 'cached', label: 'Cached input' },
  { field: 'output', label: 'Output' },
] as const;

export default function CloudModels({ rows, offered, onChange }: {
  rows: ModelRow[];
  offered: CloudModel[];
  onChange: (rows: ModelRow[]) => void;
}) {
  const [name, setName] = useState('');
  const add = () => {
    const wanted = name.trim();
    if (!wanted || rows.some((row) => row.name === wanted)) return;
    const known = offered.find((model) => model.name === wanted);
    const priced = known && (known.input_price > 0 || known.output_price > 0);
    onChange([...rows, priced ? toRows([known])[0] : { name: wanted, input: '', cached: '', output: '' }]);
    setName('');
  };

  return (
    <fieldset className="space-y-3">
      <legend className="label">Models</legend>
      <p className="text-sm text-surface-500">
        Only these can be used. Copy the prices from the provider&apos;s price list, in US dollars per
        million tokens. SnapLLM calculates costs with them. Cached input can stay empty.
      </p>
      {rows.map((row, index) => (
        <div key={row.name} className="rounded-lg border border-surface-200 dark:border-surface-700 p-3" data-testid={`model-${row.name}`}>
          <div className="flex items-center justify-between gap-2 mb-2">
            <span className="text-sm font-medium break-all text-surface-900 dark:text-white">{row.name}</span>
            <IconButton
              icon={<X className="w-4 h-4" />}
              label={`Remove ${row.name}`}
              onClick={() => onChange(rows.filter((other) => other !== row))}
            />
          </div>
          <div className="grid grid-cols-3 gap-2">
            {FIELDS.map(({ field, label }) => (
              <Input
                key={field}
                id={`price-${index}-${field}`}
                label={label}
                inputMode="decimal"
                value={row[field]}
                onChange={(e) => onChange(rows.map((other) => (
                  other === row ? { ...row, [field]: e.target.value.trim() } : other)))}
              />
            ))}
          </div>
        </div>
      ))}
      <div className="flex gap-2">
        <Input
          aria-label="Name of a model"
          list="offered-models"
          placeholder={offered.length ? `Search ${offered.length} models` : 'Name of the model at the provider'}
          value={name}
          onChange={(e) => setName(e.target.value)}
          onKeyDown={(e) => { if (e.key === 'Enter') { e.preventDefault(); add(); } }}
        />
        <datalist id="offered-models">
          {offered.map((model) => <option key={model.name} value={model.name} />)}
        </datalist>
        <Button type="button" variant="secondary" onClick={add} disabled={!name.trim()}>
          <Plus className="w-4 h-4" />
          Add
        </Button>
      </div>
    </fieldset>
  );
}
