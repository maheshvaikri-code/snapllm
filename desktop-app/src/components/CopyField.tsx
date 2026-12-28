import { useState } from 'react';
import { Check, Copy } from 'lucide-react';
import { IconButton, Input } from './ui';

export default function CopyField({ label, value }: { label: string; value: string }) {
  const [copied, setCopied] = useState(false);
  const copy = async () => {
    try {
      await navigator.clipboard.writeText(value);
      setCopied(true);
      setTimeout(() => setCopied(false), 2000);
    } catch {
      // Browsers block this on plain http; the text can still be selected
    }
  };
  return (
    <div className="flex items-end gap-2">
      <Input label={label} value={value} readOnly onFocus={(e) => e.target.select()} className="font-mono text-sm" />
      <IconButton
        icon={copied ? <Check className="w-4 h-4" /> : <Copy className="w-4 h-4" />}
        label={copied ? 'Copied' : `Copy ${label}`}
        onClick={() => void copy()}
      />
    </div>
  );
}
