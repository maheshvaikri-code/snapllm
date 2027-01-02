import { expect, test } from '@playwright/test';
import type { Page, Route } from '@playwright/test';

// Live API checks are opt-in.  The browser suite must remain useful on a
// developer machine (and in CI) where no daemon is running; those checks are
// skipped with an explicit reason instead of turning an offline UI run red.
const liveApiConfigured = Boolean(process.env.SNAPLLM_E2E_API_COMMAND);

const routes = [
  ['/', 'Dashboard'],
  ['/chat', 'Chat'],
  ['/images', 'Images'],
  ['/vision', 'Vision'],
  ['/speech', 'Speech'],
  ['/models', 'Models'],
  ['/compare', 'A/B Compare'],
  ['/switch', 'Quick Switch'],
  ['/routes', 'Routes'],
  ['/servers', 'Servers'],
  ['/tools', 'Tools'],
  ['/contexts', 'Contexts'],
  ['/playground', 'API Playground'],
  ['/batch', 'Batch Processing'],
  ['/metrics', 'Metrics'],
  ['/keys', 'API Keys'],
  ['/my-keys', 'My API Keys'],
  ['/teams', 'Teams'],
  ['/alerts', 'Alerts'],
  ['/guardrails', 'Guardrails'],
  ['/sign-on', 'Single Sign-On'],
  ['/usage', 'Usage'],
  ['/settings', 'Server Settings'],
  ['/about', 'About'],
  ['/help', 'Help'],
  ['/docs/api', 'API Docs'],
] as const;

const TOO_LARGE = { runs_on: 'too_large', tight: false, speed: null, tokens_per_second: null };

/** What the server suggests for a computer with 16 GB */
const SUGGESTIONS = {
  status: 'success', computer: { memory_bytes: 16 * 1024 ** 3, gpu: { name: 'Apple M6', shares_memory: true, memory_bytes: null } },
  suggestions: [
    { role: 'best', name: 'Qwen3 8B', text: 'For everyday questions and longer texts.', size: 5e9, tight: false, speed: 'good', tokens: 17 },
    { role: 'faster', name: 'Qwen3 4B', text: 'For everyday questions.', size: 2.5e9, tight: false, speed: 'fast', tokens: 39 },
    { role: 'better', name: 'Qwen3 14B', text: 'For harder questions.', size: 9e9, tight: true, speed: 'slow', tokens: 7 },
  ].map(({ size, tight, speed, tokens, ...one }) => {
    const repository = `Qwen/${one.name.replace(' ', '-')}-GGUF`;
    const file = `${one.name.replace(' ', '-')}-Q4_K_M.gguf`;
    return { ...one, repository, file, size_bytes: size, license: 'apache-2.0', url: `https://huggingface.co/${repository}/resolve/main/${file}?download=true`,
      fit: { runs_on: 'gpu', tight, speed, tokens_per_second: tokens } };
  }),
};

