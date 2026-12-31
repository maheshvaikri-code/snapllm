import { expect, test } from '@playwright/test';
import type { Page, Route } from '@playwright/test';

const PAGES = [
  '/', '/chat', '/images', '/vision', '/speech', '/models', '/compare', '/switch', '/routes', '/servers', '/documents', '/contexts', '/playground',
  '/batch', '/metrics', '/keys', '/my-keys', '/teams', '/guardrails', '/alerts', '/sign-on', '/usage', '/audit', '/settings', '/about', '/help', '/docs/api',
];
const BROKEN = /\bNaN|\bundefined\b|\[object |\bInfinity\b|\bN\/A\b|\d\.\d{4,}|\bnull\b/;

const model = (id: string, more: object = {}) => ({ id, name: id, type: 'llm', active: false, status: 'loaded', engine: 'vpid', device: 'gpu', ...more });

async function connect(page: Page, models: object[], more: Array<[RegExp, object]> = []) {
  const replies: Array<[RegExp, object]> = [
    [/\/health$/, { status: 'ok', version: '1.18.1' }],
    [/\/api\/v1\/me$/, { id: 'admin', name: 'Admin', role: 'admin' }],
    [/\/api\/v1\/config$/, { status: 'success', default_models_path: '/models', auth: { required: false }, scheduler: {} }],
    [/\/api\/v1\/models\/(\?.*)?$/, { status: 'success', count: models.length, current_model: models.length ? 'tiny' : null, models }],
    [/\/api\/v1\/models\/scan$/, { models: [
      { path: '/models/tiny.gguf', filename: 'tiny.gguf', name: 'tiny', size_bytes: 9e8 },
      { path: '/models/new-7b.gguf', filename: 'new-7b.gguf', name: 'new-7b', size_bytes: 4e9 },
    ] }],
    [/\/api\/v1\/server\/metrics$/, {
      status: 'success', total_requests: 1200, total_tokens_generated: 45678, total_errors: 1, uptime_seconds: 11100,
      scheduler: { active_inferences: 1, active_chats: 1, max_active_inferences: 4, waiting_inferences: 0, admission: 'bounded_fifo_gate' },
      models: [{ model_name: 'tiny', tokens_per_second: 363.8970035786723, avg_latency_ms: 123.66136449999999, requests: 1200, tokens_generated: 45678, in_flight: 1 }],
    }],
    [/\/api\/v1\/contexts\/stats$/, { status: 'success', stats: { total_contexts: 0 }, chat_sessions: [] }],
    [/\/api\/v1\/contexts$/, { status: 'success', contexts: [], count: 0 }],
    [/\/api\/v1\/keys$/, { keys: [], key_required: false, server_date: '2026-01-30' }],
    [/\/api\/v1\/routes$/, { routes: [] }],
    [/\/api\/v1\/servers$/, { servers: [] }],
    ...more,
  ];
  for (const [path, json] of replies) await page.route(path, (route) => route.fulfill({ json }));
}

for (const [state, models] of [
  ['no model', []],
  ['models that were not used yet', [model('tiny', { active: true, throughput_toks: 0 }), model('far', { server: 'lab', device: 'remote' })]],
] as const) {
  test(`no page shows broken values with ${state}`, async ({ page }) => {
    await connect(page, [...models]);
    const found: string[] = [];
    for (const path of PAGES) {
      await page.goto(path);
      await expect(page.locator('main :is(h1, h2)').first()).toBeVisible();
      await page.waitForLoadState('networkidle');
      // Code examples may contain such words
      const text = await page.locator('body').evaluate((body) => {
        const copy = body.cloneNode(true) as HTMLElement;
        copy.querySelectorAll('pre, code, textarea, script').forEach((element) => element.remove());
        return copy.innerText;
      });
      const problem = text.match(BROKEN);
      if (problem) found.push(`${path}: ${text.slice(Math.max(0, problem.index! - 40), problem.index! + 40)}`);
      expect(await page.locator('h1').count(), `titles on ${path}`).toBe(1);
    }
    expect(found, found.join('\n')).toEqual([]);
  });
}

test('metrics are readable numbers', async ({ page }) => {
  await connect(page, [model('tiny', { active: true })]);
  await page.goto('/metrics');
  await expect(page.getByText('Counted since the server started 3 h 5 min ago')).toBeVisible();
  await expect(page.getByText('1 of 4')).toBeVisible();
  const row = page.getByRole('row').filter({ hasText: 'tiny' });
  await expect(row).toContainText('This computer, GPU');
  await expect(row).toContainText('124 ms');
  await expect(row).toContainText('364 tokens/s');
});

for (const [state, gpu, expected] of [
  ['one card and a divided model', { support: 'CUDA', devices: [{ name: 'NVIDIA RTX 3090', total_mb: 24576, free_mb: 2048 }] },
    ['NVIDIA RTX 3090', '22.0 GB of 24.0 GB used', 'through CUDA', 'Only a part of big is on the graphics card, and the processor']],
  ['a Mac', { support: 'Metal', devices: [{ name: 'Apple M6', total_mb: 12124, free_mb: 11247 }] }, ['877.0 MB of 11.8 GB used', 'macOS recommends for graphics']],
  ['a card that tells only its size', { support: 'Vulkan', devices: [{ name: 'Arc', total_mb: 8192, free_mb: null }] }, ['8.0 GB, does not say how much is used']],
  ['a card that tells nothing', { support: 'Vulkan', devices: [{ name: 'Radeon', total_mb: null, free_mb: null }] },
    ['Radeon', 'Does not say how much memory it has']],
  ['no card', { support: 'CUDA', devices: [] }, ['No graphics card that works with CUDA was found', 'install its current driver']],
  ['a build for the processor', { support: null, devices: [] }, ['does not use graphics cards', 'choose the download for it']],
] as const) {
  test(`metrics explain the graphics card: ${state}`, async ({ page }) => {
    await connect(page, [model('tiny', { active: true }), model('big', { gpu_layers: 24, layers: 29, in_memory: true }), model('old', { gpu_layers: 5, layers: 9, in_memory: false })]);
    await page.route(/\/api\/v1\/server\/metrics$/, (route) => route.fulfill({ json: {
      status: 'success', total_requests: 0, total_tokens_generated: 0, total_errors: 0, uptime_seconds: 100, gpu,
      scheduler: { active_inferences: 0, active_chats: 0, max_active_inferences: 4, waiting_inferences: 0, admission: 'bounded_fifo_gate' }, models: [],
    } }));
    await page.goto('/metrics');
    await expect(page.getByRole('heading', { name: 'Graphics card (GPU)' })).toBeVisible();
    for (const text of expected) await expect(page.getByText(text)).toBeVisible();
    await expect(page.getByRole('row').filter({ hasText: 'big' })).toContainText('This computer, 83% on the GPU');
    await expect(page.getByRole('row').filter({ hasText: 'old' })).toContainText('Waiting on the disk until its next use');
    if (process.env.SHOTS) await page.screenshot({ path: `${process.env.SHOTS}/gpu-${state.replace(/ /g, '-')}.png`, fullPage: true });
  });
}

test('models are loaded from the list of files, and unloaded', async ({ page }) => {
  const loaded = [model('tiny', { active: true })];
  await connect(page, loaded);
  let sent: Record<string, unknown> = {};
  await page.route('**/api/v1/models/load', (route) => {
    sent = route.request().postDataJSON();
    loaded.push(model('new-7b'));
    return route.fulfill({ json: { status: 'success', model: 'new-7b' } });
  });
  await page.route('**/api/v1/models/tiny', (route) => {
    loaded.shift();
    return route.fulfill({ json: { status: 'success' } });
  });
  await page.goto('/models');
  await expect(page.getByRole('listitem').filter({ hasText: 'tiny.gguf' })).toContainText('Loaded');
  await page.getByRole('button', { name: 'Load new-7b.gguf' }).click();
  const dialog = page.getByRole('dialog');
  await expect(dialog.getByLabel(/^Name/)).toHaveValue('new-7b');
  await dialog.getByLabel('Run on').selectOption('cpu');
  await dialog.getByRole('button', { name: 'Load', exact: true }).click();
  await expect(dialog).toHaveCount(0);
  expect(sent).toMatchObject({ model_id: 'new-7b', file_path: '/models/new-7b.gguf', strategy: 'cpu', model_type: 'llm' });
  await expect(page.getByRole('button', { name: 'Unload new-7b' })).toBeVisible();
  await page.getByRole('button', { name: 'Unload tiny' }).click();
  await expect(page.getByRole('button', { name: 'Unload tiny' })).toHaveCount(0);
});

test('pages say which model they need', async ({ page }) => {
  await connect(page, [model('tiny', { active: true })]);
  for (const [path, title] of [['/images', 'Load an image model first'], ['/vision', 'Load a vision model first'], ['/compare', 'Load one more model']]) {
    await page.goto(path);
    await expect(page.getByRole('heading', { name: title })).toBeVisible();
    await expect(page.locator('main').getByRole('link', { name: 'Open models' })).toBeVisible();
  }
});

test('a batch gives every prompt its own answer', async ({ page }) => {
  await connect(page, [model('tiny', { active: true })]);
  let items: Array<{ prompt: string }> = [];
  await page.route('**/api/v1/generate/batch', (route) => {
    items = route.request().postDataJSON().items;
    return route.fulfill({ json: { status: 'success', results: items.map(({ prompt }) => ({ success: true, generated_text: `Answer to ${prompt}`, tokens_generated: 3, latency_ms: 5 })) } });
  });
  await page.goto('/batch');
  await page.getByRole('button', { name: 'Add a prompt' }).click();
  await page.getByRole('button', { name: 'Add a prompt' }).click();
  await page.getByRole('textbox', { name: 'Prompt 1' }).fill('red');
  await page.getByRole('textbox', { name: 'Prompt 3' }).fill('blue');
  await page.getByRole('button', { name: 'Run 2 prompts' }).click();
  await expect(page.locator('main ol > li').nth(0)).toContainText('Answer to red');
  await expect(page.locator('main ol > li').nth(1)).not.toContainText('Answer to');
  await expect(page.locator('main ol > li').nth(2)).toContainText('Answer to blue');
});

test('two models are compared and the choice is counted', async ({ page }) => {
  await connect(page, [model('tiny', { active: true }), model('big')]);
  await page.route('**/v1/chat/completions', (route: Route) => {
    const { model: name } = route.request().postDataJSON();
    return name === 'broken' ? route.abort() : route.fulfill({ json: { choices: [{ message: { content: `I am ${name}` } }] } });
  });
  await page.goto('/compare');
  await page.getByRole('checkbox', { name: 'tiny' }).check();
  await page.getByRole('checkbox', { name: 'big' }).check();
  await page.getByLabel('Question').fill('Who are you?');
  await page.getByRole('button', { name: 'Compare', exact: true }).click();
  await expect(page.getByText('I am big')).toBeVisible();
  await page.getByRole('button', { name: 'big is better' }).click();
  await expect(page.getByText('preferred 1 of 1 times')).toBeVisible();
  await page.reload();
  await expect(page.getByText('preferred 0 of 1 times')).toBeVisible();
});

test('vision answers a question about a picture', async ({ page }) => {
  await connect(page, [model('eyes', { type: 'vision' })]);
  let sent: Record<string, unknown> = {};
  await page.route('**/api/v1/vision/generate', (route) => {
    sent = route.request().postDataJSON();
    return route.fulfill({ json: { status: 'success', response: 'A red dot' } });
  });
  await page.goto('/vision');
  await expect(page.getByText('Choose a picture first.')).toBeVisible();
  const png = 'iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAIAAAD91JpzAAAAEElEQVR4nGP4z8AARAwQCgAf7gP9i18U1AAAAABJRU5ErkJggg==';
  await page.locator('input[type="file"]').setInputFiles({ name: 'dot.png', mimeType: 'image/png', buffer: Buffer.from(png, 'base64') });
  await page.getByRole('button', { name: 'Describe it' }).click();
  await expect(page.getByText('A red dot')).toBeVisible();
  expect(sent).toMatchObject({ model: 'eyes', prompt: 'Describe this image in detail.' });
  expect((sent.images as string[])[0]).toMatch(/^\/9j\//);  // always a JPEG, which all models can read
});

test('speech is written down, and texts are read aloud', async ({ page }) => {
  await connect(page, [model('ears', { type: 'transcription' }), model('voice', { type: 'speech' })]);
  const wav = Buffer.from('UklGRiYAAABXQVZFZm10IBAAAAABAAEAgD4AAAB9AAACABAAZGF0YQIAAAAAAA==', 'base64');
  let form = '';
  await page.route('**/v1/audio/transcriptions', (route) => {
    form = route.request().postDataBuffer()!.toString('latin1');
    if (form.includes('verbose_json')) {
      return route.fulfill({ json: { text: 'Hello there', segments: [{ id: 0, start: 1, end: 2.5, text: 'Hello there' }] } });
    }
    const events = [{ type: 'transcript.text.delta', delta: 'Hello' }, { type: 'transcript.text.delta', delta: ' there' }, { type: 'transcript.text.done', text: 'Hello there' }];
    return route.fulfill({ contentType: 'text/event-stream', body: events.map((event) => `data: ${JSON.stringify(event)}\n\n`).join('') });
  });
  let spoken: object = {};
  await page.route('**/v1/audio/speech', (route) => {
    spoken = route.request().postDataJSON();
    return route.fulfill({ contentType: 'audio/wav', body: wav });
  });
  await page.goto('/speech');
  await expect(page.getByRole('button', { name: 'Write it down' })).toBeDisabled();
  await page.locator('input[type="file"]').setInputFiles({ name: 'talk.wav', mimeType: 'audio/wav', buffer: wav });
  await page.getByLabel('Spoken language').selectOption('en');
  await page.getByRole('button', { name: 'Write it down' }).click();
  await expect(page.getByText('Hello there')).toBeVisible();
  for (const part of ['ears', 'name="language"', 'name="stream"', 'filename="talk.wav"']) expect(form).toContain(part);

  await page.getByText('More settings').click();
  await page.getByRole('switch', { name: 'With times, for subtitles' }).click();
  await page.getByRole('button', { name: 'Write it down' }).click();
  const download = page.waitForEvent('download');
  await page.getByRole('button', { name: 'Subtitles' }).click();
  expect((await download).suggestedFilename()).toBe('subtitles.srt');

  await page.getByLabel('Text', { exact: true }).last().fill('Good morning');
  await page.getByRole('button', { name: 'Make the sound' }).click();
  await expect(page.getByLabel('The spoken text')).toBeVisible();
  expect(spoken).toEqual({ model: 'voice', input: 'Good morning', response_format: 'wav' });
});

test('speech models are found with both files', async ({ page }) => {
  const file = (filename: string) => ({ path: `/models/${filename}`, filename, name: filename, size_bytes: 8e8 });
  await connect(page, [], [[/\/api\/v1\/models\/scan$/, { models: [
    file('Qwen3-ASR-0.6B-Q8_0.gguf'), file('mmproj-Qwen3-ASR-0.6B-Q8_0.gguf'), file('Soprano-1.1-80M-F32.gguf'),
  ] }]]);
  let sent: Record<string, unknown> = {};
  await page.route('**/api/v1/models/load', (route) => { sent = route.request().postDataJSON(); return route.fulfill({ json: { status: 'success' } }); });
  await page.goto('/speech');
  await expect(page.getByRole('button', { name: 'Load Soprano-1.1-80M-F32.gguf' })).toBeDisabled();
  await expect(page.getByText('Its second file is missing')).toBeVisible();
  await page.getByRole('button', { name: 'Load Qwen3-ASR-0.6B-Q8_0.gguf' }).click();
  await expect.poll(() => sent.mmproj_path).toBe('/models/mmproj-Qwen3-ASR-0.6B-Q8_0.gguf');
});

test('images are created with the settings that the server knows', async ({ page }) => {
  await connect(page, [model('painter', { type: 'diffusion' })]);
  let sent: Record<string, unknown> = {};
  await page.route('**/api/v1/diffusion/generate', (route) => {
    sent = route.request().postDataJSON();
    return route.fulfill({ json: { status: 'success', images: ['/api/v1/images/a.png'], seed: 7, width: 512, height: 512 } });
  });
  await page.route('**/api/v1/images/a.png', (route) => route.fulfill({ contentType: 'image/png', body: 'x' }));
  await page.goto('/images');
  await page.getByLabel('What should the picture show?').fill('A lighthouse');
  await page.getByRole('button', { name: 'Create image' }).click();
  await page.getByRole('button', { name: 'A lighthouse' }).click();
  await expect(page.getByRole('dialog')).toContainText('painter · 512 × 512 · 25 steps · seed 7');
  expect(Object.keys(sent).sort()).toEqual(['cfg_scale', 'height', 'model', 'negative_prompt', 'prompt', 'seed', 'steps', 'width']);
});

test('the keyboard chooses the model it stands on, and a chat has one model choice', async ({ page }) => {
  let switchedTo = '';
  await connect(page, [model('tiny', { active: true }), model('big'), model('far', { server: 'lab' })]);
  await page.route(/\/api\/v1\/models\/switch$/, (route) => {
    switchedTo = route.request().postDataJSON().name;
    return route.fulfill({ json: { status: 'success', switch_time_ms: 0.2 } });
  });
  await page.goto('/about');
  await page.getByRole('button', { name: /Active model tiny/ }).click();
  const dialog = page.getByRole('dialog', { name: 'Switch model' });
  await expect(dialog.locator('[data-model]')).toHaveCount(2);
  await page.keyboard.press('ArrowDown');
  await page.keyboard.press('ArrowDown');
  await expect(dialog.getByRole('button', { name: /^big/ })).toBeFocused();
  await page.keyboard.press('Enter');
  await expect(dialog).toHaveCount(0);
  expect(switchedTo).toBe('big');

  await page.goto('/chat');
  await expect(page.getByRole('combobox', { name: 'Model' })).toBeVisible();
  await expect(page.getByRole('button', { name: /Switch model/ })).toHaveCount(0);
});

test('no page has to be moved sideways on a phone', async ({ page }) => {
  await page.setViewportSize({ width: 390, height: 800 });
  await connect(page, [model('tiny', { active: true, throughput_toks: 437 }), model('big')]);
  const tooWide: string[] = [];
  for (const path of PAGES) {
    await page.goto(path);
    await page.waitForLoadState('networkidle');
    const extra = await page.locator('main').evaluate((main) => Math.max(
      main.scrollWidth - main.clientWidth, document.documentElement.scrollWidth - window.innerWidth));
    if (extra > 1) tooWide.push(`${path}: ${extra}`);
  }
  expect(tooWide).toEqual([]);
});

test('an embedding model is explained and cannot be made active', async ({ page }) => {
  await connect(page, [model('tiny', { active: true }), model('nomic', { type: 'embedding', throughput_toks: 0 })]);
  await page.goto('/models');
  await expect(page.getByText('Finds passages in documents by meaning. It cannot chat.')).toBeVisible();
  await page.getByRole('link', { name: 'Add documents' }).click();
  await expect(page.getByRole('heading', { name: 'Documents', level: 1 })).toBeVisible();
  await page.goto('/switch');
  await expect(page.locator('main').getByText('tiny').first()).toBeVisible();
  await expect(page.locator('main').getByText('nomic')).toHaveCount(0);
});

test('the microphone is asked for once and is off after recording', async ({ page }) => {
  await connect(page, [model('ears', { type: 'transcription' })]);
  await page.addInitScript(() => {
    const seen = { asked: 0, open: 0 };
    Object.assign(window, { seen });
    const getUserMedia = async () => {
      seen.asked += 1;
      await new Promise((resolve) => setTimeout(resolve, 300));  // As long as the browser asks
      const { stream } = new AudioContext().createMediaStreamDestination();
      seen.open += 1;
      const [track] = stream.getTracks();
      const stop = track.stop.bind(track);
      track.stop = () => { if (track.readyState === 'live') seen.open -= 1; stop(); };
      return stream;
    };
    Object.defineProperty(navigator, 'mediaDevices', { value: { getUserMedia } });
  });
  const seen = () => page.evaluate(() => (window as unknown as { seen: { asked: number; open: number } }).seen);
  await page.goto('/speech');
  await page.getByRole('button', { name: 'Record' }).dblclick();
  await expect(page.getByRole('button', { name: 'Stop recording' })).toBeVisible();
  expect(await seen()).toEqual({ asked: 1, open: 1 });
  await page.getByRole('button', { name: 'Stop recording' }).click();
  await expect(page.getByText('My recording')).toBeVisible();
  expect(await seen()).toEqual({ asked: 1, open: 0 });
});

test('pictures are sent with a chat, and only to a model that can see', async ({ page }) => {
  await connect(page, [model('tiny', { active: true }), model('eyes', { type: 'vision' })]);
  const sent: Array<{ model: string; messages: Array<{ role: string; content: string | Array<{ type: string; image_url?: { url: string } }> }> }> = [];
  await page.route('**/v1/chat/completions', (route) => {
    sent.push(route.request().postDataJSON());
    const piece = (delta: object, finish: string | null = null) => `data: ${JSON.stringify({ choices: [{ index: 0, delta, finish_reason: finish }] })}\n\n`;
    return route.fulfill({ contentType: 'text/event-stream', body: `${piece({ content: 'It is red.' })}${piece({}, 'stop')}data: [DONE]\n\n` });
  });
  await page.goto('/chat');
  const picture = await page.evaluate(() => {
    const canvas = document.createElement('canvas');
    canvas.width = 3000;
    canvas.height = 1000;
    canvas.getContext('2d')!.fillRect(0, 0, 9, 9);
    return canvas.toDataURL('image/webp').split(',')[1];
  });
  const files = page.getByLabel('Picture files');
  await files.setInputFiles([{ name: 'red.webp', mimeType: 'image/webp', buffer: Buffer.from(picture, 'base64') }]);
  await expect(page.getByRole('img', { name: 'Picture 1' })).toBeVisible();
  await expect(page.getByText('tiny cannot see pictures.')).toBeVisible();
  await expect(page.getByRole('button', { name: 'Send' })).toBeDisabled();
  await page.getByRole('button', { name: 'Use eyes' }).click();
  await expect(page.getByText('cannot see pictures')).toHaveCount(0);
  await page.getByRole('textbox', { name: 'Message' }).fill('Which color?');
  await page.getByRole('button', { name: 'Send' }).click();
  await expect(page.getByText('It is red.')).toBeVisible();
  await expect(page.getByRole('list', { name: 'Pictures to send' })).toHaveCount(0);
  const { model: name, messages } = sent[0];
  const parts = messages[messages.length - 1].content as Array<{ type: string; image_url?: { url: string } }>;
  expect(name).toBe('eyes');
  expect(parts.map(({ type }) => type)).toEqual(['image_url', 'text']);
  expect(parts[0].image_url!.url).toMatch(/^data:image\/jpeg;base64,/);
  const shown = page.getByRole('img', { name: 'Picture 1 of this message' });
  expect(await shown.evaluate((image: HTMLImageElement) => [image.naturalWidth, image.naturalHeight])).toEqual([1536, 512]);

  const menu = page.getByRole('navigation', { name: 'Pages' });
  // Another page and back: sent pictures and those for the next message are still there
  await files.setInputFiles([{ name: 'red.webp', mimeType: 'image/webp', buffer: Buffer.from(picture, 'base64') }]);
  await expect(page.getByRole('img', { name: 'Picture 1', exact: true })).toBeVisible();
  await menu.getByRole('link', { name: 'Models', exact: true }).click();
  await expect(page).toHaveURL(/models/);
  await expect(page.getByLabel('Ready to use').getByRole('link', { name: 'Chat' })).toBeVisible();
  await menu.getByRole('link', { name: 'Chat', exact: true }).click();
  await expect(shown).toBeVisible();
  await page.getByRole('button', { name: 'Remove picture 1' }).click();

  // A file that is no picture, and what is left after the page was closed
  await files.setInputFiles([{ name: 'x.png', mimeType: 'image/png', buffer: Buffer.from('no') }]);
  await expect(page.getByRole('alert')).toContainText('This file cannot be used');
  await page.reload();
  await expect(page.getByText('A picture was here')).toBeVisible();
  expect(await page.evaluate(() => JSON.stringify(localStorage).includes('data:image'))).toBe(false);
});
