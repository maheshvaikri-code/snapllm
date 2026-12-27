import { expect, test } from '@playwright/test';
import type { Page, Route } from '@playwright/test';

// Live API checks are opt-in.  The browser suite must remain useful on a
// developer machine (and in CI) where no daemon is running; those checks are
// skipped with an explicit reason instead of turning an offline UI run red.
const liveApiConfigured = Boolean(process.env.SNAPLLM_E2E_API_COMMAND);

const routes = [
  ['/', 'Dashboard'],
  ['/chat', 'Chat'],
  ['/images', 'Image Studio'],
  ['/vision', 'Vision'],
  ['/models', 'Models'],
  ['/compare', 'A/B Compare'],
  ['/switch', 'Quick Switch'],
  ['/contexts', 'vPID L2 Contexts'],
  ['/playground', 'API Playground'],
  ['/batch', 'Batch Processing'],
  ['/metrics', 'Metrics'],
  ['/settings', 'Server Settings'],
  ['/about', 'About'],
  ['/help', 'Help'],
  ['/docs/api', 'API Reference'],
] as const;

test('all public UI routes render without runtime errors', async ({ page }) => {
  // Keep this route-rendering check in the ideal/connected UI state without
  // requiring a daemon.  The dedicated offline test below covers the error
  // state, while this test focuses on route and rendering regressions.
  await page.route('**/health', (route) => route.fulfill({
    status: 200,
    contentType: 'application/json',
    body: JSON.stringify({ status: 'ok', version: '1.18.1' }),
  }));
  // The Models page reports a failed folder scan in the console, so without
  // this the result depends on how quickly the missing daemon is noticed.
  await page.route('**/api/v1/models/scan', (route) => route.fulfill({ json: { models: [] } }));
  const errors: string[] = [];
  page.on('pageerror', (error) => errors.push(error.message));
  page.on('console', (message) => {
    if (message.type() === 'error' && !/Failed to load resource: the server responded with a status of \d+/.test(message.text())) {
      errors.push(message.text());
    }
  });

  for (const [path, visibleText] of routes) {
    await page.goto(path);
    await expect(page.getByText(visibleText, { exact: false }).first()).toBeVisible();
    if (liveApiConfigured) {
      await expect(page.locator('body')).not.toContainText('SnapLLM daemon is offline');
    }
  }

  expect(errors, errors.join('\n')).toEqual([]);
});

test('sidebar and command palette navigation reach their registered routes', async ({ page }) => {
  await page.goto('/');
  const links = [
    ['Dashboard', '/'],
    ['Chat', '/chat'],
    ['Images', '/images'],
    ['Vision', '/vision'],
    ['Models', '/models'],
    ['A/B Compare', '/compare'],
    ['Quick Switch', '/switch'],
    ['vPID L2 Contexts', '/contexts'],
    ['API Playground', '/playground'],
    ['Batch Processing', '/batch'],
    ['Metrics', '/metrics'],
    ['API Docs', '/docs/api'],
    ['Server Settings', '/settings'],
    ['About', '/about'],
    ['Help & Docs', '/help'],
  ] as const;

  for (const [label, path] of links) {
    await page.getByRole('link', { name: new RegExp(label, 'i') }).first().click();
    await expect(page).toHaveURL(new RegExp(`${path.replace('/', '\\/')}$`));
  }

  await page.goto('/');
  await page.keyboard.press('Control+k');
  await expect(page.getByPlaceholder(/type a command/i)).toBeVisible();
  await page.getByPlaceholder(/type a command/i).fill('API Docs');
  await page.getByRole('button', { name: /go to api docs/i }).click();
  await expect(page).toHaveURL(/\/docs\/api$/);
});

test('icon-only controls expose accessible names', async ({ page }) => {
  await page.goto('/');
  const unnamed = await page.locator('button').evaluateAll((buttons) => buttons.filter((button) => {
    const label = button.getAttribute('aria-label') || button.getAttribute('title') || button.textContent?.trim();
    return !label;
  }).length);
  expect(unnamed).toBe(0);
});

test('development proxy reaches the API and Playground executes health', async ({ page }) => {
  test.skip(!liveApiConfigured, 'Set SNAPLLM_E2E_API_COMMAND to run daemon-backed API checks');
  const response = await page.request.get('/health');
  expect(response.ok()).toBeTruthy();
  const health = await response.json();
  expect(health).toMatchObject({ status: 'ok' });
  expect(health.version).toMatch(/^\d+\.\d+\.\d+$/);

  await page.goto('/playground');
  await page.getByRole('button', { name: /send request/i }).click();
  await expect(page.getByText(/200/).first()).toBeVisible();
  await expect(page.locator('body')).toContainText('"status": "ok"');

  const browserPostStatus = await page.evaluate(async () => {
    const result = await fetch('/api/v1/generate', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ prompt: 'bounded browser request', max_tokens: -1 }),
    });
    return result.status;
  });
  // Depending on the daemon CORS allowlist, the browser-origin request may be
  // rejected before payload validation. Both outcomes prove the request did
  // not reach inference: 400 is malformed input, 403 is origin enforcement.
  expect([400, 403]).toContain(browserPostStatus);

  const evilOrigin = await page.request.post('/api/v1/generate', {
    headers: { Origin: 'https://evil.example' },
    data: { prompt: 'must be rejected', max_tokens: 1 },
  });
  expect(evilOrigin.status()).toBe(403);
});

