import AxeBuilder from '@axe-core/playwright';
import { expect, test } from '@playwright/test';
import type { Page } from '@playwright/test';

const RULES = ['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa', 'wcag22aa', 'best-practice'];
const PAGES = [
  '/', '/chat', '/images', '/vision', '/speech', '/models', '/compare', '/switch', '/routes', '/servers', '/tools', '/documents', '/contexts', '/playground',
  '/batch', '/metrics', '/keys', '/my-keys', '/teams', '/guardrails', '/alerts', '/sign-on', '/usage', '/audit', '/settings', '/about', '/help', '/docs/api',
];

/** A server with one model, one key and one route */
async function connect(page: Page, theme: 'light' | 'dark' = 'light') {
  await page.emulateMedia({ reducedMotion: 'reduce', colorScheme: theme });
  const none = { requests: 0, prompt_tokens: 0, completion_tokens: 0, total_tokens: 0, failed_requests: 0 };
  const replies: Array<[RegExp, object]> = [
    [/\/health$/, { status: 'ok', version: '1.19.0' }],
    [/\/api\/v1\/me$/, { id: 'admin', name: 'Admin', role: 'admin', signed_in: true, personal_keys: true }],
    [/\/api\/v1\/config$/, { status: 'success', default_models_path: '/models', workspace_root: '/workspace', auth: { required: false }, scheduler: {} }],
    [/\/api\/v1\/models\/(\?.*)?$/, {
      status: 'success', count: 1, current_model: 'tiny',
      models: [{ id: 'tiny', name: 'tiny', status: 'loaded', type: 'llm', active: true, ram_usage_mb: 900, throughput_toks: 12, requests_per_hour: 3 }],
    }],
    [/\/api\/v1\/models\/scan$/, { models: [{ path: '/models/tiny.gguf', filename: 'tiny.gguf', name: 'tiny', size_bytes: 9e8 }] }],
    [/\/api\/v1\/keys$/, {
      key_required: true, server_date: '2026-01-30',
      keys: [{
        id: 'k1', name: 'My app', hint: 'cdef', role: 'user', enabled: true, created_at: 1, last_used_at: null, allowed_models: [],
        requests_per_minute: 5, tokens_per_day: 1000, tokens_per_month: 0, today: { ...none, total_tokens: 900 }, this_month: none,
        expires_at: 2, expired: true, allowed_networks: ['10.0.0.0/8'], old_key: { hint: 'aaaa', works_until: 4e9 },
      }, {
        id: 'k2', name: 'Script', hint: 'bbbb', role: 'user', enabled: true, created_at: 1, last_used_at: 1770000000, allowed_models: [],
        requests_per_minute: 0, tokens_per_day: 0, tokens_per_month: 0, today: none, this_month: none, expires_at: null, expired: false,
        allowed_networks: [], old_key: null, owner: 'person_1', owner_name: 'ana@example.com',
      }],
    }],
    [/\/api\/v1\/sign-on$/, {
      configured: true, https_supported: true, key_required: true,
      scim: { enabled: true, url: 'https://ai.example.com/scim/v2', accounts: 12, last_request: 1770000000 },
      settings: {
        enabled: true, name: 'Okta', issuer: 'https://example.okta.com', client_id: 'id', has_client_secret: true, public_url: 'https://ai.example.com',
        scopes: 'openid email', groups_claim: 'groups', allowed: ['example.com'], rules: [{ match: 'admins', role: 'admin', team: null }],
        role: 'user', team: null, session_hours: 8, personal_key_days: 30, allowed_models: [], requests_per_minute: 0, tokens_per_day: 0,
        tokens_per_month: 0, allow_cloud: false, cost_per_month: 0, tool_servers: [],
      },
    }],
    [/\/api\/v1\/people$/, { people: [{
      id: 'person_1', name: 'Ana', email: 'ana@example.com', role: 'user', last_sign_in: 1770000000, blocked: true, deactivated: true, reported: false,
      team: 'Support', tokens_this_month: 1200, cost_this_month: 0,
    }] }],
    [/\/api\/v1\/me\/keys$/, {
      days: 30, sign_in_before: 1770000000, your_address: '10.0.0.1',
      keys: [{ id: 'k3', name: 'Editor', hint: 'abcd', created_at: 1, enabled: false, last_used_at: null, expires_at: 2, expired: true,
        allowed_networks: ['10.0.0.0/8'], old_key: { hint: 'aaaa', works_until: 4e9 } }],
    }],
    [/\/api\/v1\/guardrails$/, {
      applies_to: 'cloud', words: ['Falcon'], problem: null,
      rules: { secrets: 'mask', cards: 'block', ibans: 'off', us_ssn: 'off', emails: 'off', words: 'off' },
      counts: Object.fromEntries(['secrets', 'cards', 'ibans', 'us_ssn', 'emails', 'words'].map((rule) => [rule, { masked: 2, blocked: 1 }])),
    }],
    [/\/api\/v1\/alerts$/, {
      warn_at_percent: 80, https_supported: false,
      webhooks: [{
        id: 'w1', name: 'Ops', enabled: false, format: 'slack', topics: ['limits'], address: 'https://hooks.slack.com:443',
        last_success: 1770000000, problem: 'No connection', waiting: 2,
      }],
      recent: [{ id: 'a1', type: 'limit.warning', time: 1770000000, message: 'A limit is nearly used.' }],
    }],
    [/\/api\/v1\/traces$/, {
      enabled: true, url: 'http://localhost:4318', percent: 100, headers: ['X-Key'], headers_unreadable: false, sends_to: 'http://localhost:4318/v1/traces',
      last_success: 1770000000, problem: 'No connection', waiting: 2, sent: 40, dropped: 1, https_supported: false,
    }],
    [/\/api\/v1\/audit\/forwarding$/, {
      enabled: true, format: 'splunk', url: 'https://splunk.example.com:8088', headers: ['Authorization'], headers_unreadable: false,
      sends_to: 'https://splunk.example.com:8088/services/collector/event', last_success: 1770000000, problem: 'No connection', waiting: 2, sent: 40, lost: 1,
      https_supported: false,
    }],
    [/\/api\/v1\/teams$/, { teams: [{
      id: 't1', name: 'Support', enabled: false, keys: 1, created_at: 1, allowed_models: [], requests_per_minute: 0, tokens_per_day: 1000,
      tokens_per_month: 0, allow_cloud: true, cost_per_month: 5, today: { ...none, total_tokens: 900 }, this_month: { ...none, cost: 1 },
    }] }],
    [/\/api\/v1\/routes$/, { routes: [{ name: 'fast', models: [{ name: 'tiny', loaded: true }], mode: 'order', active_model: 'tiny' }] }],
    [/\/api\/v1\/servers$/, { servers: [] }],
    [/\/api\/v1\/tools$/, { tools: [{ name: 'files__read', server: 'files', description: 'Reads', parameters: {} }] }],
    [/\/api\/v1\/tool-servers$/, { https_supported: false, tool_servers: [{
      name: 'files', url: 'http://127.0.0.1:8080/mcp', enabled: true, internet: true, has_api_key: false, state: 'offline', error: 'No connection',
      tools: (['new', 'allowed', 'changed', 'missing', 'unusable'] as const).map((state) => ({
        name: state, shown_name: `files__${state}`, description: 'Reads a file', parameters: { type: 'object' }, state, fingerprint: 'x',
        problem: state === 'unusable' ? 'Its description is too long' : null,
        allowed_before: state === 'changed' ? { description: 'Lists files', parameters: {} } : null,
      })),
    }] }],
  ];
  for (const [path, json] of replies) await page.route(path, (route) => route.fulfill({ json }));
}

