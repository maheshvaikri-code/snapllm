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

// Large files, answered in the background

export const MOST_REQUESTS = 50_000;
export const MOST_FILE_BYTES = 30 * 1024 * 1024;

export interface RequestFile {
  /** How many requests it has */
  count: number;
  /** Questions only. They still need a model */
  plain: boolean;
  endpoint: string;
}

const linesOf = (text: string) => text.replace(/^\uFEFF/, '').split(/\r?\n/).map((line) => line.trim()).filter(Boolean);

/** A file has a question on each line, or a whole request as JSON as for the OpenAI API. */
export const readRequestFile = (text: string): RequestFile => {
  const lines = linesOf(text);
  if (lines.length === 0) throw new Error('The file is empty.');
  if (lines.length > MOST_REQUESTS) {
    throw new Error(`The file has ${lines.length.toLocaleString('en-US')} lines. At most ${MOST_REQUESTS.toLocaleString('en-US')} fit into one.`);
  }
  let first: { custom_id?: unknown; url?: unknown } | null = null;
  try {
    first = JSON.parse(lines[0]);
  } catch {
    // A question
  }
  const isObject = typeof first === 'object' && first !== null;
  const isRequest = isObject && 'custom_id' in first! && typeof first!.url === 'string';
  if (isObject && !isRequest) {
    throw new Error('These lines are not requests for a batch. Each needs custom_id, method, url and body. Or use a text file with one question on each line.');
  }
  return { count: lines.length, plain: !isRequest, endpoint: isRequest ? first!.url as string : '/v1/chat/completions' };
};

export const toRequests = (text: string, model: string, instruction: string, maxTokens: number): string =>
  linesOf(text).map((question, index) => JSON.stringify({
    custom_id: `line-${index + 1}`, method: 'POST', url: '/v1/chat/completions',
    body: {
      model, max_tokens: maxTokens,
      messages: [...(instruction.trim() ? [{ role: 'system', content: instruction.trim() }] : []), { role: 'user', content: question }],
    },
  })).join('\n');

const textOf = (content: unknown): string =>
  typeof content === 'string' ? content
    : Array.isArray(content) ? content.map((part) => (typeof part?.text === 'string' ? part.text : '')).join('') : '';

/** The text of an answer of any endpoint, or everything if it is something else, such as vectors. */
const answerOf = (body: any): string => {
  const choice = body?.choices?.[0];
  if (choice) return textOf(choice.message?.content ?? choice.text);
  if (Array.isArray(body?.output)) return body.output.map((item: any) => (item?.type === 'message' ? textOf(item.content) : '')).join('');
  if (body?.type === 'message') return textOf(body.content);
  return JSON.stringify(body);
};

/** What somebody who reads only the table would miss */
const problemOf = (body: any, answer: string): string => {
  const reason = body?.choices?.[0]?.finish_reason ?? body?.stop_reason ?? body?.incomplete_details?.reason;
  if (reason === 'length' || reason === 'max_tokens' || reason === 'max_output_tokens') {
    return answer ? 'The answer is cut off. Allow longer answers' : 'The model needed all tokens for thinking. Allow longer answers';
  }
  if (reason === 'tool_calls' || reason === 'tool_use') return 'The model wants to use a tool';
  return answer.trim() ? '' : 'The answer is empty';
};

const questionOf = (body: any): string => {
  const asked = body?.messages ?? body?.input;
  if (Array.isArray(asked)) {
    const last = [...asked].reverse().find((item) => item?.role === 'user');
    return last ? textOf(last.content) : asked.filter((item) => typeof item === 'string').join('\n');
  }
  return textOf(asked ?? body?.prompt ?? body?.query);
};

/** Spreadsheets run texts that begin like this as formulas. */
const cell = (value: string): string => `"${(/^[=+\-@\t\r]/.test(value) && !/^-?[\d.,]+$/.test(value) ? `'${value}` : value).replace(/"/g, '""')}"`;

/** A table for spreadsheets. The requests may be missing if their file was deleted. */
export const toCsv = (requests: string, answers: string, errors: string): string => {
  const questions = new Map(linesOf(requests).map((line, index) => {
    const request = JSON.parse(line);
    return [request.custom_id as string, { index, text: questionOf(request.body) }] as const;
  }));
  const rows = linesOf(`${answers}\n${errors}`).map((line) => {
    const { custom_id: id, response, error } = JSON.parse(line);
    const good = response && response.status_code < 300;
    const answer = good ? answerOf(response.body) : '';
    const problem = good ? problemOf(response.body, answer) : error?.message ?? response?.body?.error?.message ?? 'No answer';
    return { id: id as string, answer, problem: String(problem) };
  });
  rows.sort((a, b) => (questions.get(a.id)?.index ?? 0) - (questions.get(b.id)?.index ?? 0));
  // The first characters tell Excel that it is UTF-8
  return `\uFEFFid,question,answer,problem\r\n${rows.map((row) =>
    [row.id, questions.get(row.id)?.text ?? '', row.answer, row.problem].map(cell).join(',')).join('\r\n')}\r\n`;
};
