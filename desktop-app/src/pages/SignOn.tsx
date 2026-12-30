// ============================================================================
// SnapLLM - Single Sign-On
// Company accounts instead of API keys for people who use the web UI
// ============================================================================

import { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Plus, Trash2 } from 'lucide-react';
import {
  getApiBaseUrl, getSignOn, handleApiError, listPeople, saveSignOn, setPersonBlocked,
  type Role, type SignOnReply, type SignOnRule,
} from '../lib/api';
import { draftOf, isValid, limitsOf } from '../lib/limits';
import { ROLES, roleTitle } from '../lib/roles';
import { compactNumber } from '../lib/usage';
import LimitFields from '../components/LimitFields';
import ScimCard from '../components/ScimCard';
import TeamSelect from '../components/TeamSelect';
import { Alert, Badge, Button, Card, IconButton, Input, Select, Spinner, Textarea, Toggle } from '../components/ui';

/** What differs between providers. The addresses in capitals have to be filled in. */
const PROVIDERS = [
  { name: 'Google', issuer: 'https://accounts.google.com', note: 'Google sends no groups. Give roles to email addresses.' },
  { name: 'Microsoft', issuer: 'https://login.microsoftonline.com/TENANT-ID/v2.0', note: 'Microsoft does not say whether an email address is verified, so allow * for everyone in your tenant, or use groups. Groups arrive as object IDs, and only if you add the groups claim to the ID token.' },
  { name: 'Okta', issuer: 'https://COMPANY.okta.com', note: 'For groups, add the scope groups and a groups claim to the app.' },
  { name: 'Keycloak', issuer: 'https://KEYCLOAK-ADDRESS/realms/REALM', note: 'For groups, add a "Group Membership" mapper to the client.' },
];

const roleOptions = (withAdmin: boolean) =>
  ROLES.filter(({ value }) => withAdmin || value !== 'admin').map(({ value, title }) => ({ value, label: title }));

/** With the present number, which can be another one that was set through the API */
const personalKeyOptions = (present: number) => [
  { value: '0', label: 'Not allowed' },
  ...[...new Set([30, 90, 180, 365, present])].filter((days) => days > 0).sort((a, b) => a - b).map((days) => ({
    value: String(days), label: `Allowed, until ${days} ${days === 1 ? 'day' : 'days'} after the last sign-in`,
  })),
];

const lines = (text: string): string[] => [...new Set(text.split(/[\s,]+/).filter(Boolean))];

export default function SignOn() {
  const { data, error, isLoading } = useQuery({ queryKey: ['signOn'], queryFn: getSignOn, refetchOnWindowFocus: false });
  return (
    <div className="space-y-6 max-w-4xl">
      <div className="max-w-2xl">
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Single Sign-On</h1>
        <p className="text-surface-500">
          People sign in to this web UI with their company account, such as Google, Microsoft, Okta or
          Keycloak. Apps keep using API keys.
        </p>
      </div>
      {error && <Alert variant="error">{handleApiError(error)}</Alert>}
      {isLoading && <div className="flex justify-center py-16"><Spinner /></div>}
      {data && !data.key_required && (
        <Alert variant="warning" title="Nobody has to sign in on this server">
          SnapLLM accepts connections only from this computer and has no admin key, so everyone here is
          an admin. Start it with SNAPLLM_API_KEY to make signing in necessary.
        </Alert>
      )}
      {data && !data.https_supported && (
        <Alert variant="warning" title="This build cannot reach most providers">
          They need https://, which the downloads and Docker images support. Your own build needs
          OpenSSL 3 and -DSNAPLLM_HTTPS=ON.
        </Alert>
      )}
      {data && <SignOnForm saved={data} />}
      {data?.configured && data.scim && <ScimCard scim={data.scim} />}
      {data?.configured && <People scim={data.scim?.enabled === true} />}
    </div>
  );
}