async function problems(page: Page): Promise<string[]> {
  // Text that is still fading in has too little contrast
  await page.waitForFunction(() => [...document.querySelectorAll<HTMLElement>('[style*="opacity"]')]
    .every(({ style }) => style.opacity === '' || style.opacity === '1'));
  const { violations } = await new AxeBuilder({ page }).withTags(RULES).analyze();
  return violations.flatMap(({ id, nodes }) => nodes.map(({ html, any }) => `${id}: ${html.slice(0, 160)} ${id === 'color-contrast' ? any[0]?.message ?? '' : ''}`));
}

for (const theme of ['light', 'dark'] as const) {
  test(`every page is accessible in the ${theme} theme`, async ({ page }) => {
    await connect(page, theme);
    await page.addInitScript((value) => {
      localStorage.setItem('snapllm-app-store', JSON.stringify({ state: { theme: value }, version: 0 }));
    }, theme);
    const found: string[] = [];
    for (const path of PAGES) {
      await page.goto(path);
      await expect(page.locator('html')).toHaveClass(theme === 'dark' ? /dark/ : /^(?!.*dark)/);
      await expect(page.locator('main :is(h1, h2)').first()).toBeVisible();
      await expect(page).toHaveTitle(/ - SnapLLM$/);
      await page.waitForLoadState('networkidle');  // Lists that arrive later belong to the page too
      found.push(...(await problems(page)).map((text) => `${path} ${text}`));
    }
    expect(found, found.join('\n')).toEqual([]);
  });
}

