import type { BatchGenerateResponse } from './api';

export interface BatchEntry {
  id: string;
  prompt: string;
  /** Only from imported files */
  systemPrompt?: string;
  result?: string;
  error?: string;
  tokens?: number;
  ms?: number;
}

export const MOST_PROMPTS = 64;

export const newEntry = (prompt = '', systemPrompt?: string): BatchEntry => ({ id: crypto.randomUUID(), prompt, systemPrompt });

/** Empty entries are not sent, so replies belong to the sent ones, not to the position in the list. */
export const addResults = (entries: BatchEntry[], sent: string[], results: BatchGenerateResponse['results']): BatchEntry[] =>
  entries.map((entry) => {
    const position = sent.indexOf(entry.id);
    if (position < 0) return entry;
    const reply = results[position];
    return reply?.success
      ? { ...entry, result: reply.generated_text, tokens: reply.tokens_generated, ms: reply.latency_ms }
      : { ...entry, error: reply?.error || 'The model gave no answer.' };
  });

/** Reads [{"prompt": "...", "system_prompt": "..."}] or {"items": [...]}; plain texts are fine too. */
export const parseBatchFile = (text: string): BatchEntry[] => {
  let parsed: unknown;
  try {
    parsed = JSON.parse(text);
  } catch {
    throw new Error('This is not a JSON file.');
  }
  const list = Array.isArray(parsed) ? parsed : (parsed as { items?: unknown } | null)?.items;
  const entries = (Array.isArray(list) ? list : []).flatMap((item): BatchEntry[] => {
    if (typeof item === 'string') return [newEntry(item)];
    if (typeof item?.prompt !== 'string') return [];
    return [newEntry(item.prompt, typeof item.system_prompt === 'string' ? item.system_prompt : undefined)];
  });
  if (entries.length === 0) throw new Error('The file contains no prompts. It needs a list such as [{"prompt": "..."}].');
  if (entries.length > MOST_PROMPTS) throw new Error(`The file has ${entries.length} prompts; at most ${MOST_PROMPTS} can run together.`);
  return entries;
};
