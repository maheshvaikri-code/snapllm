import AxeBuilder from '@axe-core/playwright';
import { expect, test, type Page } from '@playwright/test';
import { japanesePdf, paragraph, pdf, word, zip } from './files';

const model = (id: string, type = 'llm') => ({ id, name: id, type, active: type === 'llm', status: 'loaded', engine: 'vpid', device: 'gpu' });
const PASSAGE = { number: 1, document_id: 'doc_1', document: 'contract.pdf', page: 2, text: 'The contract ends in May.', similarity: 0.8 };

/** A server that remembers its collections */
async function connect(page: Page, { models = [model('tiny'), model('nomic', 'embedding')], role = 'admin', scan = [] as object[], unreadable = 0, downloads = false, started = [] as object[] } = {}) {
  const collections: Array<Record<string, unknown> & { id: string; documents: Array<Record<string, unknown>> }> = [];
  const added: Array<{ name: string; text: string }> = [];
  const chats: Array<Record<string, unknown>> = [];
  await page.route(/\/(health|api\/v1|v1)(\/|$)/, async (route) => {
    const request = route.request();
    const path = new URL(request.url()).pathname.replace('/api/v1', '');
    const body = request.method() === 'POST' ? request.postDataJSON() : null;
    const reply = (json: object, status = 200) => route.fulfill({ status, json });
    const [, area, id, part, item] = path.split('/');
    if (path === '/health') return reply({ status: 'ok', version: '1.18.1' });
    if (path === '/me') return reply({ id: 'me', name: 'Me', role });
    if (path === '/config') return reply({ status: 'success', default_models_path: '/home/me/Models', auth: { required: false }, scheduler: {} });
    if (path === '/models/scan') return reply({ models: scan });
    if (path === '/model-downloads') {
      if (body) started.push(body);
      return reply({ status: 'success', available: downloads, problem: downloads ? null : 'Downloads are turned off on this server', folder: '/home/me/Models', free_bytes: 1e12, downloads: [] });
    }
    if (path === '/models/load') {
      models.push(model(body.model_id, 'embedding'));
      return reply({ status: 'success' });
    }
    if (area === 'models') return reply({ status: 'success', count: models.length, current_model: 'tiny', models });
    if (path === '/v1/chat/completions') {
      chats.push(body);
      const chunk = (delta: object, more: object = {}) => `data: ${JSON.stringify({ choices: [{ index: 0, delta, finish_reason: null }], ...more })}\n\n`;
      return route.fulfill({ contentType: 'text/event-stream', body: chunk({ role: 'assistant', content: '' }, body.collection ? { sources: [PASSAGE] } : {})
        + chunk({ content: 'It ends in May [1].' }) + 'data: [DONE]\n\n' });
    }
    if (area !== 'collections') return reply({ status: 'success' });
    const shown = (one: typeof collections[0]) => ({ ...one, document_count: one.documents.length, passage_count: one.documents.length, bytes: 5 });
    if (!id && body) {
      collections.push({ id: `col_${collections.length}`, name: body.name, embedding_model: body.embedding_model, shared: body.shared, created_at: 1, owner_name: '', can_change: true, documents: [] });
      return reply({ collection: shown(collections[collections.length - 1]) }, 201);
    }
    if (!id) return reply({ collections: collections.map(shown).map((one) => ({ ...one, documents: undefined })), ...(unreadable && { unreadable }) });
    const one = collections.find((other) => other.id === id);
    if (!one) return reply({ error: { message: 'Collection not found' } }, 404);
    if (part === 'documents' && body) {
      if (body.name === 'refused.txt') return reply({ error: { message: 'This API key has used its 300 tokens for today' } }, 429);
      added.push(body);
      one.documents.push({ id: `doc_${added.length}`, name: body.name, created_at: 1.7e9, bytes: body.text.length, passages: 1 });
      return reply({ document: one.documents[one.documents.length - 1], replaced: false }, 201);
    }
    if (part === 'search') return reply({ passages: [PASSAGE, { ...PASSAGE, number: 2, document: 'notes.txt', page: null, text: 'Something else.' }] });
    if (request.method() === 'DELETE') {
      if (part) one.documents = one.documents.filter((other) => other.id !== item);
      else collections.splice(collections.indexOf(one), 1);
      return reply({ status: 'success', id });
    }
    if (body) Object.assign(one, body);
    return reply({ collection: shown(one) });
  });
  return { added, chats, collections };
}