test('low-weight model produces a response through the Chat UI', async ({ page }) => {
  const modelPath = process.env.SNAPLLM_E2E_MODEL_PATH;
  test.skip(!modelPath, 'Set SNAPLLM_E2E_MODEL_PATH to run live model loading');
  const load = await page.request.post('/api/v1/models/load', {
    data: {
      name: 'low-weight-ui-e2e',
      file_path: modelPath,
      strategy: 'cpu',
      n_gpu_layers: 0,
      context_size: 512,
    },
    timeout: 120_000,
  });
  expect(load.ok(), await load.text()).toBeTruthy();

  try {
    const listed = await page.request.get('/api/v1/models');
    expect(listed.ok(), await listed.text()).toBeTruthy();
    const listedBody = await listed.json();
    const loadedModel = listedBody.models?.find(
      (model: { id?: string }) => model.id === 'low-weight-ui-e2e',
    );
    // A zero GPU-layer load must be truthfully represented in the public
    // model registry; stale GPU labels mislead the UI and routing decisions.
    expect(loadedModel?.device).toBe('cpu');

    await page.goto('/chat');
    const modelSelect = page.locator('select').first();
    await expect(modelSelect.locator('option', { hasText: 'low-weight-ui-e2e' })).toHaveCount(1);
    await modelSelect.selectOption('low-weight-ui-e2e');
    await page.getByRole('button', { name: 'Settings' }).click();
    await page.locator('input[type="range"]').first().fill('64');
    const input = page.getByPlaceholder(/type your message/i);
    await expect(input).toBeEnabled();
    await input.fill('Reply briefly with hello.');
    await input.press('Enter');
    await expect(page.getByTestId('chat-message-user').last()).toContainText('Reply briefly with hello.');
    const assistant = page.getByTestId('chat-message-assistant').last();
    await expect(assistant).toBeVisible({ timeout: 120_000 });
    const responseText = (await assistant.innerText()).trim();
    expect(responseText.length).toBeGreaterThan(0);
    expect(responseText).not.toMatch(/streaming error|request failed|cannot connect/i);
  } finally {
    const unload = await page.request.post('/api/v1/models/unload', {
      data: { model_id: 'low-weight-ui-e2e' },
      timeout: 120_000,
    });
    expect(unload.ok(), await unload.text()).toBeTruthy();
  }
});

test('model management renders empty, loading, error, partial, and ideal states', async ({ browser }) => {
  const runState = async (
    handler: (route: Route) => Promise<unknown> | unknown,
    assertion: (page: Page) => Promise<void>,
  ) => {
    const page = await browser.newPage();
    await page.route('**/api/v1/models/**', handler);
    await page.goto('/models');
    await assertion(page);
    await page.close();
  };

  await runState(
    (route) => route.fulfill({ json: { status: 'success', models: [], count: 0, current_model: null } }),
    async (page) => expect(page.getByText('No models loaded')).toBeVisible(),
  );
  await runState(
    async (route) => {
      await new Promise((resolve) => setTimeout(resolve, 1000));
      await route.fulfill({ json: { status: 'success', models: [], count: 0, current_model: null } });
    },
    async (page) => expect(page.getByText('Loading models...')).toBeVisible(),
  );
  await runState(
    (route) => route.fulfill({ status: 503, json: { error: { message: 'unavailable' } } }),
    async (page) => expect(page.getByText('Unable to load models')).toBeVisible({ timeout: 15_000 }),
  );
  await runState(
    (route) => route.fulfill({
      json: {
        status: 'success',
        models: [{ id: 'partial-model', name: 'partial-model', active: false, status: 'loaded' }],
        count: 1,
        current_model: null,
      },
    }),
    async (page) => expect(page.getByText('partial-model', { exact: true }).first()).toBeVisible(),
  );
  await runState(
    (route) => route.fulfill({
      json: {
        status: 'success',
        models: [{
          id: 'ideal-model',
          name: 'ideal-model',
          active: true,
          status: 'loaded',
          type: 'llm',
          size_bytes: 1024,
          memory_usage_mb: 1,
        }],
        count: 1,
        current_model: 'ideal-model',
      },
    }),
    async (page) => expect(page.getByText('ideal-model', { exact: true }).first()).toBeVisible(),
  );
});

test('stalled health check leaves loading and reaches the offline state', async ({ page }) => {
  await page.route('**/health', async (route) => {
    await new Promise((resolve) => setTimeout(resolve, 750));
    await route.abort('timedout');
  });
  await page.goto('/');
  await expect(page.getByText('Connecting...', { exact: true })).toBeVisible();
  await expect(page.getByText('SnapLLM daemon is offline', { exact: true })).toBeVisible({
    timeout: 10_000,
  });
});