test('all public UI routes render without runtime errors', async ({ page }) => {
  // Keep this route-rendering check in the ideal/connected UI state without
  // requiring a daemon.  The dedicated offline test below covers the error
  // state, while this test focuses on route and rendering regressions.
  await page.route('**/health', (route) => route.fulfill({
    status: 200,
    contentType: 'application/json',
    body: JSON.stringify({ status: 'ok', version: '1.19.0' }),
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
    ['Speech', '/speech'],
    ['Models', '/models'],
    ['A/B Compare', '/compare'],
    ['Quick Switch', '/switch'],
    ['Routes', '/routes'],
    ['Servers', '/servers'],
    ['Tools', '/tools'],
    ['Contexts', '/contexts'],
    ['API Playground', '/playground'],
    ['Batch Processing', '/batch'],
    ['Metrics', '/metrics'],
    ['API Keys', '/keys'],
    ['Teams', '/teams'],
    ['Alerts', '/alerts'],
    ['Guardrails', '/guardrails'],
    ['Single Sign-On', '/sign-on'],
    ['Usage', '/usage'],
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
  await page.getByRole('option', { name: /go to api docs/i }).click();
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
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
  await page.route('**/api/v1/contexts', (route) => reply(route, { status: 'success', contexts: [], count: 0, unreadable: 1 }));
  await page.route('**/api/v1/contexts/stats', (route) => reply(route, {
    status: 'success', stats: { total_contexts: 0 }, chat_sessions: chats,
  }));

  await page.goto('/contexts');
  await expect(page.getByText('Chats are not listed here; they are under Recent chats.')).toBeVisible();
  await expect(page.getByText('No conversation in memory.')).toBeVisible();
  await expect(page.getByText('1 document cannot be opened')).toBeVisible();

  // The button styles used to be missing from the production CSS
  const ingest = page.getByRole('button', { name: 'Add document', exact: true });
  const padding = await ingest.evaluate((button) => parseFloat(getComputedStyle(button).paddingLeft));
  expect(padding).toBeGreaterThan(8);

  chats = [{ model_id: 'demo', token_count: 1234, context_size: 8192, in_use: false }];
  await page.getByRole('button', { name: 'Refresh' }).click();
  await expect(page.getByText('Recent chats (1)')).toBeVisible();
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
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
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

  await page.getByRole('button', { name: 'Add document' }).first().click();
  await page.getByPlaceholder('e.g. Company handbook').fill('Handbook');
  await page.locator('select').last().selectOption('demo');
  await page.getByPlaceholder('Paste the text here').fill('Employees get 20 days of vacation.');
  await page.getByRole('button', { name: 'Add document' }).last().click();
  await expect(page.getByText('The existing context is used.')).toBeVisible();
  expect(ingested).toMatchObject({ name: 'Handbook', model_id: 'demo' });

  await page.getByRole('button', { name: 'Ask', exact: true }).click();
  await page.getByPlaceholder('What do you want to know?').fill('How many days?');
  await page.getByRole('dialog').getByRole('button', { name: 'Ask' }).click();
  await expect(page.getByText('The answer was cut off at the longest length you allow.')).toBeVisible();
  await page.getByRole('dialog').getByRole('button', { name: 'Ask' }).click();
  await expect(page.getByText("Load the model 'demo' to use this context")).toBeVisible();
});

test('API keys page creates a key, shows it once and validates limits', async ({ page }) => {
  const none = { requests: 0, input_tokens: 0, cached_tokens: 0, output_tokens: 0, total_tokens: 0, latency_ms: 0, cost: 0 };
  const reply = (route: Route, body: unknown, status = 200) =>
    route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(body) });
  const keys: Array<Record<string, unknown>> = [];
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
  await page.route('**/api/v1/models/', (route) => reply(route, {
    status: 'success', count: 1, current_model: 'demo',
    models: [{ id: 'demo', name: 'demo', type: 'llm', active: true, status: 'loaded' }],
  }));
  let sent: Record<string, unknown> = {};
  await page.route('**/api/v1/keys', (route) => {
    if (route.request().method() === 'GET') {
      return reply(route, { keys, key_required: false, server_date: '2026-01-30' });
    }
    sent = route.request().postDataJSON();
    const key = {
      ...sent, id: 'key_1', hint: 'cdef', created_at: 1, enabled: true, last_used_at: null,
      today: { ...none, total_tokens: 900 }, this_month: none,
    };
    keys.push(key);
    return reply(route, { api_key: 'snapllm_secret_cdef', key }, 201);
  });
  await page.route('**/api/v1/keys/key_1', (route) => {
    if (route.request().method() === 'DELETE') keys.length = 0;
    else Object.assign(keys[0], route.request().postDataJSON());
    return reply(route, { status: 'success', key: keys[0] });
  });

  await page.route('**/api/v1/teams', (route) => reply(route, { teams: [
    { id: 'team_1', name: 'Support', enabled: false, allowed_models: ['demo'], allow_cloud: false },
  ] }));

  await page.goto('/keys');
  await expect(page.getByText('Limits are voluntary on this server')).toBeVisible();
  await page.getByRole('button', { name: 'New key' }).click();
  const create = page.getByRole('button', { name: 'Create key' });
  await expect(create).toBeDisabled();
  await page.getByLabel('Name', { exact: true }).fill('Chatbot');
  await page.getByLabel('Only these').check();
  await expect(create).toBeDisabled();
  await page.getByLabel('demo', { exact: true }).check();
  await page.getByLabel('Tokens per day').fill('1.5');
  await expect(page.getByText(/Enter a whole number/)).toBeVisible();
  await expect(create).toBeDisabled();
  await page.getByLabel('Tokens per day').fill('1000');
  await page.getByRole('switch', { name: 'Allow cloud providers' }).click();
  await page.getByLabel(/Cloud budget/).fill('7,5');
  await expect(create).toBeDisabled();
  await page.getByLabel(/Cloud budget/).fill('7.5');
  await page.getByLabel('Team', { exact: true }).selectOption('Support');
  await create.click();

  await expect(page.getByLabel('API key', { exact: true })).toHaveValue('snapllm_secret_cdef');
  expect(sent).toEqual({
    name: 'Chatbot', role: 'user', allowed_models: ['demo'], requests_per_minute: 0, tokens_per_day: 1000, tokens_per_month: 0,
    allow_cloud: true, tool_servers: [], cost_per_month: 7.5, team: 'team_1', allowed_networks: [], expires_at: null,
  });
  await page.keyboard.press('Escape');  // Must not hide a key that cannot be shown again
  await expect(page.getByLabel('API key', { exact: true })).toBeVisible();
  await page.getByRole('button', { name: 'I have copied the key' }).click();
  await expect(page.getByText('snapllm_secret_cdef')).toHaveCount(0);
  await expect(page.getByText('900 of 1,000')).toBeVisible();
  await expect(page.getByText('$0 of $7.50')).toBeVisible();
  await expect(page.getByText('Team paused')).toBeVisible();
  await expect(page.getByText(/the team may not use cloud providers/)).toBeVisible();

  await page.getByRole('switch', { name: 'Chatbot is on' }).click();
  await expect(page.getByText('Off', { exact: true })).toBeVisible();
  await page.getByRole('button', { name: 'Delete Chatbot' }).click();
  await page.getByRole('button', { name: 'Delete key' }).click();
  await expect(page.getByText('No API keys yet')).toBeVisible();
});

test('a key expires, is tied to addresses and gets renewed', async ({ page }) => {
  const none = { requests: 0, input_tokens: 0, cached_tokens: 0, output_tokens: 0, total_tokens: 0, latency_ms: 0, cost: 0 };
  const now = Math.floor(Date.now() / 1000);
  const base = {
    role: 'user', team: null, enabled: true, expired: false, created_at: 1, last_used_at: null, allowed_models: [], allowed_networks: [],
    requests_per_minute: 0, tokens_per_day: 0, tokens_per_month: 0, allow_cloud: false, cost_per_month: 0, tool_servers: [],
    today: none, this_month: none, expires_at: null, old_key: null,
  };
  const keys: Array<Record<string, unknown>> = [
    { ...base, id: 'key_1', name: 'Bot', hint: 'aaaa', expires_at: now + 5 * 86400 + 60 },
    { ...base, id: 'key_2', name: 'Old job', hint: 'bbbb', expires_at: now - 60, expired: true },
  ];
  let address: string | null = '192.168.1.7';
  let sent: Record<string, unknown> = {};
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/teams', (route) => route.fulfill({ json: { teams: [] } }));
  await page.route('**/api/v1/keys', (route) => {
    if (route.request().method() === 'GET') {
      return route.fulfill({ json: { keys, key_required: true, your_address: address, server_date: '2026-01-30' } });
    }
    sent = route.request().postDataJSON();
    return route.fulfill({ status: 201, json: { api_key: 'snapllm_new', key: {} } });
  });
  await page.route('**/api/v1/keys/key_1', (route) => {
    sent = route.request().postDataJSON();
    if (sent.stop_old_key) keys[0].old_key = null;
    return route.fulfill({ json: { key: keys[0] } });
  });
  await page.route('**/api/v1/keys/*/renew', (route) => {
    sent = route.request().postDataJSON();
    if (route.request().url().includes('key_1')) Object.assign(keys[0], { hint: 'cccc', old_key: { hint: 'aaaa', works_until: now + 86400 } });
    return route.fulfill({ json: { api_key: 'snapllm_renewed', key: keys[0] } });
  });
  const shot = async (name: string) => { if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/${name}.png`, fullPage: true }); };

  await page.goto('/keys');
  const bot = page.getByTestId('key-Bot');
  await expect(bot.getByText('Expires in 5 days')).toBeVisible();
  await expect(page.getByTestId('key-Old job').getByText('Expired', { exact: true })).toBeVisible();
  await shot('keys');

  // Renewal
  await page.getByRole('button', { name: 'Renew Bot' }).click();
  await expect(page.getByLabel('Expires')).toHaveValue('90');
  await expect(page.getByRole('button', { name: 'Renew key' })).toBeDisabled();  // What happens to the old key is a decision
  await page.getByLabel('Old key').selectOption('Keep it for 1 day');
  await shot('renew');
  await page.getByRole('button', { name: 'Renew key' }).click();
  await expect(page.getByLabel('API key', { exact: true })).toHaveValue('snapllm_renewed');
  expect(sent.keep_old_seconds).toBe(86400);
  expect(Math.abs(Number(sent.expires_at) - now - 90 * 86400)).toBeLessThan(120);
  await page.getByRole('button', { name: 'I have copied the key' }).click();
  await expect(bot.getByText(/The old key …aaaa still works for/)).toBeVisible();
  await shot('renewed');
  await bot.getByRole('button', { name: 'Stop it now' }).click();
  await expect(bot.getByText(/still works/)).toHaveCount(0);
  expect(sent).toEqual({ stop_old_key: true });

  // Changing other things keeps the end, and an expired key is only revived by a renewal
  await page.getByRole('button', { name: 'Edit Bot' }).click();
  await expect(page.getByLabel('Expires')).toHaveValue('keep');
  await page.getByRole('button', { name: 'Save' }).click();
  await expect(page.getByRole('dialog')).toHaveCount(0);
  expect('expires_at' in sent || 'allowed_networks' in sent).toBe(false);
  await page.getByRole('button', { name: 'Edit Old job' }).click();
  await expect(page.getByText(/renew the key to use it again/)).toBeVisible();
  await page.getByRole('button', { name: 'Cancel' }).click();
  await page.getByRole('button', { name: 'Renew Old job' }).click();
  await expect(page.getByText('The old key has expired and stays unusable.')).toBeVisible();
  await expect(page.getByLabel('Old key')).toHaveCount(0);
  await page.getByRole('button', { name: 'Cancel' }).click();

  // Addresses and a date
  await page.getByRole('button', { name: 'New key' }).click();
  await page.getByLabel('Name', { exact: true }).fill('Office');
  const create = page.getByRole('button', { name: 'Create key' });
  await page.getByLabel('Expires').selectOption('date');
  await expect(create).toBeDisabled();
  await page.getByLabel('Last day').fill('2020-01-01');
  await expect(page.getByText('Choose today or a later day')).toBeVisible();
  await page.getByLabel('Last day').fill('2040-01-31');
  await page.getByLabel('Some addresses').check();
  await expect(create).toBeDisabled();
  await page.getByRole('button', { name: 'Add this computer (192.168.1.7)' }).click();
  await page.getByLabel('Allowed addresses').fill('192.168.1.7\n10.0.0.0/8');
  await shot('form');
  await create.click();
  await expect(page.getByLabel('API key', { exact: true })).toHaveValue('snapllm_new');
  expect(sent.allowed_networks).toEqual(['192.168.1.7', '10.0.0.0/8']);
  expect(new Date(Number(sent.expires_at) * 1000).getFullYear()).toBe(2040);
  await page.getByRole('button', { name: 'I have copied the key' }).click();

  address = null;
  await page.reload();
  await page.getByRole('button', { name: 'New key' }).click();
  await page.getByLabel('Some addresses').check();
  await expect(page.getByText(/A proxy hides where requests come from/)).toBeVisible();
});

test('people make their own keys, and an admin can stop them', async ({ page }) => {
  const now = Math.floor(Date.now() / 1000);
  const shot = async (name: string) => { if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/${name}.png`, fullPage: true }); };
  const me = { id: 'person_1', name: 'ana@example.com', role: 'user', signed_in: true, personal_keys: true };
  const keys: Array<Record<string, unknown>> = [];
  let sent: Record<string, unknown> = {};
  let until = now + 30 * 86400;
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/me', (route) => route.fulfill({ json: me }));
  await page.route('**/api/v1/me/keys', (route) => {
    if (route.request().method() === 'GET') {
      return route.fulfill({ json: { keys, days: 30, sign_in_before: until, your_address: '10.0.0.7' } });
    }
    sent = route.request().postDataJSON();
    keys.push({ ...sent, id: 'key_1', hint: 'cdef', created_at: now, enabled: true, last_used_at: null, expired: false, old_key: null });
    return route.fulfill({ status: 201, json: { api_key: 'snapllm_mine', key: keys[0] } });
  });
  await page.route('**/api/v1/me/keys/key_1/renew', (route) => {
    sent = route.request().postDataJSON();
    return route.fulfill({ json: { api_key: 'snapllm_renewed', key: keys[0] } });
  });
  await page.route('**/api/v1/me/keys/key_1', (route) => { keys.length = 0; return route.fulfill({ json: {} }); });

  await page.goto('/chat');
  await page.getByRole('link', { name: 'My API Keys' }).click();
  await expect(page.getByText(/30 days after your last sign-in/)).toBeVisible();
  await page.getByRole('button', { name: 'New key' }).click();
  await page.getByLabel('Name', { exact: true }).fill('Editor');
  await page.getByLabel('Some addresses').check();
  await expect(page.getByRole('button', { name: 'Create key' })).toBeDisabled();
  await page.getByRole('button', { name: 'Add this computer (10.0.0.7)' }).click();
  await shot('own-form');
  await page.getByRole('button', { name: 'Create key' }).click();
  await expect(page.getByLabel('API key', { exact: true })).toHaveValue('snapllm_mine');
  expect(sent).toMatchObject({ name: 'Editor', allowed_networks: ['10.0.0.7'] });
  expect(Math.abs(Number(sent.expires_at) - now - 90 * 86400)).toBeLessThan(120);
  await page.getByRole('button', { name: 'I have copied the key' }).click();
  await shot('own-keys');
  await page.getByRole('button', { name: 'Renew Editor' }).click();
  await page.getByLabel('Old key').selectOption('Stop it now');
  await page.getByRole('button', { name: 'Renew key' }).click();
  await expect(page.getByLabel('API key', { exact: true })).toHaveValue('snapllm_renewed');
  expect(sent).toEqual({ keep_old_seconds: 0 });
  await page.getByRole('button', { name: 'I have copied the key' }).click();
  await page.getByRole('button', { name: 'Delete Editor' }).click();
  await page.getByRole('button', { name: 'Delete key' }).click();
  await expect(page.getByText('No keys yet')).toBeVisible();

  until = now - 60;
  await page.reload();
  await expect(page.getByText('Your keys have stopped')).toBeVisible();
  await expect(page.getByRole('button', { name: 'New key' })).toBeDisabled();

  // Without the permission there is no link, and the page says why
  me.personal_keys = false;
  await page.reload();
  await expect(page.getByText('You cannot make personal keys here')).toBeVisible();
  await expect(page.getByRole('link', { name: 'My API Keys' })).toHaveCount(0);

  // An admin
  Object.assign(me, { role: 'admin', name: 'boss@example.com' });
  const none = { requests: 0, input_tokens: 0, cached_tokens: 0, output_tokens: 0, total_tokens: 0, latency_ms: 0, cost: 0 };
  const theirs = {
    id: 'key_2', name: 'Script', hint: 'bbbb', role: 'user', team: null, enabled: true, created_at: 1, last_used_at: null, allowed_models: [],
    requests_per_minute: 0, tokens_per_day: 0, tokens_per_month: 0, allow_cloud: false, cost_per_month: 0, tool_servers: [],
    today: none, this_month: none, expires_at: null, expired: false, old_key: null, owner: 'person_1', owner_name: 'ana@example.com',
  };
  await page.route('**/api/v1/teams', (route) => route.fulfill({ json: { teams: [] } }));
  await page.route('**/api/v1/keys', (route) => route.fulfill({ json: { keys: [theirs], key_required: true, server_date: '2026-01-30' } }));
  await page.route('**/api/v1/keys/key_2', (route) => {
    sent = route.request().postDataJSON();
    Object.assign(theirs, sent);
    return route.fulfill({ json: { key: theirs } });
  });
  await page.goto('/keys');
  await expect(page.getByText('No API keys yet')).toBeVisible();
  await expect(page.getByRole('cell', { name: 'ana@example.com', exact: true })).toBeVisible();
  await expect(page.getByRole('button', { name: /^(Edit|Renew) / })).toHaveCount(0);
  await page.getByRole('switch', { name: 'Script of ana@example.com is on' }).click();
  await expect(page.getByRole('switch', { name: 'Script of ana@example.com is on' })).not.toBeChecked();
  expect(sent).toEqual({ enabled: false });
  await shot('admin-keys');
  await page.getByRole('button', { name: 'Delete Script of ana@example.com' }).click();
  await expect(page.getByText(/Its owner can make a new one/)).toBeVisible();
});