test('dialogs are accessible, keep the keyboard inside and return it', async ({ page }) => {
  await connect(page);
  const dialogs: Array<[string, RegExp]> = [
    ['/keys', /New key/], ['/keys', /Renew My app/], ['/teams', /New team/], ['/alerts', /Add webhook/], ['/metrics', /Change traces/], ['/audit', /Change place/], ['/routes', /New route/], ['/servers', /Connect server/], ['/tools', /Connect tools/], ['/models', /Load Model/],
    ['/keys', /Search \(⌘K\)/], ['/keys', /Choose a model|Switch model/],
  ];
  const found: string[] = [];
  for (const [path, name] of dialogs) {
    await page.goto(path);
    const button = page.getByRole('button', { name }).first();
    await expect(button).toBeEnabled();  // Some wait for their list, and cannot have the focus until then
    await button.focus();
    await page.keyboard.press('Enter');
    const dialog = page.getByRole('dialog');
    await expect(dialog).toBeVisible();
    await expect(dialog).toHaveAccessibleName(/.+/);
    found.push(...(await problems(page)).map((text) => `${name} ${text}`));
    for (let i = 0; i < 40; i++) await page.keyboard.press(i < 30 ? 'Tab' : 'Shift+Tab');
    expect(await dialog.evaluate((element) => element.contains(document.activeElement)), String(name)).toBe(true);
    await page.keyboard.press('Escape');
    await expect(dialog).toHaveCount(0);
    await expect(button).toBeFocused();
  }
  expect(found, found.join('\n')).toEqual([]);
});

test('the keyboard is enough to get around', async ({ page }) => {
  await connect(page);
  await page.goto('/models');
  await expect(page.getByRole('button', { name: 'Unload tiny' })).toBeVisible();

  await page.keyboard.press('Tab');
  await expect(page.getByRole('link', { name: 'Skip to content' })).toBeFocused();
  await page.keyboard.press('Enter');
  await expect(page.locator('main')).toBeFocused();

  await page.goto('/keys');
  await page.keyboard.press('ControlOrMeta+k');
  const search = page.getByRole('combobox', { name: 'Search pages and commands' });
  await expect(search).toBeFocused();
  await search.fill('usage');
  await expect(page.getByRole('option', { selected: true })).toContainText('Usage');
  await page.keyboard.press('Enter');
  await expect(page).toHaveURL(/\/usage$/);
  await expect(page).toHaveTitle('Usage - SnapLLM');
});
