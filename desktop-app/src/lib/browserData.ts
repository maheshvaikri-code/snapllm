// What this browser keeps: chats, pictures and agents are not on the server

const START = 'snapllm';
/** Looks and habits, which say nothing about a person */
const SETTINGS = ['snapllm-app-store', 'snapllm-comparison-price', 'snapllm_chat_tools', 'snapllm_agent_settings'];
const PERSON = 'snapllm_person';

const contentKeys = (): string[] =>
  Object.keys(localStorage).filter((key) => key.startsWith(START) && !SETTINGS.includes(key));

export const forgetContent = (): void => contentKeys().forEach((key) => localStorage.removeItem(key));

export const hasContent = (): boolean =>
  contentKeys().some((key) => key !== PERSON && !['', '[]', '{}', 'null'].includes(localStorage.getItem(key) ?? ''));

/**
 * Call with the id of whoever uses this page. If somebody else was signed in before, without signing out,
 * what that person left is deleted. Returns true then: the page may still show some of it.
 */
export const noticePerson = (id?: string): boolean => {
  if (!id?.startsWith('person_')) return false;    // API keys have no session that ends
  const before = localStorage.getItem(PERSON);
  if (before === id) return false;
  if (before) forgetContent();
  localStorage.setItem(PERSON, id);
  return before !== null;
};