test('a team is created, paused and deleted', async ({ page }) => {
  const amount = { requests: 0, input_tokens: 0, cached_tokens: 0, output_tokens: 0, total_tokens: 0, latency_ms: 0, cost: 0 };
  const teams: Array<Record<string, unknown>> = [];
  let sent: Record<string, unknown> = {};
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/teams', (route) => {
    if (route.request().method() === 'GET') return route.fulfill({ json: { teams } });
    sent = route.request().postDataJSON();
    teams.push({ ...sent, id: 'team_1', created_at: 1, enabled: true, keys: 2, today: { ...amount, total_tokens: 850 }, this_month: { ...amount, cost: 3 } });
    return route.fulfill({ status: 201, json: { team: teams[0] } });
  });
  await page.route('**/api/v1/teams/team_1', (route) => {
    if (route.request().method() === 'DELETE') {
      return route.fulfill({ status: 409, json: { error: { message: 'People who sign in get this team' } } });
    }
    Object.assign(teams[0], route.request().postDataJSON());
    return route.fulfill({ json: { team: teams[0] } });
  });

  await page.goto('/teams');
  await page.getByRole('button', { name: 'New team' }).click();
  const create = page.getByRole('button', { name: 'Create team' });
  await expect(create).toBeDisabled();
  await page.getByLabel('Name', { exact: true }).fill(' Support ');
  await page.getByLabel('Tokens per day').fill('1000');
  await page.getByRole('switch', { name: 'Allow cloud providers' }).click();
  await page.getByLabel(/Cloud budget/).fill('20');
  await create.click();
  await expect(page.getByText('850 of 1,000')).toBeVisible();
  await expect(page.getByText('$3 of $20')).toBeVisible();
  expect(sent).toEqual({
    name: 'Support', allowed_models: [], requests_per_minute: 0, tokens_per_day: 1000, tokens_per_month: 0, allow_cloud: true, tool_servers: [], cost_per_month: 20,
  });
  await page.getByRole('switch', { name: 'Support may use models' }).click();
  await expect(page.getByText('Paused', { exact: true })).toBeVisible();

  await page.getByRole('button', { name: 'Delete Support' }).click();
  await expect(page.getByText(/still has API keys/)).toBeVisible();
  await expect(page.getByRole('button', { name: 'Delete team' })).toBeDisabled();
  await page.getByRole('button', { name: 'Cancel' }).click();
  teams[0].keys = 0;
  await page.reload();
  await page.getByRole('button', { name: 'Delete Support' }).click();
  await page.getByRole('button', { name: 'Delete team' }).click();
  await expect(page.getByText('People who sign in get this team')).toBeVisible();
});

test('a webhook is added, tested, changed and deleted', async ({ page }) => {
  let webhooks: Array<Record<string, unknown>> = [];
  let percent = 80;
  const sent: Array<Record<string, unknown>> = [];
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/alerts', (route) => {
    if (route.request().method() === 'POST') percent = route.request().postDataJSON().warn_at_percent;
    return route.fulfill({ json: { warn_at_percent: percent, webhooks, https_supported: true, recent: [
      { id: 'a1', type: 'limit.warning', time: 1770000000, message: "The team 'Support' used 80% of its tokens." },
    ] } });
  });
  await page.route('**/api/v1/alerts/webhooks', (route) => {
    sent.push(route.request().postDataJSON());
    webhooks = [{ ...sent[0], url: undefined, id: 'w1', enabled: true, address: 'https://hooks.example.com:443', last_success: null, problem: null, waiting: 0 }];
    return route.fulfill({ status: 201, json: { webhook: webhooks[0], signing_secret: 'whsec_abc' } });
  });
  await page.route('**/api/v1/alerts/webhooks/w1', (route) => {
    if (route.request().method() === 'DELETE') webhooks = [];
    else sent.push(route.request().postDataJSON());
    return route.fulfill({ json: { webhook: webhooks[0] } });
  });
  await page.route('**/api/v1/alerts/webhooks/w1/test', (route) => route.fulfill({ json: { problem: 'hooks.example.com answered with status 404' } }));

  await page.goto('/alerts');
  await expect(page.getByText("The team 'Support' used 80% of its tokens.")).toBeVisible();
  await page.getByLabel(/Warn when/).selectOption('90');
  await expect.poll(() => percent).toBe(90);

  await page.getByRole('button', { name: 'Add webhook' }).click();
  const dialog = page.getByRole('dialog');
  const add = dialog.getByRole('button', { name: 'Add webhook' });
  await expect(add).toBeDisabled();
  await dialog.getByLabel('Name', { exact: true }).fill('Ops');
  await dialog.getByLabel('Sends to').selectOption('json');
  await dialog.getByLabel('Address', { exact: true }).fill('https://hooks.example.com/abc');
  await dialog.getByRole('checkbox', { name: /Wrong API keys/ }).uncheck();
  await add.click();
  await expect(page.getByRole('textbox', { name: 'Signing secret' })).toHaveValue('whsec_abc');
  expect(sent[0]).toEqual({ name: 'Ops', url: 'https://hooks.example.com/abc', format: 'json', topics: ['limits', 'servers', 'errors'] });
  await page.getByRole('button', { name: 'Done' }).click();

  await page.getByRole('button', { name: 'Send test' }).click();
  await expect(page.getByText(/answered with status 404/)).toBeVisible();
  await page.getByRole('button', { name: 'Edit Ops' }).click();
  await page.getByLabel('Name', { exact: true }).fill('Night');
  await page.getByRole('button', { name: 'Save' }).click();
  await expect.poll(() => sent[1]).toEqual({ name: 'Night', format: 'json', topics: ['limits', 'servers', 'errors'] });
  await page.getByRole('button', { name: 'Delete Ops' }).click();
  await page.getByRole('button', { name: 'Delete webhook' }).click();
  await expect(page.getByText('No webhooks yet')).toBeVisible();
});

test('guardrails are turned on, changed and tried', async ({ page }) => {
  const names = ['secrets', 'cards', 'ibans', 'us_ssn', 'emails', 'words'];
  const state = {
    applies_to: 'cloud', words: [] as string[], problem: null as string | null,
    rules: Object.fromEntries(names.map((name) => [name, 'off'])),
    counts: Object.fromEntries(names.map((name) => [name, { masked: 0, blocked: name === 'cards' ? 1 : 0 }])),
  };
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/guardrails', (route) => {
    if (route.request().method() === 'POST') {
      const { rules, ...others } = route.request().postDataJSON();
      Object.assign(state, others);
      Object.assign(state.rules, rules);
    }
    return route.fulfill({ json: state });
  });
  await page.route('**/api/v1/guardrails/test', (route) => {
    const blocked = route.request().postDataJSON().text === 'card';
    return route.fulfill({ json: blocked
      ? { found: { cards: 1 }, blocked, message: 'It has a card', text: null }
      : { found: { emails: 1 }, blocked, message: null, text: 'Hi [email address 1 removed]' } });
  });

  await page.goto('/guardrails');
  await page.getByRole('button', { name: 'Turn on these rules' }).click();
  await expect(page.getByLabel('Payment cards')).toHaveValue('mask');
  await expect(page.getByLabel('Email addresses')).toHaveValue('off');
  await expect(page.getByText('All rules are off')).toHaveCount(0);
  await expect(page.getByText('1 request refused')).toBeVisible();
  await page.getByLabel('Email addresses').selectOption('block');
  await expect.poll(() => state.rules.emails).toBe('block');
  await page.getByLabel('Check requests to').selectOption('all');
  await expect.poll(() => state.applies_to).toBe('all');

  const save = page.getByRole('button', { name: 'Save words' });
  await expect(save).toBeDisabled();
  await page.getByLabel('Words and phrases').fill('Falcon\n\n Eagle ');
  await expect(page.getByText(/These words are allowed at the moment/)).toBeVisible();
  await save.click();
  await expect.poll(() => state.words).toEqual(['Falcon', ' Eagle ']);
  await expect(save).toBeDisabled();

  await page.getByLabel('Try it').fill('Hi ann@example.com');
  await page.getByRole('button', { name: 'Check text' }).click();
  await expect(page.getByText('Hi [email address 1 removed]')).toBeVisible();
  await page.getByLabel('Try it').fill('card');
  await page.getByRole('button', { name: 'Check text' }).click();
  await expect(page.getByText('It has a card')).toBeVisible();

  state.problem = 'guardrails.json is damaged.';
  await page.reload();
  await expect(page.getByText('Nothing is sent to other servers')).toBeVisible();
  await expect(page.getByLabel('Payment cards')).toBeDisabled();
});

