// Tools that models suggest in chats. A person decides about each call.

import type { StreamMessage, ToolResult } from './api';
import { messagesWithPictures } from './pictures';

export interface ToolCall {
  id: string;
  /** As models know it: `<server>__<tool>` */
  name: string;
  /** JSON, as the model wrote it */
  arguments: string;
  state: 'waiting' | 'running' | 'done' | 'failed' | 'denied';
  /** What the model gets to read */
  result?: string;
}

interface WithTools {
  role: 'user' | 'assistant' | 'system';
  content: string;
  pictures?: string[];
  lostPictures?: number;
  toolCalls?: ToolCall[];
}

/** Models have to read it, and the browser saves it */
const LONGEST_RESULT = 20_000;
const DENIED = 'The user did not allow this call.';
const RUNNING = 'The user allowed this call. It is still running, so its result is not known yet. Do not repeat it.';
/** As many as the server accepts with a message */
export const MOST_TOOLS = 64;

export const isSettled = ({ state }: ToolCall): boolean => state === 'done' || state === 'failed' || state === 'denied';

/** Server and tool of a name. Names of servers have no underscores. */
export const splitName = (name: string): { server: string; tool: string } => {
  const at = name.indexOf('__');
  return at < 0 ? { server: '', tool: name } : { server: name.slice(0, at), tool: name.slice(at + 2) };
};

/** JavaScript rounds such numbers, so another one would be shown and sent than the model wrote. */
const hasRoundedNumber = (text: string): boolean =>
  (text.replace(/"(?:[^"\\]|\\.)*"/g, '""').match(/-?\d[\d.eE+-]*/g) ?? []).some((number) => {
    const value = Number(number);
    return !Number.isFinite(value) || (/^-?\d+$/.test(number) && !Number.isSafeInteger(value));
  });

/** Null if it cannot be used */
export const readArguments = (text: string): Record<string, unknown> | null => {
  if (hasRoundedNumber(text)) return null;
  try {
    const value: unknown = JSON.parse(text || '{}');
    return typeof value === 'object' && value !== null && !Array.isArray(value) ? value as Record<string, unknown> : null;
  } catch {
    return null;
  }
};

/** The text of a result. Models cannot get the other parts. */
export const resultText = ({ content, structured_content }: ToolResult): string => {
  const parts = content.map((part) => {
    if (part.type === 'text') return String(part.text ?? '');
    if (part.type === 'resource' && part.resource?.text) return part.resource.text;
    if (part.type === 'resource_link') return String(part.uri ?? '');
    return `[${part.type}, which cannot be shown here]`;
  });
  if (parts.length === 0 && structured_content !== undefined) parts.push(JSON.stringify(structured_content));
  const text = parts.join('\n') || 'Done, without a result.';
  return text.length > LONGEST_RESULT ? `${text.slice(0, LONGEST_RESULT)}\n[The rest was left out]` : text;
};

// Signs that cannot be seen or that change the direction of a text. They could hide what a tool does.
// eslint-disable-next-line no-misleading-character-class
const HIDDEN = /(?![\n\r\t])[\p{Cc}\p{Cf}\p{Co}\p{Zl}\p{Zp}\u115F\u1160\u2800\u3164\uFFA0\u{FE00}-\u{FE0D}\u{E0100}-\u{E01EF}]/gu;
export const visible = (text: string): string =>
  text.replace(HIDDEN, (sign) => `\\u{${sign.codePointAt(0)!.toString(16).toUpperCase()}}`);

/** Who writes on instead of answering has not allowed the calls that wait. Others go on running. */
export const denyOpenCalls = <T extends { toolCalls?: ToolCall[] }>(message: T): T =>
  message.toolCalls?.some(({ state }) => state === 'waiting')
    ? { ...message, toolCalls: message.toolCalls.map((call) => (call.state === 'waiting' ? { ...call, state: 'denied' as const } : call)) }
    : message;

/** Nobody waits for calls any more that ran when the page was left. */
export const endLostCalls = <T extends { toolCalls?: ToolCall[] }>(message: T): T =>
  message.toolCalls?.some(({ state }) => state === 'running')
    ? { ...message, toolCalls: message.toolCalls.map((call) => (call.state === 'running'
      ? { ...call, state: 'failed' as const, result: 'The page was left before the result arrived. The tool may have run.' } : call)) }
    : message;

/** The latest messages for the server, with the calls and their results */
export const messagesForModel = (messages: WithTools[], most: number): StreamMessage[] => {
  const plain = messagesWithPictures(messages);
  const all = messages.flatMap(({ toolCalls }, i): StreamMessage[] => {
    if (!toolCalls?.length) return [plain[i]];
    return [
      {
        role: 'assistant',
        content: messages[i].content,
        tool_calls: toolCalls.map(({ id, name, arguments: input }) => ({
          id, type: 'function' as const, function: { name, arguments: readArguments(input) ? input || '{}' : '{}' },
        })),
      },
      ...toolCalls.map(({ id, state, result }): StreamMessage => ({
        role: 'tool', tool_call_id: id, content: state === 'running' ? RUNNING : state === 'denied' ? DENIED : result ?? DENIED,
      })),
    ];
  });
  const latest = all.slice(-most);
  // A result without its call would be an error
  while (latest[0]?.role === 'tool') latest.shift();
  return latest;
};

interface CallPart { index?: number; id?: string; function?: { name?: string; arguments?: string } }

/** Calls arrive in pieces, with their number in each piece. */
export const addCallParts = (calls: ToolCall[], parts: CallPart[]): ToolCall[] => {
  const result = [...calls];
  for (const part of parts) {
    const at = part.index ?? result.length;
    const known = result[at];
    if (known) result[at] = { ...known, arguments: known.arguments + (part.function?.arguments ?? '') };
    else {
      result.push({
        id: part.id || crypto.randomUUID(), name: part.function?.name ?? '', arguments: part.function?.arguments ?? '', state: 'waiting',
      });
    }
  }
  return result;
};