test('responsive: primary routes avoid horizontal document overflow', async ({ page }) => {
  for (const path of ['/', '/models', '/chat', '/playground', '/settings']) {
    await page.goto(path);
    const overflow = await page.evaluate(
      () => document.documentElement.scrollWidth - document.documentElement.clientWidth,
    );
    expect(overflow, `${path} overflows horizontally`).toBeLessThanOrEqual(1);
  }
});

test('contexts page lists chats separately from documents', async ({ page }) => {
  let chats: unknown[] = [];
  const reply = (route: Route, body: unknown) =>
    route.fulfill({ contentType: 'application/json', body: JSON.stringify(body) });
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.18.1' }));
  await page.route('**/api/v1/contexts', (route) => reply(route, { status: 'success', contexts: [], count: 0 }));
  await page.route('**/api/v1/contexts/stats', (route) => reply(route, {
    status: 'success', stats: { total_contexts: 0 }, chat_sessions: chats,
  }));

  await page.goto('/contexts');
  await expect(page.getByText('Chats are not listed here; they are under Chat Cache.')).toBeVisible();
  await expect(page.getByText('No conversation in memory.')).toBeVisible();

  // The button styles used to be missing from the production CSS
  const ingest = page.getByRole('button', { name: 'Ingest Context', exact: true });
  const padding = await ingest.evaluate((button) => parseFloat(getComputedStyle(button).paddingLeft));
  expect(padding).toBeGreaterThan(8);

  chats = [{ model_id: 'demo', token_count: 1234, context_size: 8192, in_use: false }];
  await page.getByRole('button', { name: 'Refresh' }).click();
  await expect(page.getByText('Chat Cache (1)')).toBeVisible();
  await expect(page.getByText('1,234 of 8,192 tokens')).toBeVisible();
  await expect(page.getByText('In memory', { exact: true })).toBeVisible();
});

test('contexts page explains reused documents, cut-off answers and errors', async ({ page }) => {
  const context = {
    context_id: 'ctx_1', model_id: 'demo', name: 'Handbook', token_count: 2931,
    memory_mb: 0, storage_size_mb: 219, tier: 'cold', saved: true, access_count: 2, status: 'on_disk',
  };
  const reply = (route: Route, body: unknown, status = 200) =>
    route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(body) });
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.18.1' }));
  await page.route('**/api/v1/models/', (route) => reply(route, {
    status: 'success', count: 1, current_model: 'demo',
    models: [{ id: 'demo', name: 'demo', type: 'llm', active: true, status: 'loaded' }],
  }));
  await page.route('**/api/v1/contexts', (route) => reply(route, {
    status: 'success', contexts: [context], count: 1, total_memory_mb: 0,
  }));
  await page.route('**/api/v1/contexts/stats', (route) => reply(route, {
    status: 'success', stats: { total_contexts: 1, cold_contexts: 1, cold_memory_mb: 219 },
  }));
  let ingested: Record<string, unknown> = {};
  await page.route('**/api/v1/contexts/ingest', (route) => {
    ingested = route.request().postDataJSON();
    return reply(route, { ...context, status: 'success', reused: true, message: 'The existing context is used.' });
  });
  let answered = false;
  await page.route('**/api/v1/contexts/ctx_1/query', (route) => {
    if (answered) {
      return reply(route, { error: { message: "Load the model 'demo' to use this context", code: 409 } }, 409);
    }
    answered = true;
    return reply(route, {
      status: 'success', context_id: 'ctx_1', response: 'Employees get 20 days', cache_hit: true,
      finish_reason: 'length', cut_off_by: 'max_tokens', latency_ms: 12, total_time_ms: 12,
      usage: { context_tokens: 2931, query_tokens: 8, generated_tokens: 5, total_tokens: 2944 },
    });
  });

  await page.goto('/contexts');
  await expect(page.getByText('Handbook')).toBeVisible();
  await expect(page.getByText('219.0 MB').first()).toBeVisible();

  await page.getByRole('button', { name: 'Ingest Context' }).first().click();
  await page.getByPlaceholder('e.g. Company handbook').fill('Handbook');
  await page.locator('select').last().selectOption('demo');
  await page.getByPlaceholder('Enter the context content').fill('Employees get 20 days of vacation.');
  await page.getByRole('button', { name: 'Ingest Context' }).last().click();
  await expect(page.getByText('The existing context is used.')).toBeVisible();
  expect(ingested).toMatchObject({ name: 'Handbook', model_id: 'demo' });

  await page.getByRole('button', { name: 'Query', exact: true }).click();
  await page.getByPlaceholder('Enter your query').fill('How many days?');
  await page.getByRole('button', { name: 'Send Query' }).click();
  await expect(page.getByText('The answer was cut off at Max Tokens.')).toBeVisible();
  await page.getByRole('button', { name: 'Send Query' }).click();
  await expect(page.getByText("Load the model 'demo' to use this context")).toBeVisible();
});