test('routes page creates, reorders, renames and deletes a route', async ({ page }) => {
  const reply = (route: Route, body: unknown, status = 200) =>
    route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(body) });
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
  await page.route('**/api/v1/models/', (route) => reply(route, {
    status: 'success', count: 2, current_model: 'small',
    models: ['small', 'big'].map((id) => ({ id, name: id, type: 'llm', status: 'loaded' })),
  }));
  let routes: Array<Record<string, unknown>> = [];
  let sent: Record<string, unknown> = {};
  await page.route('**/api/v1/routes', (route) => {
    if (route.request().method() === 'GET') return reply(route, { status: 'success', routes });
    sent = route.request().postDataJSON();
    const names = sent.models as string[];
    routes = [{
      name: sent.name, mode: sent.mode, active_model: names.find((name) => name !== 'later'),
      models: names.map((name) => ({ name, loaded: name !== 'later', usual_cost: name === 'later' ? 0.0123 : 0, usual_seconds: name === 'later' ? null : 2.34, share: (sent.shares as number[] | undefined)?.[names.indexOf(name)] ?? null })),
    }];
    return reply(route, { status: 'success', name: sent.name });
  });
  await page.route('**/api/v1/servers', (route) => reply(route, {
    status: 'success', https_supported: true,
    servers: ['one', 'two'].map((name) => ({ name, models: ['org/big-model', `only-${name}`] })),
  }));
  let deleted = '';
  await page.route('**/api/v1/routes/*', (route) => {
    deleted = route.request().url();
    routes = [];
    return reply(route, { status: 'success' });
  });

  await page.goto('/routes');
  await expect(page.getByText('No routes yet')).toBeVisible();
  await page.getByRole('button', { name: /^Claude Code/ }).click();
  await expect(page.getByLabel('Name', { exact: true })).toHaveValue('claude-*');
  const create = page.getByRole('button', { name: 'Create route' });
  await expect(create).toBeDisabled();
  await page.getByRole('button', { name: 'small', exact: true }).click();
  await page.getByRole('button', { name: 'big', exact: true }).click();
  await page.getByLabel('Name of another model').fill('later');
  await page.getByLabel('Name of another model').press('Enter');
  await page.getByRole('button', { name: 'Move later up' }).click();
  await page.getByRole('button', { name: 'Move later up' }).click();
  await page.getByRole('button', { name: 'Remove big' }).click();
  await create.click();
  const card = page.getByTestId('route-claude-*');
  await expect(card.getByText('Now answered by small')).toBeVisible();
  await expect(card.getByText('Not loaded')).toBeVisible();
  expect(sent).toEqual({ name: 'claude-*', models: ['later', 'small'], mode: 'order' });

  await page.getByRole('button', { name: 'Edit claude-*' }).click();
  await page.getByLabel('Name', { exact: true }).fill('a*b');
  await expect(page.getByText('A * can only be at the end')).toBeVisible();
  await page.getByLabel('Name', { exact: true }).fill('fast');
  await page.getByRole('radio', { name: /^Overflow/ }).check();
  await page.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(page.getByTestId('route-fast').getByText(/goes to the next one when full/)).toBeVisible();
  expect(sent).toEqual({ name: 'fast', models: ['later', 'small'], mode: 'overflow', previous_name: 'claude-*' });

  for (const [mode, small, later] of [['Cheapest', 'No cost', 'About $0.0123 per chat'], ['Fastest', 'About 2.3 s per reply', 'Not measured yet']]) {
    await page.getByRole('button', { name: 'Edit fast' }).click();
    await page.getByRole('radio', { name: new RegExp(`^${mode}`) }).check();
    await page.getByRole('button', { name: 'Save', exact: true }).click();
    await expect(page.getByTestId('route-fast').getByText(small)).toBeVisible();
    await expect(page.getByTestId('route-fast').getByText(later)).toBeVisible();
    expect(sent.mode).toBe(mode.toLowerCase());
    if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/route-${mode}.png` });
  }

  // By percent: two shares follow each other, three have to fit
  await page.getByRole('button', { name: 'Edit fast' }).click();
  await page.getByRole('radio', { name: /^By percent/ }).check();
  await expect(page.getByText('A model with 0% answers only if the others cannot.')).toBeInViewport();
  const [later, small] = ['later', 'small'].map((name) => page.getByLabel(`Percent for ${name}`));
  await expect(later).toHaveValue('50');
  await small.fill('90');
  await expect(later).toHaveValue('10');
  await page.getByRole('button', { name: 'big', exact: true }).click();
  await expect(page.getByLabel('Percent for big')).toHaveValue('0');
  await small.fill('80');
  const saveButton = page.getByRole('button', { name: 'Save', exact: true });
  await expect(page.getByText('The shares add up to 90%. They must be 100% together.')).toBeVisible();
  await expect(saveButton).toBeDisabled();
  await small.fill('');
  await expect(page.getByText('Each share must be a whole number from 0 to 100.')).toBeVisible();
  await small.fill('90');
  if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/route-percent-form.png` });
  await saveButton.click();
  await expect(page.getByTestId('route-fast').getByText('New conversations are split by percent')).toBeVisible();
  await expect(page.getByTestId('route-fast').getByText('90%')).toBeVisible();
  await expect(page.getByTestId('route-fast').getByText('Only if the others cannot answer')).toBeVisible();
  expect(sent).toEqual({ name: 'fast', models: ['later', 'small', 'big'], mode: 'split', shares: [10, 90, 0], previous_name: 'fast' });
  if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/route-percent.png` });
  await page.getByRole('button', { name: 'Edit fast' }).click();
  await expect(small).toHaveValue('90');
  await page.getByRole('button', { name: 'Cancel' }).click();

  await page.getByRole('button', { name: 'Delete fast' }).click();
  await page.getByRole('button', { name: 'Delete route' }).click();
  await expect(page.getByText('No routes yet')).toBeVisible();
  expect(deleted).toMatch(/\/routes\/fast$/);

  await page.getByRole('button', { name: /^Share big-model/ }).click();
  await expect(page.getByRole('radio', { name: /^Share/ })).toBeChecked();
  await create.click();
  await expect(page.getByTestId('route-big-model')).toBeVisible();
  expect(sent).toEqual({ name: 'big-model', models: ['one/org/big-model', 'two/org/big-model'], mode: 'share' });
});

test('usage page filters by key and downloads a CSV file', async ({ page }) => {
  const row = (date: string, key: string, model: string, input: number, output: number) => ({
    date, key_id: key, key_name: key === 'admin' ? 'Admin' : 'Chatbot', model, requests: 2,
    input_tokens: input, cached_tokens: input / 2, output_tokens: output, total_tokens: input + output, latency_ms: 5, cost: input / 1000,
    team_id: key === 'admin' ? null : 'team_1', team_name: key === 'admin' ? null : 'Support',
  });
  let csvUrl = '';
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/usage?**', (route) => {
    if (route.request().url().includes('format=csv')) {
      csvUrl = route.request().url();
      return route.fulfill({ contentType: 'text/csv', body: 'date\n' });
    }
    return route.fulfill({ json: {
      from: '2026-01-01', to: '2026-01-30', server_date: '2026-01-30',
      rows: [row('2026-01-29', 'admin', 'large', 1000, 500), row('2026-01-30', 'key_1', 'small', 200, 34)],
    } });
  });

  await page.goto('/usage');
  const total = page.getByText('Total tokens').locator('..');
  await expect(total).toContainText('1,734');
  await expect(page.getByText('$1.20 for cloud models')).toBeVisible();
  await expect(page.locator('.usage-chart svg path[d^="M"]').first()).toBeVisible();
  await page.getByLabel('API key').selectOption({ label: 'Chatbot' });
  await expect(total).toContainText('234');
  await expect(page.getByText('large')).toHaveCount(0);
  await page.getByLabel('API key').selectOption({ label: 'All keys' });
  await expect(total).toContainText('1,734');
  await page.getByLabel('Team', { exact: true }).selectOption({ label: 'Support' });
  await expect(total).toContainText('234');
  await page.getByLabel('API key').selectOption({ label: 'Chatbot' });
  await page.getByRole('button', { name: 'Show table' }).click();
  await expect(page.getByRole('columnheader', { name: 'Day' })).toBeVisible();

  const download = page.waitForEvent('download');
  await page.getByRole('button', { name: 'Download CSV' }).click();
  expect((await download).suggestedFilename()).toBe('snapllm-usage-2026-01-01-to-2026-01-30.csv');
  expect(csvUrl).toContain('key_id=key_1');
  expect(csvUrl).toContain('team_id=team_1');
});

test('servers page connects, edits and deletes a server', async ({ page }) => {
  const reply = (route: Route, body: unknown, status = 200) =>
    route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(body) });
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
  let servers: Array<Record<string, unknown>> = [];
  let sent: Record<string, unknown> = {};
  await page.route('**/api/v1/servers', (route) => {
    if (route.request().method() === 'GET') return reply(route, { status: 'success', servers, https_supported: false });
    sent = route.request().postDataJSON();
    const online = sent.enabled && sent.url === 'http://localhost:8000';
    servers = [{
      name: sent.name, url: sent.url, enabled: sent.enabled, has_api_key: sent.api_key !== '',
      state: !sent.enabled ? 'off' : online ? 'online' : 'offline', latency_ms: 3,
      error: online ? null : 'No connection. Is it running, and is the address right?',
      models: online ? ['org/big-model'] : [],
      parallel: sent.parallel, active_chats: 2, paused_seconds: online ? 12 : 0, pause_reason: 'is busy',
    }];
    return reply(route, { status: 'success', server: servers[0] });
  });
  await page.route('**/api/v1/servers/*', (route) => {
    servers = [];
    return reply(route, { status: 'success' });
  });

  await page.goto('/servers');
  await expect(page.getByText('No servers yet')).toBeVisible();
  await page.getByRole('button', { name: /^vLLM/ }).click();
  const address = page.getByLabel('Address');
  await expect(address).toHaveValue('http://localhost:8000');
  await expect(page.getByText('Its models are called vllm/model-name')).toBeVisible();
  await address.fill('https://example.com');
  await expect(page.getByText('This build of SnapLLM cannot use https:// addresses')).toBeVisible();
  await expect(page.getByRole('button', { name: 'Connect', exact: true })).toBeDisabled();
  await address.fill('http://localhost:8000');
  await page.getByLabel('API key').fill('secret');
  await page.getByLabel('Chats at the same time').fill('0');
  await expect(page.getByText('Use a whole number from 1 to 1000')).toBeVisible();
  await page.getByLabel('Chats at the same time').fill('32');
  await page.getByRole('button', { name: 'Connect', exact: true }).click();
  const card = page.getByTestId('server-vllm');
  await expect(card.getByText('Online', { exact: true })).toBeVisible();
  await expect(card.getByText('org/big-model')).toBeVisible();
  await expect(card.getByText(/2 of 32 chats/)).toBeVisible();
  await expect(card.getByText(/use other servers for 12 s, because it is busy/)).toBeVisible();
  expect(sent).toEqual({ name: 'vllm', url: 'http://localhost:8000', enabled: true, parallel: 32, api_key: 'secret' });

  await page.getByRole('button', { name: 'Edit vllm' }).click();
  await expect(page.getByPlaceholder('Leave empty to keep the saved key')).toHaveValue('');
  await page.getByLabel('Name', { exact: true }).fill('gpu box');
  await expect(page.getByText('Use only letters, digits, dots, dashes and underscores')).toBeVisible();
  await page.getByLabel('Name', { exact: true }).fill('gpu');
  await address.fill('http://localhost:9');
  await page.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(page.getByTestId('server-gpu').getByText(/No connection/)).toBeVisible();
  expect(sent).toEqual({ name: 'gpu', url: 'http://localhost:9', enabled: true, parallel: 32, previous_name: 'vllm' });

  await page.getByRole('button', { name: 'Delete gpu' }).click();
  await page.getByRole('button', { name: 'Delete server' }).click();
  await expect(page.getByText('No servers yet')).toBeVisible();
});

test('settings show whether connections are encrypted', async ({ page }) => {
  let config: Record<string, unknown> = { host: '127.0.0.1', https: null };
  await page.route('**/api/v1/config', (route) => route.fulfill({ json: { status: 'success', port: 6930, ...config } }));
  await page.goto('/settings');
  await expect(page.getByText(/Encryption \(HTTPS\): off.*only this computer can connect/)).toBeVisible();

  config = { host: '0.0.0.0', https: null };
  await page.reload();
  await expect(page.getByText(/Encryption \(HTTPS\): off.*reverse proxy with HTTPS/)).toBeVisible();

  const ends = Math.floor(Date.now() / 1000) + 40 * 86400;
  config = { host: '0.0.0.0', https: { ends_at: ends, names: ['ai.example.com'], problem: 'The private key /tls/key.pem does not belong to the certificate' } };
  await page.reload();
  await expect(page.getByText(/Encryption \(HTTPS\): on.*for ai\.example\.com is valid until/)).toBeVisible();
  await expect(page.getByText('The private key /tls/key.pem does not belong to the certificate')).toBeVisible();
  if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/https.png`, fullPage: true });

  config = { host: '0.0.0.0', https: { ends_at: ends - 50 * 86400, names: [], problem: null } };
  await page.reload();
  await expect(page.getByText('The certificate has expired')).toBeVisible();
});