async function accessible(page: Page) {
  const { violations } = await new AxeBuilder({ page }).withTags(['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa', 'wcag22aa', 'best-practice']).analyze();
  expect(violations.flatMap(({ id, nodes }) => nodes.map(({ html }) => `${id}: ${html.slice(0, 160)}`))).toEqual([]);
}

async function create(page: Page, name: string) {
  await page.goto('/documents');
  await page.getByRole('button', { name: 'New collection' }).click();
  await page.getByLabel('Name').fill(name);
  await page.getByRole('button', { name: 'Create', exact: true }).click();
  await expect(page.getByRole('heading', { name, level: 2 })).toBeVisible();
}

test('add files, search them, ask about them and delete them', async ({ page }) => {
  const problems: string[] = [];
  page.on('pageerror', (error) => problems.push(error.message));
  const server = await connect(page);
  await create(page, 'Contracts');

  const file = (name: string, buffer: Buffer) => ({ name, mimeType: 'application/octet-stream', buffer });
  await page.getByTestId('document-files').setInputFiles([
    file('contract.pdf', pdf([['Contract with Miller'], [], ['It is an agree-', 'ment until May.']])),
    file('japan.pdf', japanesePdf()),
    file('scan.pdf', pdf([[]])),
    file('broken.pdf', Buffer.from('%PDF-1.4 nothing')),
    file('letter.docx', zip({ 'word/document.xml': word(`${paragraph('Dear &amp; best')}<w:p><w:r><w:t>a</w:t><w:tab/><w:t>b</w:t><w:delText>gone</w:delText></w:r></w:p>`
      + `<w:tbl><w:tr><w:tc>${paragraph('Name')}</w:tc><w:tc>${paragraph('Price')}</w:tc></w:tr></w:tbl>`
      + `<mc:AlternateContent><mc:Choice>${paragraph('box')}</mc:Choice><mc:Fallback>${paragraph('box')}</mc:Fallback></mc:AlternateContent>`) })),
    file('stored.docx', zip({ 'other.xml': 'x', 'word/document.xml': word(paragraph('Not packed')) }, false)),
    file('table.docx', zip({ 'xl/workbook.xml': 'x' })),
    file('page.html', Buffer.from('<title>t</title><script>window.evil = 1</script><img src=x onerror="window.evil = 1"><h1>Hello</h1><p>One  <b>two</b><br>three</p>')),
    file('refused.txt', Buffer.from('text')),
  ]);
  const list = page.getByRole('list', { name: 'Files being added' });
  await expect(list.getByText('Not added: This API key has used its 300 tokens for today')).toBeVisible();
  await expect(list.getByText('scan.pdf · Not added: This PDF has only pictures')).toBeVisible();
  await expect(list.getByText('broken.pdf · Not added: This PDF is damaged')).toBeVisible();
  await expect(list.getByText('table.docx · Not added: This Word file is damaged')).toBeVisible();
  expect(Object.fromEntries(server.added.map(({ name, text }) => [name, text]))).toEqual({
    'contract.pdf': 'Contract with Miller\f\fIt is an agreement until May.',
    'japan.pdf': '日本',
    'letter.docx': 'Dear & best\n\na\tb\n\nName | Price |\n\nbox',
    'stored.docx': 'Not packed',
    'page.html': 'Hello\nOne two\nthree',
  });
  expect(await page.evaluate(() => (window as unknown as { evil?: number }).evil)).toBeUndefined();

  await page.getByLabel('Question or words').fill('When does it end?');
  await page.getByRole('button', { name: 'Search', exact: true }).click();
  await page.getByText('contract.pdf, page 2').click();
  await expect(page.getByRole('paragraph').filter({ hasText: 'The contract ends in May.' })).toBeVisible();
  await accessible(page);

  await page.getByRole('switch', { name: 'Share with everybody' }).click();
  await expect.poll(() => server.collections[0].shared).toBe(true);

  await page.getByRole('button', { name: 'Delete stored.docx' }).click();
  await page.getByRole('dialog').getByRole('button', { name: 'Delete' }).click();
  await expect(page.getByRole('button', { name: 'Delete stored.docx' })).toHaveCount(0);

  await page.getByRole('button', { name: 'Ask in a chat' }).click();
  await expect(page.getByLabel('Answer from')).toHaveValue('col_0');
  await page.getByLabel('Message').fill('When does the contract end?');
  await page.getByRole('button', { name: 'Send' }).click();
  await expect(page.getByText('It ends in May [1].')).toBeVisible();
  expect(server.chats[0].collection).toBe('col_0');
  const sources = page.getByTestId('chat-sources');
  const passage = sources.locator('p', { hasText: 'The contract ends in May.' });
  await expect(passage).toBeHidden();
  await sources.getByText('contract.pdf').click();
  await expect(passage).toBeVisible();
  await accessible(page);

  const size = page.viewportSize()!;
  await page.setViewportSize({ width: 390, height: 844 });   // The list of chats makes room
  await expect(page.getByRole('button', { name: 'New Chat', exact: true })).toHaveCount(0);
  await expect(page.getByLabel('Answer from')).toBeInViewport({ ratio: 1 });
  await expect(page.getByRole('button', { name: 'Answer again' }).last()).toBeInViewport({ ratio: 1 });
  await page.setViewportSize(size);

  await page.getByLabel('Answer from').selectOption('no documents');
  await page.getByLabel('Message').fill('Hello');
  await page.getByRole('button', { name: 'Send' }).click();
  await expect.poll(() => server.chats.length).toBe(2);
  expect(server.chats[1].collection).toBeUndefined();

  await page.goto('/documents?collection=col_0');
  await page.getByRole('button', { name: 'Delete Contracts' }).click();
  await page.getByRole('dialog').getByRole('button', { name: 'Delete' }).click();
  await expect(page.getByText('No documents yet')).toBeVisible();
  expect(problems).toEqual([]);
});