function SignOnForm({ saved: { settings, configured } }: { saved: SignOnReply }) {
  const queryClient = useQueryClient();
  const [form, setForm] = useState({
    ...settings,
    enabled: configured ? settings.enabled : true,
    public_url: settings.public_url || getApiBaseUrl(),
    allowed: settings.allowed.join('\n'),
  });
  const change = (part: Partial<typeof form>) => setForm((current) => ({ ...current, ...part }));
  const [hours, setHours] = useState(String(settings.session_hours));
  const [secret, setSecret] = useState('');
  const [hasSecret, setHasSecret] = useState(settings.has_client_secret);
  const [limits, setLimits] = useState(() => draftOf(settings));
  const provider = PROVIDERS.find(({ name }) => name === form.name);
  const hoursError = /^\d{1,3}$/.test(hours) && Number(hours) >= 1 && Number(hours) <= 720
    ? undefined : 'Enter a whole number from 1 to 720';
  const invalid = !form.name.trim() || !form.issuer.trim() || !form.client_id.trim() || !form.public_url.trim() ||
    hoursError !== undefined || !isValid(limits) || form.rules.some(({ match }) => !match.trim());

  const save = useMutation({
    mutationFn: () => {
      const { has_client_secret: _, ...rest } = form;
      return saveSignOn({
        ...rest,
        ...limitsOf(limits),
        name: form.name.trim(),
        issuer: form.issuer.trim(),
        client_id: form.client_id.trim(),
        public_url: form.public_url.trim(),
        allowed: lines(form.allowed),
        rules: form.rules.map((rule) => ({ ...rule, match: rule.match.trim() })),
        session_hours: Number(hours),
        ...(secret ? { client_secret: secret.trim() } : {}),
      });
    },
    onSuccess: async () => {
      setSecret('');
      const latest = await queryClient.fetchQuery({ queryKey: ['signOn'], queryFn: getSignOn, staleTime: 0 });
      setHasSecret(latest.settings.has_client_secret);
      void queryClient.invalidateQueries({ queryKey: ['me'] });
    },
  });
  const setRule = (index: number, part: Partial<SignOnRule>) =>
    change({ rules: form.rules.map((rule, at) => (at === index ? { ...rule, ...part } : rule)) });

  return (
    <form className="space-y-6" onSubmit={(event) => { event.preventDefault(); if (!invalid) save.mutate(); }}>
      <Card className="p-6 space-y-5">
        <Toggle
          checked={form.enabled}
          onChange={(enabled) => change({ enabled })}
          label="Allow single sign-on"
          description="When off, only API keys work, and everyone is signed out."
        />
        <Select
          label="Provider"
          value={provider?.name ?? 'other'}
          options={[...PROVIDERS.map(({ name }) => ({ value: name, label: name })), { value: 'other', label: 'Other (OpenID Connect)' }]}
          onChange={(event) => {
            const chosen = PROVIDERS.find(({ name }) => name === event.target.value);
            change(chosen ? { name: chosen.name, issuer: chosen.issuer } : { name: '', issuer: '' });
          }}
          hint={provider?.note}
        />
        {!provider && (
          <Input label="Name on the button" value={form.name} onChange={(e) => change({ name: e.target.value })} maxLength={40} />
        )}
        <Input
          label="Provider address"
          value={form.issuer}
          onChange={(e) => change({ issuer: e.target.value })}
          placeholder="https://login.example.com"
          hint="Also called issuer. Replace the parts in capitals with your own."
        />
        <Input
          label="Address of SnapLLM"
          value={form.public_url}
          onChange={(e) => change({ public_url: e.target.value })}
          hint="How people reach this web UI. It needs https://, except on this computer."
        />
        <div>
          <p className="label">Redirect address</p>
          <code className="block break-all text-sm text-surface-900 dark:text-surface-100">
            {form.public_url.trim().replace(/\/+$/, '')}/api/v1/auth/callback
          </code>
          <p className="mt-1.5 text-sm text-surface-500">
            Register SnapLLM at the provider as a web application with this address. The provider then shows
            a client ID and a client secret.
          </p>
        </div>
        <Input label="Client ID" value={form.client_id} onChange={(e) => change({ client_id: e.target.value })} autoComplete="off" />
        <Input
          label="Client secret"
          type="password"
          value={secret}
          onChange={(e) => setSecret(e.target.value)}
          placeholder={hasSecret ? 'Saved. Enter a new one to replace it.' : ''}
          autoComplete="new-password"
        />
      </Card>

      <Card className="p-6 space-y-5">
        <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Who may sign in</h2>
        <Textarea
          label="Email domains or addresses"
          rows={3}
          value={form.allowed}
          onChange={(e) => change({ allowed: e.target.value })}
          placeholder={'example.com\nana@example.org'}
          hint="One per line. Use * for everyone that the provider lets in. Groups and addresses below may sign in as well."
        />
        <div className="grid sm:grid-cols-2 gap-5">
          <Select
            label="Their role"
            options={roleOptions(false)}
            value={form.role}
            onChange={(e) => change({ role: e.target.value as Role })}
          />
          <TeamSelect label="Their team" value={form.team} onChange={(team) => change({ team })} />
        </div>
        <fieldset className="space-y-3">
          <legend className="label">Other roles and teams</legend>
          {form.rules.map((rule, index) => (
            <div key={index} className="flex flex-wrap sm:flex-nowrap items-start gap-2">
              <Input
                aria-label={`Group or email address ${index + 1}`}
                placeholder="Group, or email address"
                value={rule.match}
                onChange={(e) => setRule(index, { match: e.target.value })}
              />
              <div className="w-40 flex-shrink-0">
                <Select
                  aria-label={`Role ${index + 1}`}
                  options={roleOptions(true)}
                  value={rule.role}
                  onChange={(e) => setRule(index, { role: e.target.value as Role })}
                />
              </div>
              <div className="w-40 flex-shrink-0">
                <TeamSelect ariaLabel={`Team ${index + 1}`} none="As above" value={rule.team} onChange={(team) => setRule(index, { team })} />
              </div>
              <IconButton
                type="button"
                icon={<Trash2 className="w-4 h-4" />}
                label={`Remove role ${index + 1}`}
                onClick={() => change({ rules: form.rules.filter((_, at) => at !== index) })}
              />
            </div>
          ))}
          <Button
            type="button"
            variant="secondary"
            leftIcon={<Plus className="w-4 h-4" />}
            onClick={() => change({ rules: [...form.rules, { match: '', role: 'operator', team: null }] })}
          >
            Add role
          </Button>
          <p className="text-sm text-surface-500">If several match, the highest role and the first team count. They are checked at each sign-in.</p>
        </fieldset>
        <Input
          label="Hours until people sign in again"
          inputMode="numeric"
          value={hours}
          onChange={(e) => setHours(e.target.value)}
          error={hoursError}
          hint="Somebody who leaves a group or the company keeps access for up to this long. Block them below to end it at once."
        />
        <Select
          label="Personal API keys"
          options={personalKeyOptions(settings.personal_key_days ?? 0)}
          value={String(form.personal_key_days ?? 0)}
          onChange={(e) => change({ personal_key_days: Number(e.target.value) })}
          hint={form.personal_key_days
            ? 'People make keys for their own apps, which share their limits. Somebody who leaves the company keeps them for up to this long. Block them below to end it at once.'
            : 'If allowed, people make keys for their own apps, such as an editor. The keys share their limits.'}
        />
        <details>
          <summary className="cursor-pointer text-sm text-surface-600 dark:text-surface-300">Scopes and groups field</summary>
          <div className="mt-3 space-y-5">
            <Input label="Scopes" value={form.scopes} onChange={(e) => change({ scopes: e.target.value })} hint="What SnapLLM asks the provider for." />
            <Input label="Groups field" value={form.groups_claim} onChange={(e) => change({ groups_claim: e.target.value })} hint="Where the provider lists the groups of a person." />
          </div>
        </details>
      </Card>

      <Card className="p-6 space-y-5">
        <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Limits for each person</h2>
        <p className="text-surface-500">They do not apply to admins.</p>
        <LimitFields draft={limits} onChange={setLimits} subject="chats of people who sign in" />
      </Card>

      {save.error && <Alert variant="error">{handleApiError(save.error)}</Alert>}
      {save.isSuccess && (save.data
        ? <Alert variant="warning" title="Saved, but nobody can sign in yet">{save.data}</Alert>
        : <Alert variant="success">
            {form.enabled ? 'Saved. The provider answers. Try it in a private window before you close this one.' : 'Saved.'}
          </Alert>)}
      <div className="flex flex-wrap items-center gap-4">
        <Button type="submit" disabled={invalid} isLoading={save.isPending}>Save</Button>
        <p className="text-sm text-surface-500">Saving signs everyone out, also you if you signed in this way.</p>
      </div>
    </form>
  );
}

