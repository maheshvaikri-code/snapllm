// Chooses from where an API key works

import { networksOf, type NetworksDraft } from '../lib/keyAccess';
import { Alert, Button, Textarea } from './ui';

export default function NetworksField({ draft, onChange, address }: {
  draft: NetworksDraft;
  onChange: (draft: NetworksDraft) => void;
  /** Of this browser, to suggest it. Null if a proxy hides it */
  address: string | null;
}) {
  const { everywhere, text } = draft;
  return (
    <fieldset className="space-y-2">
      <legend className="label">Works from</legend>
      {[true, false].map((all) => (
        <label key={String(all)} className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
          <input type="radio" name="networks" checked={everywhere === all} onChange={() => onChange({ ...draft, everywhere: all })} />
          {all ? 'Everywhere' : 'Some addresses'}
        </label>
      ))}
      {!everywhere && (
        <div className="pl-6 space-y-2">
          <Textarea
            aria-label="Allowed addresses"
            rows={3}
            value={text}
            onChange={(event) => onChange({ ...draft, text: event.target.value })}
            placeholder={'192.168.1.20\n10.0.0.0/8'}
            hint="One address or network on each line."
          />
          {address
            ? !networksOf(text).includes(address) && (
              <Button size="sm" variant="secondary" onClick={() => onChange({ ...draft, text: [...networksOf(text), address].join('\n') })}>
                Add this computer ({address})
              </Button>
            )
            : (
              <Alert variant="warning">
                A proxy hides where requests come from, so SnapLLM would refuse this key. Start SnapLLM
                with <code>--trusted-proxy</code> and the address of the proxy first.
              </Alert>
            )}
        </div>
      )}
    </fieldset>
  );
}
