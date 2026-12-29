export interface LoadedModelRef {
  id: string;
}

export interface ModelStateRef extends LoadedModelRef {
  type?: string;
  status?: string;
}

/** Loaded models that text endpoints (chat, batch, contexts, switch) accept. */
export function loadedTextModels<T extends ModelStateRef>(models: T[] | undefined): T[] {
  return (models ?? []).filter(
    (model) => model.status === 'loaded' && (!model.type || model.type === 'llm'),
  );
}

/** Loaded models that can chat: text models, and vision models, which also see pictures. */
export function loadedChatModels<T extends ModelStateRef>(models: T[] | undefined): T[] {
  return (models ?? []).filter((model) => model.status === 'loaded' && (!model.type || model.type === 'llm' || model.type === 'vision'));
}

/** Text models on this computer cannot see. What models of other servers can do is not known. */
export const maySeePictures = (model: (ModelStateRef & { server?: string }) | undefined): boolean =>
  model?.type === 'vision' || Boolean(model?.server);

/** Loaded text models that run here. Only chats can use those on other servers. */
export function localTextModels<T extends ModelStateRef & { server?: string }>(models: T[] | undefined): T[] {
  return loadedTextModels(models).filter((model) => !model.server);
}

/** Resolve a request route from the latest server-authoritative loaded set. */
export function resolveLoadedModelId(
  selectedModelId: string,
  loadedModels: LoadedModelRef[],
): string {
  if (loadedModels.some((model) => model.id === selectedModelId)) {
    return selectedModelId;
  }
  return loadedModels.length === 1 ? loadedModels[0].id : '';
}