test('says how to get the model that documents need', async ({ page }) => {
  await connect(page, { models: [model('tiny')] });
  await page.goto('/documents');
  await expect(page.getByRole('heading', { name: 'One more model is needed' })).toBeVisible();
  await expect(page.getByRole('link', { name: 'Download Nomic Embed Text' })).toBeVisible();
  await expect(page.getByText('/home/me/Models')).toBeVisible();
});

test('downloads the model that documents need, and both files for speech', async ({ page }) => {
  const started: object[] = [];
  await connect(page, { models: [model('tiny')], downloads: true, started });
  await page.goto('/documents');
  await page.getByRole('button', { name: 'Download Nomic Embed Text' }).click();
  await expect.poll(() => started).toEqual([{ repository: 'nomic-ai/nomic-embed-text-v1.5-GGUF', file: 'nomic-embed-text-v1.5.Q8_0.gguf' }]);
  await expect(page.getByRole('link', { name: /^Download/ })).toHaveCount(0);
  await page.goto('/speech');
  await page.getByRole('button', { name: 'Download Qwen3 ASR 0.6B' }).click();
  await expect.poll(() => started.slice(1)).toEqual(['Qwen3-ASR-0.6B-Q8_0.gguf', 'mmproj-Qwen3-ASR-0.6B-Q8_0.gguf'].map((file) => ({ repository: 'ggml-org/Qwen3-ASR-0.6B-GGUF', file })));
});

test('loads the model from the models folder', async ({ page }) => {
  await connect(page, { models: [model('tiny')], scan: [{ path: '/m/bge-m3.gguf', filename: 'bge-m3.gguf', name: 'bge-m3', size_bytes: 6e8 }] });
  await page.goto('/documents');
  await page.getByRole('button', { name: 'Load bge-m3.gguf' }).click();
  await expect(page.getByText('No documents yet')).toBeVisible();
});

test('somebody who may not load models is told whom to ask', async ({ page }) => {
  await connect(page, { models: [model('tiny')], role: 'user' });
  await page.goto('/documents');
  await expect(page.getByText('Ask an admin or operator')).toBeVisible();
  await expect(page.getByRole('link', { name: /^Download/ })).toHaveCount(0);
});

test('collections without their key are not hidden', async ({ page }) => {
  await connect(page, { unreadable: 2 });
  await page.goto('/documents');
  await expect(page.getByText('2 collections cannot be opened')).toBeVisible();
  await accessible(page);
  await page.getByRole('link', { name: 'Settings page' }).click();
  await expect(page).toHaveURL(/\/settings$/);
});