test('every page tells if the server cannot save anything', async ({ page }) => {
  let folders = [{ what: 'settings', path: '/app/.config/snapllm', user: 999 }, { what: 'data', path: '/workspace', user: 999 }];
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/config', (route) => route.fulfill({ json: { status: 'success', port: 6930, cannot_write: folders } }));
  for (const path of ['/', '/settings']) {
    await page.goto(path);
    await expect(page.getByText('SnapLLM cannot save everything')).toBeVisible();
    await expect(page.getByText('Keys and settings are lost when SnapLLM stops. SnapLLM cannot write to /app/.config/snapllm.')).toBeVisible();
    await expect(page.getByText('Allow user 999 to write there, then restart SnapLLM.')).toBeVisible();
    if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/folders${path === '/' ? '' : '-settings'}.png` });
  }
  folders = [];
  await page.reload();
  await expect(page.getByRole('heading', { name: 'Server Settings' }).first()).toBeVisible();
  await expect(page.getByText('SnapLLM cannot save everything')).toHaveCount(0);
});

test('settings create and restore a backup', async ({ page }) => {
  const reply = (route: Route, body: unknown, status = 200) =>
    route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(body) });
  let instance = 'one';
  let restored: Record<string, unknown> = {};
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
  await page.route('**/api/v1/config', (route) => reply(route, {
    status: 'success', instance_id: instance, port: 6930, restart_supported: true,
  }));
  await page.route('**/api/v1/server/restart', (route) => {
    instance = 'two';
    return reply(route, { status: 'restarting', instance_id: 'one', port: 6930 }, 202);
  });
  await page.route('**/api/v1/backup', (route) => reply(route, { format: 'snapllm-backup', data: 'abc' }));
  await page.route('**/api/v1/backup/check', (route) => (
    route.request().postDataJSON().passphrase === 'several random words'
      ? reply(route, {
        created_at: 1767225600, snapllm_version: '1.19.0',
        parts: [{ name: 'settings', count: null }, { name: 'keys', count: 1 }, { name: 'usage', count: 5 }],
      })
      : reply(route, { error: { message: 'The passphrase is wrong, or the backup is damaged' } }, 400)));
  await page.route('**/api/v1/backup/restore', (route) => {
    restored = route.request().postDataJSON();
    return reply(route, { status: 'success', restart_required: true });
  });

  await page.goto('/settings');
  await page.getByRole('button', { name: 'Create backup' }).click();
  const download = page.getByRole('button', { name: 'Download backup' });
  await page.getByLabel('Passphrase').fill('short');
  await expect(page.getByText('Use at least 12 characters')).toBeVisible();
  await page.getByLabel('Passphrase').fill('several random words');
  await expect(download).toBeDisabled();
  await page.getByLabel('Repeat it').fill('several random words');
  const [file] = await Promise.all([page.waitForEvent('download'), download.click()]);
  expect(file.suggestedFilename()).toMatch(/^snapllm-.*\.snapbackup$/);
  await expect(page.getByText(/Backup created/)).toBeVisible();

  await page.getByRole('button', { name: 'Restore backup' }).click();
  await page.getByLabel('Backup file').setInputFiles(await file.path());
  await page.getByLabel('Passphrase').fill('wrong');
  await page.getByRole('button', { name: 'Open backup' }).click();
  await expect(page.getByText('The passphrase is wrong, or the backup is damaged')).toBeVisible();
  await page.getByLabel('Passphrase').fill('several random words');
  await page.getByRole('button', { name: 'Open backup' }).click();
  await expect(page.getByText('API keys (1 key)')).toBeVisible();
  await page.getByLabel(/^Usage/).uncheck();
  await page.getByRole('button', { name: 'Restore and restart' }).click();
  await expect(page.getByText(/Server restarted/)).toBeVisible();
  expect(restored).toEqual({
    backup: '{"format":"snapllm-backup","data":"abc"}', passphrase: 'several random words', parts: ['settings', 'keys'],
  });
});

test('servers page connects a cloud provider with prices and a budget', async ({ page }) => {
  const reply = (route: Route, body: unknown) =>
    route.fulfill({ contentType: 'application/json', body: JSON.stringify(body) });
  let servers: Array<Record<string, unknown>> = [];
  let sent: Record<string, unknown> = {};
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
  await page.route('**/api/v1/config', (route) => reply(route, { status: 'success', cloud_providers: false }));
  await page.route('**/api/v1/servers', (route) => {
    if (route.request().method() === 'GET') return reply(route, { status: 'success', servers, https_supported: true });
    sent = route.request().postDataJSON();
    const chosen = sent.cloud_models as Array<{ name: string }>;
    servers = [{
      ...sent, has_api_key: true, state: 'online', error: null, latency_ms: 80, active_chats: 0,
      models: chosen.map((model) => model.name), paused_seconds: 0, pause_reason: null, spent_this_month: 1.25,
      offered_models: [
        { name: 'org/big', input_price: 3, cached_price: 0.3, output_price: 15 },
        { name: 'org/unknown', input_price: 0, cached_price: 0, output_price: 0 },
      ],
    }];
    return reply(route, { status: 'success', server: servers[0] });
  });

  await page.goto('/servers');
  await expect(page.getByText(/They are switched off/)).toBeVisible();
  await page.getByRole('button', { name: 'OpenRouter' }).click();
  await expect(page.getByLabel('Address')).toHaveValue('https://openrouter.ai/api');
  await page.getByLabel('API key').fill('secret');
  await page.getByLabel(/Budget per month/).fill('20');
  await page.getByRole('button', { name: 'Connect', exact: true }).click();

  const name = page.getByLabel('Name of a model');  // The form stays open to choose models
  await name.fill('org/big');
  await name.press('Enter');
  await expect(page.getByTestId('model-org/big').getByLabel('Output')).toHaveValue('15');
  await name.fill('org/unknown');
  await page.getByRole('button', { name: 'Add', exact: true }).click();
  const save = page.getByRole('button', { name: 'Save', exact: true });
  await expect(save).toBeDisabled();  // Without prices, costs and budgets would be wrong
  const unknown = page.getByTestId('model-org/unknown');
  await unknown.getByLabel('Input', { exact: true }).fill('0.5');
  await unknown.getByLabel('Output').fill('2');
  await save.click();
  const card = page.getByTestId('server-openrouter');
  await expect(card.getByText('$1.25 this month of $20')).toBeVisible();
  await expect(card.getByText('org/unknown')).toBeVisible();
  expect(sent).toEqual({
    name: 'openrouter', url: 'https://openrouter.ai/api', enabled: true, parallel: 8, previous_name: 'openrouter',
    cloud: true, monthly_budget: 20, cloud_models: [
      { name: 'org/big', input_price: 3, cached_price: 0.3, output_price: 15 },
      { name: 'org/unknown', input_price: 0.5, cached_price: 0.5, output_price: 2 },
    ],
  });
});

test('a viewer sees monitoring pages but nothing to change', async ({ page }) => {
  const reply = (route: Route, body: unknown, status = 200) =>
    route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(body) });
  let role = 'viewer';
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
  await page.route('**/api/v1/me', (route) => reply(route, { id: 'key_1', name: 'Wall screen', role }));
  await page.route('**/api/v1/routes', (route) => reply(route, {
    routes: [{ name: 'fast', mode: 'order', active_model: 'demo', models: [{ name: 'demo', loaded: true }] }],
  }));
  await page.route('**/api/v1/servers', (route) => reply(route, { servers: [], https_supported: true }));
  await page.route('**/api/v1/audit?*', (route) => reply(route, { entries: [
    { time: '2026-01-30T10:00:00Z', action: 'key.create', target: 'Bo, role admin', actor: 'admin', actor_name: 'Admin', address: '127.0.0.1', request_id: 'r2', status: 201 },
    { time: '2026-01-30T09:00:00Z', action: 'access.wrong_key', target: '/v1/models', actor: '', actor_name: '', address: '10.0.0.9', request_id: 'r1', status: 401 },
  ] }));

  await page.goto('/audit');
  const menu = page.getByRole('navigation').first();
  await expect(page.getByRole('row', { name: /Admin Created an API key Bo, role admin Done/ })).toBeVisible();
  await expect(page.getByRole('row', { name: /Unknown Used a wrong API key .* Refused/ })).toBeVisible();
  await page.route('**/api/v1/audit/check', (route) => reply(route, { intact: false, logs: [
    { log: 'changes', good: 40, earlier: 3, protected_since: '2026-01-01T10:00:00Z', last_number: 42, last_time: '2026-01-30T10:00:00Z', problem_count: 1,
      problems: [{ kind: 'missing', entries: 2, after: '2026-01-30T08:00:00Z' }] },
    { log: 'tools', good: 0, earlier: 0, protected_since: null, last_number: 0, last_time: null, problems: [], problem_count: 0 },
  ] }));
  await page.getByRole('button', { name: 'Check for tampering' }).click();
  await expect(page.getByText('The log is not as SnapLLM wrote it')).toBeVisible();
  await expect(page.getByText(/2 entries missing, after/)).toBeVisible();
  const search = page.waitForRequest((request) => /audit\?.*text=Bo.*action=key.*from=\d{4}-\d\d-\d\dT\d\d(:|%3A)\d\d(:|%3A)00Z/.test(request.url()));
  await page.getByLabel('About').selectOption('key');
  await page.getByLabel('Period').selectOption('7');
  await page.getByLabel('Search', { exact: true }).fill('Bo');
  await search;
  const exported = page.waitForRequest((request) => /audit\?format=csv.*text=Bo/.test(request.url()));
  const file = page.waitForEvent('download');
  await page.getByRole('button', { name: 'Download CSV' }).click();
  await exported;
  expect((await file).suggestedFilename()).toMatch(/^snapllm-audit-.*\.csv$/);
  await expect(menu.getByRole('link', { name: 'Usage' })).toBeVisible();
  await expect(menu.getByRole('link', { name: 'API Keys' })).toHaveCount(0);
  await expect(menu.getByRole('link', { name: 'Chat', exact: true })).toHaveCount(0);

  await menu.getByRole('link', { name: 'Routes' }).click();
  await expect(page.getByText('Now answered by')).toBeVisible();
  await expect(page.getByRole('button', { name: 'Edit fast' })).toHaveCount(0);
  await expect(page.getByRole('button', { name: 'New route' })).toBeDisabled();

  await page.goto('/keys');
  await expect(page.getByText('You are connected as Wall screen with the role Viewer')).toBeVisible();
  role = 'admin';
  await page.getByLabel('Another API key').fill('x'.repeat(40));
  await page.getByRole('button', { name: 'Connect' }).click();
  await expect(page.getByRole('heading', { name: 'API Keys', level: 1 }).last()).toBeVisible();
  await expect(menu.getByRole('link', { name: 'Chat', exact: false }).first()).toBeVisible();
});

test('a key gets a role, and limits only if they matter', async ({ page }) => {
  let sent: Record<string, unknown> = {};
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/keys', (route) => {
    if (route.request().method() === 'GET') return route.fulfill({ json: { keys: [], key_required: true, server_date: '2026-01-30' } });
    sent = route.request().postDataJSON();
    return route.fulfill({ status: 201, json: { api_key: 'snapllm_x', key: {} } });
  });
  await page.goto('/keys');
  await page.getByRole('button', { name: 'New key' }).click();
  await page.getByLabel('Name', { exact: true }).fill('Prometheus');
  await page.getByLabel('Tokens per day').fill('5');
  const title = page.getByRole('heading', { name: 'New API key' });
  await title.scrollIntoViewIfNeeded();
  await expect(title).toBeInViewport({ ratio: 1 });  // Also in a dialog that is taller than the window
  await page.getByRole('radio', { name: /^Viewer/ }).check();
  await expect(page.getByLabel('Tokens per day')).toHaveCount(0);
  await expect(page.getByRole('switch', { name: 'Allow cloud providers' })).toHaveCount(0);
  await page.getByRole('button', { name: 'Create key' }).click();
  await expect(page.getByLabel('API key', { exact: true })).toBeVisible();
  expect(sent).toMatchObject({ name: 'Prometheus', role: 'viewer', tokens_per_day: 0, allow_cloud: false, allowed_models: [] });
});

test('people sign in with their account, and see why it did not work', async ({ page }) => {
  let signedIn = false;
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/auth/methods', (route) => route.fulfill({ json: { single_sign_on: { name: 'Google' } } }));
  await page.route('**/api/v1/me', (route) => (signedIn
    ? route.fulfill({ json: { id: 'person_1', name: 'ana@example.com', role: 'user', signed_in: true } })
    : route.fulfill({ status: 401, json: { error: { message: 'Authentication required' } } })));
  await page.route('**/api/v1/auth/login', (route) => {
    signedIn = true;
    return route.fulfill({ status: 302, headers: { Location: '/chat' } });
  });
  await page.route('**/api/v1/auth/logout', (route) => { signedIn = false; return route.fulfill({ json: {} }); });

  await page.goto('/?sign_in=not_allowed');
  await expect(page.getByText('Your account may not use SnapLLM')).toBeVisible();
  await expect(page).toHaveURL(/\/$/);
  await expect(page.getByRole('link', { name: 'Models' })).toHaveCount(0);
  await page.getByText('Use an API key instead').click();
  await expect(page.getByLabel('API key', { exact: true })).toBeVisible();

  await page.getByRole('button', { name: 'Sign in with Google' }).click();
  await expect(page).toHaveURL(/\/chat$/);
  await page.evaluate(() => localStorage.setItem('snapllm_conversations', '[{"id":"1","title":"Secret","messages":[]}]'));
  let question = '';
  page.once('dialog', (dialog) => { question = dialog.message(); return dialog.accept(); });
  await page.getByRole('button', { name: 'Sign out ana@example.com' }).click();
  await expect(page.getByRole('button', { name: 'Sign in with Google' })).toBeVisible();
  expect(question).toContain('are deleted');
  expect(await page.evaluate(() => localStorage.getItem('snapllm_conversations'))).toBeNull();
});

test('single sign-on is set up, and a person is blocked', async ({ page }) => {
  const settings = {
    enabled: false, name: '', issuer: '', client_id: '', has_client_secret: false, public_url: '', scopes: 'openid email profile',
    groups_claim: 'groups', allowed: [] as string[], rules: [], role: 'user', session_hours: 8, allowed_models: [],
    requests_per_minute: 0, tokens_per_day: 0, tokens_per_month: 0, allow_cloud: false, cost_per_month: 0, team: null,
  };
  let sent: Record<string, unknown> = {};
  let blocked = false;
  const scim = { enabled: false, url: 'https://ai.example.com/scim/v2', accounts: 0, last_request: null };
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/sign-on', (route) => {
    if (route.request().method() === 'POST') {
      sent = route.request().postDataJSON();
      Object.assign(settings, sent, { has_client_secret: true });
      return route.fulfill({ json: { problem: 'No connection to accounts.google.com' } });
    }
    return route.fulfill({ json: { settings, configured: settings.issuer !== '', https_supported: true, key_required: true, scim } });
  });
  await page.route('**/api/v1/sign-on/scim', (route) => {
    scim.enabled = route.request().method() === 'POST';
    return route.fulfill({ json: { token: 'scim_secret', url: scim.url } });
  });
  await page.route('**/api/v1/people', (route) => route.fulfill({ json: { people: [{
    id: 'person_1', name: 'Ana', email: 'ana@example.com', role: 'user', last_sign_in: 1770000000, blocked, deactivated: true, reported: false, team: 'Support', tokens_this_month: 1200, cost_this_month: 0,
  }] } }));
  await page.route('**/api/v1/people/person_1', (route) => { blocked = route.request().postDataJSON().blocked; return route.fulfill({ json: {} }); });

  await page.route('**/api/v1/teams', (route) => route.fulfill({ json: { teams: [{ id: 'team_1', name: 'Support' }, { id: 'team_2', name: 'Bosses' }] } }));
  await page.goto('/sign-on');
  await expect(page.getByRole('button', { name: 'Save' })).toBeDisabled();
  await page.getByLabel('Provider', { exact: true }).selectOption('Google');
  await expect(page.getByLabel('Provider address')).toHaveValue('https://accounts.google.com');
  await page.getByLabel('Address of SnapLLM').fill('https://ai.example.com');
  await expect(page.getByText('https://ai.example.com/api/v1/auth/callback')).toBeVisible();
  await page.getByLabel('Client ID').fill('id');
  await page.getByLabel('Client secret').fill('secret');
  await page.getByLabel('Email domains or addresses').fill('example.com\nben@example.org');
  await page.getByRole('button', { name: 'Add role' }).click();
  await expect(page.getByRole('button', { name: 'Save' })).toBeDisabled();
  await page.getByLabel('Group or email address 1').fill('boss@example.com');
  await page.getByLabel('Role 1', { exact: true }).selectOption('admin');
  await page.getByLabel('Team 1', { exact: true }).selectOption('Bosses');
  await page.getByLabel('Their team').selectOption('Support');
  await page.getByLabel('Tokens per day').fill('5000');
  await page.getByLabel('Personal API keys').selectOption('Allowed, until 90 days after the last sign-in');
  await page.getByRole('button', { name: 'Save' }).click();
  await expect(page.getByText('No connection to accounts.google.com')).toBeVisible();
  expect(sent).toMatchObject({
    enabled: true, name: 'Google', client_secret: 'secret', allowed: ['example.com', 'ben@example.org'], role: 'user',
    team: 'team_1',
    rules: [{ match: 'boss@example.com', role: 'admin', team: 'team_2' }], tokens_per_day: 5000, session_hours: 8,
    personal_key_days: 90,
  });
  await expect(page.getByLabel('Client secret')).toHaveValue('');
  await expect(page.getByLabel('Client secret')).toHaveAttribute('placeholder', /Saved/);

  // The provider reports who has left
  await expect(page.getByText('Deactivated by the provider')).toBeVisible();
  await page.getByRole('button', { name: 'Turn on', exact: true }).click();
  await expect(page.getByLabel('Token', { exact: true })).toHaveValue('scim_secret');
  await page.keyboard.press('Escape');
  await page.getByRole('button', { name: 'I have copied the token' }).click();
  await expect(page.getByText('Waiting for the provider')).toBeVisible();
  await expect(page.getByText('No account reported')).toBeVisible();
  if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/scim.png`, fullPage: true });
  await page.getByRole('button', { name: 'New token' }).click();
  await expect(page.getByText(/present token stops working at once/)).toBeVisible();
  await page.getByRole('button', { name: 'Cancel' }).click();
  await page.getByRole('button', { name: 'Turn off', exact: true }).click();
  await page.getByRole('dialog').getByRole('button', { name: 'Turn off' }).click();
  await expect(page.getByRole('button', { name: 'Turn on', exact: true })).toBeVisible();

  await page.getByRole('button', { name: 'Block ana@example.com' }).click();
  await expect(page.getByRole('button', { name: 'Unblock ana@example.com' })).toBeVisible();
});

