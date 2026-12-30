/** Lines of "Name: value". Returns null if one is not like that. */
export const readHeaders = (text: string): Record<string, string> | null => {
  const headers: Record<string, string> = {};
  for (const line of text.split('\n').map((each) => each.trim()).filter(Boolean)) {
    const colon = line.indexOf(':');
    const value = line.slice(colon + 1).trim();
    if (colon < 1 || !value) return null;
    headers[line.slice(0, colon).trim()] = value;
  }
  return headers;
};
