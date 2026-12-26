// Shown in place of a page that the role of the key or person does not allow

import { ShieldCheck } from 'lucide-react';
import type { Me } from '../lib/api';
import { roleTitle } from '../lib/roles';
import ConnectWithKey from './ConnectWithKey';
import { Card } from './ui';

export default function RoleGate({ me }: { me: Me }) {
  return (
    <Card className="max-w-xl mx-auto mt-8 p-6 space-y-5">
      <div className="flex items-start gap-3">
        <ShieldCheck className="w-6 h-6 mt-0.5 flex-shrink-0 text-brand-600 dark:text-brand-400" />
        <div>
          <h1 className="text-lg font-semibold text-surface-900 dark:text-white">{me.signed_in ? 'Your role' : 'Your key'} does not include this page</h1>
          <p className="text-surface-500">
            You are {me.signed_in ? 'signed in' : 'connected'} as {me.name} with the role {roleTitle(me.role)}. An admin can change the
            role, or you can connect with {me.signed_in ? 'an API' : 'another'} key.
          </p>
        </div>
      </div>
      <ConnectWithKey label="Another API key" />
    </Card>
  );
}