function People({ scim }: { scim: boolean }) {
  const queryClient = useQueryClient();
  const { data: people, error } = useQuery({ queryKey: ['people'], queryFn: listPeople, refetchInterval: 15000 });
  const block = useMutation({
    mutationFn: ({ id, blocked }: { id: string; blocked: boolean }) => setPersonBlocked(id, blocked),
    onSettled: () => queryClient.invalidateQueries({ queryKey: ['people'] }),
  });
  return (
    <Card className="p-6 space-y-4">
      <h2 className="text-lg font-semibold text-surface-900 dark:text-white">People</h2>
      {(error || block.error) && <Alert variant="error">{handleApiError(error ?? block.error)}</Alert>}
      {people?.length === 0 && <p className="text-surface-500">Nobody has signed in yet.</p>}
      {people && people.length > 0 && (
        <div tabIndex={0} role="region" aria-label="People" className="overflow-x-auto">
          <table className="w-full text-sm text-left">
            <thead className="text-surface-500 border-b border-surface-200 dark:border-surface-700">
              <tr>
                {['Person', 'Role', 'Team', 'Last sign-in', 'Tokens this month', 'Access'].map((title) => (
                  <th key={title} scope="col" className="py-2 pr-4 font-medium whitespace-nowrap">{title}</th>
                ))}
              </tr>
            </thead>
            <tbody className="divide-y divide-surface-100 dark:divide-surface-800">
              {people.map((person) => (
                <tr key={person.id} className="text-surface-900 dark:text-surface-100">
                  <td className="py-3 pr-4">
                    {person.name || person.email || person.id}
                    {person.name && person.email && <span className="block text-surface-500 break-all">{person.email}</span>}
                  </td>
                  <td className="py-3 pr-4">{roleTitle(person.role)}</td>
                  <td className="py-3 pr-4">{person.team ?? '–'}</td>
                  <td className="py-3 pr-4 whitespace-nowrap">{new Date(person.last_sign_in * 1000).toLocaleString()}</td>
                  <td className="py-3 pr-4">{compactNumber(person.tokens_this_month)}</td>
                  <td className="py-3">
                    <div className="flex items-center gap-3">
                      {person.blocked && <Badge variant="error">Blocked</Badge>}
                      {person.deactivated && <Badge variant="error">Deactivated by the provider</Badge>}
                      {scim && person.reported === false && (
                        <span title="SnapLLM would not hear when this person leaves. Check what the provider sends.">
                          <Badge variant="warning">No account reported</Badge>
                        </span>
                      )}
                      <Button
                        size="sm"
                        variant="secondary"
                        disabled={block.isPending}
                        aria-label={`${person.blocked ? 'Unblock' : 'Block'} ${person.email || person.name || person.id}`}
                        onClick={() => block.mutate({ id: person.id, blocked: !person.blocked })}
                      >
                        {person.blocked ? 'Unblock' : 'Block'}
                      </Button>
                    </div>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
    </Card>
  );
}
