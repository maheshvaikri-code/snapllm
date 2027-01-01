import { expect, test } from '@playwright/test';

test('the chats of 1.18.1 are still there', async ({ page }) => {
  const at = '2026-10-01T10:00:00.000Z';
  const messages = [
    { id: 'm1', role: 'user', content: 'How tall is the tower?', timestamp: at },
    { id: 'm2', role: 'assistant', content: 'It is **330 metres** tall.', timestamp: at, tokensPerSecond: 42, totalTokens: 9,
      latencyMs: 200, modelId: 'removed-model', cacheHit: true, contextTokens: 5, speedup: '2x', feedback: 'positive', thinking: null },
  ];
  const chat = (id: string, title: string, list: unknown[]) => ({
    id, title, messages: list, modelId: 'removed-model', createdAt: at, updatedAt: at, starred: id === 'c2',
  });
  await page.addInitScript((saved) => {
    for (const [key, value] of Object.entries(saved)) if (!localStorage.getItem(key)) localStorage.setItem(key, value);
  }, {
    snapllm_chat_messages: JSON.stringify(messages),
    snapllm_conversations: JSON.stringify([chat('c1', 'Tower', messages), chat('c2', 'Older chat', messages.slice(0, 1))]),
    snapllm_active_conversation: 'c1',
  });
  const problems: string[] = [];
  page.on('pageerror', (error) => problems.push(error.message));

  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/models/', (route) => route.fulfill({ json: { status: 'success', models: [], count: 0, current_model: null } }));
  for (let visit = 0; visit < 2; visit++) {
    await page.goto('/chat');
    await expect(page.getByText('330 metres')).toBeVisible();
    await expect(page.getByText('Older chat').first()).toBeVisible();
  }
  const kept = await page.evaluate(() => JSON.parse(localStorage.getItem('snapllm_conversations') ?? '[]'));
  expect(kept.map((one: { title: string; messages: unknown[] }) => [one.title, one.messages.length])).toEqual([['Tower', 2], ['Older chat', 1]]);
  expect(problems).toEqual([]);
});
