// Pictures in chats

import type { StreamMessage } from './api';

/** What the server takes in one request */
const MOST_IN_REQUEST = 16;
export const MOST_IN_MESSAGE = 8;
/** Enough for models to read small text */
const LONGEST_SIDE = 1536;

interface WithPictures {
  role: 'user' | 'assistant' | 'system';
  content: string;
  pictures?: string[];
  /** Pictures that were there before the page was closed */
  lostPictures?: number;
}

/** A picture as a data URL that all models can read: a JPEG that is not too large. */
export const readPicture = async (file: Blob): Promise<string> => {
  const image = await createImageBitmap(file);
  const scale = Math.min(1, LONGEST_SIDE / Math.max(image.width, image.height));
  const canvas = document.createElement('canvas');
  canvas.width = Math.max(1, Math.round(image.width * scale));
  canvas.height = Math.max(1, Math.round(image.height * scale));
  const context = canvas.getContext('2d')!;
  context.fillStyle = 'white';  // JPEG has no transparent parts
  context.fillRect(0, 0, canvas.width, canvas.height);
  context.drawImage(image, 0, 0, canvas.width, canvas.height);
  image.close();
  return canvas.toDataURL('image/jpeg', 0.9);
};

/** The messages for the server. If there are too many pictures, the oldest are left out. */
export const messagesWithPictures = (messages: WithPictures[]): StreamMessage[] => {
  let room = MOST_IN_REQUEST;
  return [...messages].reverse().map(({ role, content, pictures = [], lostPictures = 0 }): StreamMessage => {
    const sent = room > 0 ? pictures.slice(-room) : [];
    room -= sent.length;
    const missing = pictures.length - sent.length + lostPictures;
    const text = missing > 0 ? `[${missing} picture${missing > 1 ? 's' : ''} no longer available]\n${content}` : content;
    if (sent.length === 0) return { role, content: text };
    return {
      role,
      content: [
        ...sent.map((url) => ({ type: 'image_url' as const, image_url: { url } })),
        ...(text ? [{ type: 'text' as const, text }] : []),
      ],
    };
  }).reverse();
};

/** Of sent messages by their id, and those for the next message. Other pages do not need them, but the way back does. */
const kept = new Map<string, string[]>();
export const draft: { pictures: string[] } = { pictures: [] };

export const keepPictures = (id: string, pictures: string[]) => { kept.set(id, pictures); };

/** Puts the pictures back into a saved message, unless the page was closed in the meantime. */
export const withKeptPictures = <T extends Omit<WithPictures, 'role'> & { id: string }>(message: T): T => {
  const pictures = kept.get(message.id);
  if (!pictures || message.pictures) return message;
  return { ...message, pictures, lostPictures: (message.lostPictures ?? 0) - pictures.length || undefined };
};

/** Pictures would soon fill the storage of the browser, so only their number is saved. */
export const withoutPictures = <T extends Omit<WithPictures, 'role'>>(message: T): T =>
  message.pictures?.length
    ? { ...message, pictures: undefined, lostPictures: (message.lostPictures ?? 0) + message.pictures.length }
    : message;