test('a new user gets from an empty folder to the first chat', async ({ page }) => {
  const GB = 1024 ** 3;
  let files: object[] = [];
  let loaded = false;
  let request: unknown;
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/config', (route) => route.fulfill({ json: { status: 'success', default_models_path: '/home/me/Models' } }));
  await page.route('**/api/v1/model-downloads/suggestions', (route) => route.fulfill({ json: SUGGESTIONS }));
  await page.route('**/api/v1/model-downloads', (route) => route.fulfill({
    json: { status: 'success', available: false, problem: 'Downloads are turned off on this server', folder: '/home/me/Models', free_bytes: 50 * GB, downloads: [] },
  }));
  await page.route(/\/api\/v1\/models\/(\?.*)?$/, (route) => route.fulfill({
    json: loaded
      ? { status: 'success', count: 1, current_model: 'tiny', models: [{ id: 'tiny', name: 'tiny', status: 'loaded', type: 'llm', active: true }] }
      : { status: 'success', count: 0, current_model: null, models: [] },
  }));
  await page.route('**/api/v1/models/scan', (route) => route.fulfill({ json: { models: files, total_memory_bytes: 16 * GB } }));
  await page.route('**/api/v1/models/load', async (route) => {
    if (request === undefined) {
      request = route.request().postDataJSON();
      await route.fulfill({ status: 500, json: { error: { message: 'The file is damaged' } } });
      return;
    }
    loaded = true;
    await route.fulfill({ json: { status: 'success', message: 'Model loaded: tiny' } });
  });

  await page.goto('/chat');
  await expect(page.getByRole('heading', { name: 'Get your first model' })).toBeVisible();
  await page.goto('/');
  await expect(page.getByText('/home/me/Models')).toBeVisible();
  await expect(page.getByText('Best for this computer')).toBeVisible();
  await expect(page.getByRole('link', { name: 'Download Qwen3 8B' })).toHaveAttribute('href', /^https:\/\/huggingface\.co\/Qwen\//);

  const file = (filename: string, size_bytes: number) => ({ path: `/home/me/Models/${filename}`, filename, name: filename, size_bytes });
  files = [file('Tiny.gguf', GB), file('huge.gguf', 40 * GB), file('mmproj-x.gguf', GB)];
  await page.getByRole('button', { name: 'Check again' }).click();
  await expect(page.getByRole('heading', { name: 'Choose a model to chat with' })).toBeVisible();
  await expect(page.getByText('Probably too large for this computer, which has 16 GB of memory')).toHaveCount(1);
  await expect(page.getByText('mmproj-x.gguf')).toHaveCount(0);

  const load = page.getByRole('listitem').filter({ hasText: 'Tiny.gguf' }).getByRole('button', { name: 'Load and chat' });
  await load.click();
  await expect(page.getByRole('alert')).toContainText('The file is damaged');
  expect(request).toMatchObject({ model_id: 'tiny', file_path: '/home/me/Models/Tiny.gguf' });
  await load.click();
  await expect(page).toHaveURL(/\/chat$/);
  await expect(page.getByRole('heading', { name: 'Start a Conversation' })).toBeVisible();
});

test('a model is downloaded with one click, or found by its name', async ({ page }) => {
  const GB = 1024 ** 3;
  type Download = { id: string; repository: string; file: string; path: string; state: string; size_bytes: number; received_bytes: number; bytes_per_second: number; problem: string | null };
  let downloads: Download[] = [];
  let files: object[] = [];
  const started: unknown[] = [];
  const searches: (string | null)[] = [];
  const tokens: string[] = [];
  let account: { name: string | null; can_write: boolean } | null = null;
  let role = 'operator';
  await page.route('**/api/v1/me', (route) => route.fulfill({ json: { status: 'success', id: 'one', name: 'Ana', role } }));
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/config', (route) => route.fulfill({ json: { status: 'success', default_models_path: '/home/me/Models' } }));
  await page.route(/\/api\/v1\/models\/(\?.*)?$/, (route) => route.fulfill({ json: { status: 'success', count: 0, current_model: null, models: [] } }));
  await page.route('**/api/v1/models/scan', (route) => route.fulfill({ json: { models: files, total_memory_bytes: 16 * GB } }));
  await page.route(/\/api\/v1\/model-downloads/, (route) => {
    const url = new URL(route.request().url());
    if (url.pathname.endsWith('/token')) {
      if (route.request().method() === 'POST') {
        const { token } = route.request().postDataJSON() as { token: string };
        tokens.push(token);
        if (token === 'hf_wrong') return route.fulfill({ status: 400, json: { error: { message: 'Hugging Face does not know this token.', type: 'invalid_request_error' } } });
        account = { name: 'ana', can_write: token.includes('write') };
      } else account = null;
      return route.fulfill({ json: { status: 'success', account } });
    }
    if (route.request().method() === 'DELETE') {
      downloads = downloads.filter(({ id }) => !url.pathname.endsWith(id));
      return route.fulfill({ json: { status: 'success' } });
    }
    if (route.request().method() === 'POST') {
      const body = route.request().postDataJSON() as { repository: string; file: string };
      started.push(body);
      const one = { id: `download_${started.length}`, ...body, path: `/home/me/Models/${body.file}`, state: 'downloading', size_bytes: 5e9, received_bytes: 1e9, bytes_per_second: 2e7, problem: null };
      downloads = [...downloads, one];
      return route.fulfill({ status: 202, json: { status: 'success', download: one } });
    }
    if (url.pathname.endsWith('/suggestions')) return route.fulfill({ json: SUGGESTIONS });
    if (url.pathname.endsWith('/search')) {
      searches.push(url.searchParams.get('query'));
      return route.fulfill({ json: { status: 'success', models: [{ repository: 'org/Looker-GGUF', license: 'mit', downloads: 1234567 }, { repository: 'org/Locked-GGUF', license: null, downloads: 3 }, { repository: 'org/Future-GGUF', license: null, downloads: 2 }] } });
    }
    if (url.pathname.endsWith('/files')) {
      const repository = url.searchParams.get('repository');
      return route.fulfill({ json: { status: 'success', repository, license: 'mit', needs_consent: repository === 'org/Locked-GGUF', supported: repository !== 'org/Future-GGUF', files: [
        { file: 'Looker-Q4_K_M.gguf', size_bytes: 3e9, parts: 1, projector: false, suggested: true, fit: { runs_on: 'gpu', tight: false, speed: 'fast', tokens_per_second: 30 } }, { file: 'big/Looker-F16-00001-of-00002.gguf', size_bytes: 2e10, parts: 2, projector: false, suggested: false, fit: TOO_LARGE },
        { file: 'Looker-huge.gguf', size_bytes: 9e11, parts: 1, projector: false, suggested: false, fit: TOO_LARGE }, { file: 'mmproj-Looker.gguf', size_bytes: 6e8, parts: 1, projector: true, suggested: false, fit: null }] } });
    }
    return route.fulfill({ json: { status: 'success', available: true, problem: null, folder: '/home/me/Models', free_bytes: 50 * GB, account, downloads } });
  });
  const shot = async (name: string) => { if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/${name}.png`, fullPage: true }); };

  // The first model, on the Dashboard
  await page.goto('/');
  await expect(page.getByText('Move the file into this folder')).toHaveCount(0);
  await expect(page.getByText('Apple M6 with 16 GB of memory')).toBeVisible();
  const choices = page.getByRole('list', { name: 'Suggested models' }).getByRole('listitem');
  await expect(choices).toHaveCount(3);
  await expect(choices.nth(0)).toContainText('Good speed: about 15 words per second');
  await expect(choices.nth(1)).toContainText('Faster');
  await expect(choices.nth(2)).toContainText('Needs most of the memory');
  await shot('download-first');
  await page.getByRole('button', { name: 'Download Qwen3 8B' }).click();
  await expect.poll(() => started).toEqual([{ repository: 'Qwen/Qwen3-8B-GGUF', file: 'Qwen3-8B-Q4_K_M.gguf' }]);
  await expect(page.getByRole('progressbar', { name: 'Download of Qwen3-8B-Q4_K_M.gguf' })).toHaveAttribute('aria-valuenow', '20');
  await expect(page.getByText('1.0 GB of 5.0 GB, about 3 minutes left')).toBeVisible();
  await expect(page.getByRole('button', { name: 'Download Qwen3 8B' })).toHaveCount(0);
  await shot('download-progress');

  // It is there without "Check again"
  files = [{ path: '/home/me/Models/Qwen3-8B-Q4_K_M.gguf', filename: 'Qwen3-8B-Q4_K_M.gguf', name: 'Qwen3', size_bytes: 5e9 }];
  downloads = [{ ...downloads[0], state: 'done', received_bytes: 5e9 }];
  await expect(page.getByRole('button', { name: 'Load and chat' })).toBeVisible();

  // Any other model, on the Models page
  await page.goto('/models');
  await expect(page.getByText('5.0 GB, complete. It is in your models folder.')).toBeVisible();
  await page.getByRole('button', { name: 'Hide Qwen3-8B-Q4_K_M.gguf' }).click();
  await expect(page.getByRole('heading', { name: 'Downloads' })).toHaveCount(0);
  await page.getByRole('button', { name: 'Get a model' }).click();
  const dialog = page.getByRole('dialog');
  await expect(dialog.getByRole('button', { name: 'Download Qwen3 8B' })).toBeVisible();
  await shot('download-dialog');
  await dialog.getByLabel('Search').fill('looker & co');
  await dialog.getByLabel('Search').press('Enter');
  await expect(dialog.getByText('License: mit · 1,234,567 downloads')).toBeVisible();
  expect(searches).toEqual(['looker & co']);
  await dialog.getByRole('button', { name: /Locked/ }).click();
  await expect(dialog.getByText(/accept their conditions first/)).toBeVisible();
  await expect(dialog.getByText('An admin also has to save a Hugging Face token under Server Settings.')).toBeVisible();
  await expect(dialog.getByLabel('Hugging Face token')).toHaveCount(0);
  await expect(dialog.getByRole('button', { name: /^Download/ })).toHaveCount(0);

  // An admin saves a token there, once
  role = 'admin';
  await page.reload();
  await page.getByRole('button', { name: 'Get a model' }).click();
  await dialog.getByLabel('Search').fill('locked');
  await dialog.getByLabel('Search').press('Enter');
  await dialog.getByRole('button', { name: /Locked/ }).click();
  await expect(dialog.getByRole('button', { name: /^Download/ })).toHaveCount(0);
  await dialog.getByLabel('Hugging Face token').fill('hf_wrong');
  await dialog.getByRole('button', { name: 'Save' }).click();
  await expect(dialog.getByText('Hugging Face does not know this token.')).toBeVisible();
  await shot('download-token');
  await dialog.getByLabel('Hugging Face token').fill(' hf_right ');
  await dialog.getByRole('button', { name: 'Save' }).click();
  await expect(dialog.getByText('with the account ana, if you have not yet.')).toBeVisible();
  await expect(dialog.getByRole('button', { name: 'Download Looker-Q4_K_M.gguf' })).toBeEnabled();
  expect(tokens).toEqual(['hf_wrong', 'hf_right']);
  await shot('download-conditions');
  await dialog.getByRole('button', { name: 'Back' }).click();
  await dialog.getByRole('button', { name: /Future/ }).click();
  await expect(dialog.getByText(/cannot run this kind of model/)).toBeVisible();
  await expect(dialog.getByRole('button', { name: /^Download/ })).toHaveCount(0);
  await dialog.getByRole('button', { name: 'Back' }).click();
  await dialog.getByRole('button', { name: /Looker-GGUF/ }).click();
  await expect(dialog.getByText('20.0 GB in 2 files')).toBeVisible();
  await expect(dialog.getByText('3.0 GB · Fast: about 25 words per second')).toBeVisible();
  await expect(dialog.getByText('Best for this computer')).toHaveCount(1);
  await expect(dialog.getByText('Too large for this computer')).toHaveCount(1);
  await expect(dialog.getByRole('button', { name: 'Download Looker-huge.gguf' })).toBeDisabled();
  await shot('download-files');
  await dialog.getByRole('button', { name: 'Download Looker-Q4_K_M.gguf' }).click();
  await expect(dialog).toHaveCount(0);
  await expect.poll(() => started.slice(1)).toEqual([{ repository: 'org/Looker-GGUF', file: 'Looker-Q4_K_M.gguf' }, { repository: 'org/Looker-GGUF', file: 'mmproj-Looker.gguf' }]);

  downloads = downloads.map((one, i) => (i === 0 ? { ...one, state: 'failed', problem: 'The checksum of Looker-Q4_K_M.gguf is wrong, so it was deleted. Try again' } : { ...one, state: 'waiting' }));
  await expect(page.getByRole('alert')).toContainText('The checksum of Looker-Q4_K_M.gguf is wrong');
  await shot('download-list');
  await page.getByRole('button', { name: 'Try Looker-Q4_K_M.gguf again' }).click();
  await page.getByRole('button', { name: 'Cancel mmproj-Looker.gguf' }).click();
  await expect(page.getByText('mmproj-Looker.gguf')).toHaveCount(0);

  // A link from elsewhere opens the files, and downloads nothing by itself
  const before = started.length;
  await page.goto('/models?get=org/Looker-GGUF');
  await expect(dialog.getByRole('button', { name: 'Download Looker-Q4_K_M.gguf' })).toBeVisible();
  expect(started.length).toBe(before);
  await page.keyboard.press('Escape');
  await expect(page).toHaveURL(/\/models$/);
  await page.goto('/models?get=https://evil.example/a');
  await expect(dialog.getByLabel('Search')).toBeVisible();

  await page.goto('/settings');
  await expect(page.getByText('A token of the account ana is saved.')).toBeVisible();
  await page.getByRole('button', { name: 'Delete token' }).click();
  await page.getByLabel('Hugging Face token').fill('hf_write');
  await shot('token-settings');
  await page.getByRole('button', { name: 'Save', exact: true }).click();
  await expect(page.getByText(/This token can also change things/)).toBeVisible();
});

test('without a model, a user is told whom to ask', async ({ page }) => {
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/me', (route) => route.fulfill({ json: { name: 'App', role: 'user' } }));
  await page.route(/\/api\/v1\/models\/(\?.*)?$/, (route) => route.fulfill({ json: { status: 'success', models: [], count: 0, current_model: null } }));
  await page.goto('/chat');
  await expect(page.getByText('Ask an admin or operator of this server to load a model')).toBeVisible();
  await expect(page.getByText('Get your first model')).toHaveCount(0);

  await expect(page.getByText('No conversations yet')).toBeVisible();
  await page.setViewportSize({ width: 390, height: 844 });
  await page.reload();
  await expect(page.getByText('Ask an admin or operator of this server to load a model')).toBeInViewport({ ratio: 1 });
  await expect(page.getByText('No conversations yet')).toHaveCount(0);
});

test('saved answers are set up, and answering again asks for a new one', async ({ page }) => {
  const reply = (route: Route, body: unknown) =>
    route.fulfill({ contentType: 'application/json', body: JSON.stringify(body) });
  let runtime: Record<string, unknown> = { save_replies: false, saved_replies_minutes: 60, saved_replies_mb: 64 };
  let replies = 3;
  const chats: { messages: { role: string; content: string }[]; wish?: string }[] = [];
  await page.route('**/health', (route) => reply(route, { status: 'ok', version: '1.19.0' }));
  await page.route('**/api/v1/config', (route) => {
    if (route.request().method() === 'POST') runtime = { ...runtime, ...route.request().postDataJSON().runtime };
    return reply(route, { status: 'success', instance_id: 'one', port: 6930, updated_fields: [], ...runtime });
  });
  await page.route('**/api/v1/saved-replies', (route) => {
    if (route.request().method() === 'DELETE') replies = 0;
    return reply(route, { status: 'success', enabled: true, replies, bytes: 2_097_152, hits: 1200, misses: 800, saved_tokens: 45000, saved_cost: 0.0125 });
  });
  await page.route(/\/api\/v1\/models\/(\?.*)?$/, (route) => reply(route, {
    models: [{ id: 'small', name: 'small', type: 'llm', status: 'loaded', active: true, engine: 'vpid', device: 'gpu' }], status: 'success', count: 1, current_model: 'small',
  }));
  await page.route('**/v1/chat/completions', (route) => {
    const body = route.request().postDataJSON();
    chats.push({ messages: body.messages, wish: route.request().headers()['cache-control'] });
    if (chats.length === 4) return route.fulfill({ status: 503, json: { error: { message: 'Too busy' } } });
    const saved = chats.length === 1 ? { saved_reply: true } : {};
    const chunk = (delta: object, finish: string | null) =>
      `data: ${JSON.stringify({ choices: [{ index: 0, delta, finish_reason: finish }], x_mcb_cache_hit: false, ...saved })}\n\n`;
    return route.fulfill({
      contentType: 'text/event-stream',
      body: chunk({ content: `Answer ${chats.length}` }, null) + chunk({}, 'stop') + 'data: [DONE]\n\n',
    });
  });

  await page.goto('/settings');
  await expect(page.getByLabel('Keep Answers For (minutes)')).toHaveCount(0);
  await page.getByRole('switch', { name: 'Reuse Answers to the Same Request' }).click();
  await page.getByLabel('Keep Answers For (minutes)').fill('0');
  await page.getByRole('button', { name: /^Save/ }).first().click();
  await expect(page.getByText('Answers can be kept for 1 to 10080 minutes (7 days).')).toBeVisible();
  await page.getByLabel('Keep Answers For (minutes)').fill('30');
  await page.getByRole('button', { name: /^Save/ }).first().click();
  await expect.poll(() => runtime.save_replies).toBe(true);
  expect(runtime.saved_replies_minutes).toBe(30);
  await expect(page.getByText('1,200 of 2,000 requests')).toBeVisible();
  await expect(page.getByText('$0.0125')).toBeVisible();
  await page.getByRole('button', { name: 'Delete saved answers' }).click();
  await expect(page.getByText(/^0 answers/)).toBeVisible();

  await page.goto('/chat');
  await page.getByLabel('Message').fill('What is a keel?');
  await page.getByRole('button', { name: 'Send' }).click();
  await expect(page.getByText('Answer 1')).toBeVisible();
  await expect(page.getByText('Saved answer', { exact: true })).toBeVisible();
  expect(chats[0].wish).toBeUndefined();
  await page.getByRole('button', { name: 'Answer again' }).click();
  await expect(page.getByText('Answer 2')).toBeVisible();
  await expect(page.getByText('Answer 1')).toHaveCount(0);
  expect(chats[1].wish).toBe('no-cache');
  expect(chats[1].messages).toEqual(chats[0].messages);
  await page.getByLabel('Message').fill('And a mast?');
  await page.getByRole('button', { name: 'Send' }).click();
  await expect(page.getByText('Answer 3')).toBeVisible();
  expect(chats[2].messages.filter((message) => message.role !== 'system')).toHaveLength(3);
  await expect(page.getByRole('button', { name: 'Answer again' })).toHaveCount(1);
  await page.getByRole('button', { name: 'Answer again' }).click();     // Fails, so the old answer stays
  await expect(page.getByText(/Too busy/)).toBeVisible();
  await expect(page.getByText('Answer 3')).toBeVisible();
});

test('traces are set up, tested and turned off', async ({ page }) => {
  const sent: Array<Record<string, unknown>> = [];
  let state: Record<string, unknown> = {
    enabled: false, url: '', percent: 100, headers: [], headers_unreadable: false, sends_to: null, last_success: null, problem: null, waiting: 0, sent: 0, dropped: 0,
    https_supported: true,
  };
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/me', (route) => route.fulfill({ json: { id: 'admin', name: 'Admin', role: 'admin' } }));
  await page.route('**/api/v1/traces', (route) => {
    if (route.request().method() === 'POST') {
      const body = route.request().postDataJSON();
      sent.push(body);
      state = { ...state, ...body, headers: Object.keys(body.headers ?? {}), sends_to: `${body.url ?? state.url}/v1/traces` };
    }
    return route.fulfill({ json: state });
  });
  await page.route('**/api/v1/traces/test', (route) => {
    state = { ...state, problem: 'localhost answered with status 404' };
    return route.fulfill({ json: { problem: state.problem } });
  });

  await page.goto('/metrics');
  await page.getByRole('button', { name: 'Set up traces' }).click();
  const dialog = page.getByRole('dialog');
  const save = dialog.getByRole('button', { name: 'Send traces' });
  await expect(save).toBeDisabled();
  await dialog.getByLabel('Address').fill('http://localhost:4318');
  await dialog.getByLabel(/Headers/).fill('no colon');
  await expect(dialog.getByText(/in its own line/)).toBeVisible();
  await expect(save).toBeDisabled();
  await dialog.getByLabel(/Headers/).fill('X-Key: a:b\n');
  await dialog.getByLabel('Requests to record').selectOption('10');
  await save.click();
  await expect(dialog).toHaveCount(0);
  expect(sent[0]).toEqual({ url: 'http://localhost:4318', percent: 10, enabled: true, headers: { 'X-Key': 'a:b' } });
  await expect(page.getByText(/Sent to http:\/\/localhost:4318\/v1\/traces for 10% of requests/)).toBeVisible();

  await page.getByRole('button', { name: 'Send test' }).click();
  await expect(page.getByText('localhost answered with status 404')).toBeVisible();
  await page.getByRole('button', { name: 'Change traces' }).click();
  await dialog.getByLabel(/Headers/).fill('no colon');
  await dialog.getByRole('checkbox', { name: /Delete the saved headers \(X-Key\)/ }).check();
  await dialog.getByRole('button', { name: 'Save' }).click();
  await expect.poll(() => sent[1]).toEqual({ url: 'http://localhost:4318', percent: 10, headers: {} });
  await page.getByRole('switch', { name: 'Send traces' }).click();
  await expect.poll(() => sent[2]).toEqual({ enabled: false });
});

test('copies of the audit log are set up, tested and turned off', async ({ page }) => {
  const sent: Array<Record<string, unknown>> = [];
  let role = 'admin';
  let state: Record<string, unknown> = {
    enabled: false, format: 'opentelemetry', url: '', headers: [], headers_unreadable: false, sends_to: null, last_success: null, problem: null,
    waiting: 0, sent: 0, lost: 0, https_supported: true,
  };
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.19.0' } }));
  await page.route('**/api/v1/me', (route) => route.fulfill({ json: { id: 'admin', name: 'Admin', role } }));
  await page.route('**/api/v1/audit?*', (route) => route.fulfill({ json: { entries: [] } }));
  await page.route('**/api/v1/audit/forwarding', (route) => {
    if (route.request().method() === 'POST') {
      const body = route.request().postDataJSON();
      sent.push(body);
      state = { ...state, ...body, headers: Object.keys(body.headers ?? {}), sends_to: `${body.url ?? state.url}/services/collector/event`, waiting: 3 };
    }
    return route.fulfill({ json: state });
  });
  await page.route('**/api/v1/audit/forwarding/test', (route) => route.fulfill({ json: { problem: 'splunk answered with status 403' } }));

  await page.goto('/audit');
  await page.getByRole('button', { name: 'Choose a place' }).click();
  const dialog = page.getByRole('dialog');
  const save = dialog.getByRole('button', { name: 'Send entries' });
  await expect(save).toBeDisabled();
  await dialog.getByLabel('Program').selectOption('splunk');
  await expect(dialog.getByText(/usually 8088/)).toBeVisible();
  await dialog.getByLabel('Address').fill('http://splunk:8088');
  await dialog.getByLabel(/Headers/).fill('no colon');
  await expect(save).toBeDisabled();
  await dialog.getByLabel(/Headers/).fill('Authorization: Splunk abc');
  await save.click();
  await expect(dialog).toHaveCount(0);
  expect(sent[0]).toEqual({ format: 'splunk', url: 'http://splunk:8088', enabled: true, headers: { Authorization: 'Splunk abc' } });
  await expect(page.getByText(/Sent to http:\/\/splunk:8088\/services\/collector\/event\..* 3 waiting\./)).toBeVisible();
  if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/forwarding.png` });

  await page.getByRole('button', { name: 'Send test' }).click();
  await expect(page.getByText('splunk answered with status 403')).toBeVisible();
  await page.getByRole('button', { name: 'Change place' }).click();
  await expect(dialog.getByLabel('Address')).toBeVisible();
  if (process.env.SHOTS) await page.waitForTimeout(500).then(() => page.screenshot({ path: `${process.env.SHOTS}/forwarding-form.png` }));
  await dialog.getByRole('checkbox', { name: /Delete the saved headers \(Authorization\)/ }).check();
  await dialog.getByRole('button', { name: 'Save' }).click();
  await expect.poll(() => sent[1]).toEqual({ format: 'splunk', url: 'http://splunk:8088', headers: {} });
  await page.getByRole('switch', { name: 'Send new entries' }).click();
  await expect.poll(() => sent[2]).toEqual({ enabled: false });
  await expect(page.getByText(/3 waiting until you turn it on/)).toBeVisible();

  role = 'viewer';
  await page.reload();
  await expect(page.getByRole('heading', { name: 'Audit Log' })).toBeVisible();
  await expect(page.getByText('Copy to another place')).toHaveCount(0);
});
