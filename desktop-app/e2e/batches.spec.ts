import { readFileSync } from 'node:fs';
import { expect, test } from '@playwright/test';
import type { Page, Route } from '@playwright/test';

const json = (route: Route, body: unknown, status = 200) => route.fulfill({ status, json: body });
const job = (more = {}) => ({
  id: 'batch_1', object: 'batch', endpoint: '/v1/chat/completions', status: 'in_progress', input_file_id: 'file-in', output_file_id: null, error_file_id: null,
  created_at: 1_790_000_000, expires_at: 1_790_086_400, request_counts: { total: 3, completed: 1, failed: 0 }, metadata: { name: 'questions.txt' }, errors: null, waiting_for: null, ...more,
});

async function connect(page: Page, role: string) {
  await page.route('**/health', (route) => json(route, { status: 'ok', version: '1.18.1' }));
  await page.route('**/api/v1/me', (route) => json(route, { id: 'x', name: 'Ann', role }));
  await page.route(/\/api\/v1\/models\/(\?.*)?$/, (route) => json(route, {
    status: 'success', count: 2, current_model: 'tiny',
    models: ['tiny', 'near/big'].map((id) => ({ id, name: id, type: 'llm', active: false, status: 'loaded', engine: 'vpid', device: 'gpu', ...(id === 'tiny' ? {} : { server: 'near' }) })),
  }));
}

test('a file with questions is answered in the background', async ({ page }) => {
  await connect(page, 'user');
  let jobs: Array<ReturnType<typeof job>> = [];
  let uploaded = '';
  let created: Record<string, unknown> = {};
  await page.route('**/v1/files', (route) => { uploaded = route.request().postDataBuffer()?.toString() ?? ''; return json(route, { id: 'file-in' }); });
  await page.route(/\/v1\/batches(\?.*)?$/, (route) => {
    if (route.request().method() === 'GET') return json(route, { object: 'list', data: jobs, has_more: false });
    created = route.request().postDataJSON();
    jobs = [job({ waiting_for: "The model 'tiny' is not loaded" })];
    return json(route, jobs[0]);
  });
  await page.route('**/v1/files/*/content', (route) => {
    const row = (id: string, content: string) => JSON.stringify({ custom_id: id, response: { status_code: 200, body: { choices: [{ message: { content } }] } }, error: null });
    return route.fulfill({
      contentType: 'application/octet-stream',
      body: route.request().url().includes('file-out') ? `${row('line-1', 'Vienna, \u00fc')}\n${row('line-2', 'Four')}\n`
        : route.request().url().includes('file-bad') ? `${JSON.stringify({ custom_id: 'line-3', response: null, error: { message: 'Too late' } })}\n`
          : ['Capital?', '2+2?', 'Last?'].map((content, i) => JSON.stringify({ custom_id: `line-${i + 1}`, body: { messages: [{ role: 'user', content }] } })).join('\n'),
    });
  });

  await page.goto('/batch');
  const input = page.getByLabel('File with questions');
  await input.setInputFiles({ name: 'empty.txt', mimeType: 'text/plain', buffer: Buffer.from(' \n') });
  await expect(page.getByText('The file is empty.')).toBeVisible();
  await input.setInputFiles({ name: 'questions.txt', mimeType: 'text/plain', buffer: Buffer.from('Capital?\n2+2?\nLast?\n') });
  await expect(page.getByText('3 questions')).toBeVisible();
  const start = page.getByRole('button', { name: 'Start in the background' });
  await expect(start).toBeDisabled();
  await page.getByLabel('Model for the file').selectOption('near/big');
  await page.getByLabel('Instruction for all questions (optional)').fill('Be brief');
  await page.getByLabel('Give up after').selectOption('7d');
  await expect(page.getByRole('switch', { name: 'Show the files of everybody' })).toHaveCount(0);
  await start.click();

  const card = page.getByTestId('batch-batch_1');
  await expect(card.getByText('1 of 3 answered')).toBeVisible();
  await expect(card.getByText("Waiting: The model 'tiny' is not loaded")).toBeVisible();
  expect(created).toEqual({ input_file_id: 'file-in', endpoint: '/v1/chat/completions', completion_window: '7d', metadata: { name: 'questions.txt' } });
  expect(uploaded).toContain('"model":"near/big"');
  expect(uploaded).toContain('{"role":"system","content":"Be brief"}');

  jobs = [job({ status: 'expired', output_file_id: 'file-out', error_file_id: 'file-bad', request_counts: { total: 3, completed: 2, failed: 1 } })];
  await expect(card.getByText('Out of time')).toBeVisible();  // Without a reload
  await expect(card.getByText('1 without an answer')).toBeVisible();
  const downloading = page.waitForEvent('download');
  await card.getByRole('button', { name: 'Download a table of questions.txt' }).click();
  const download = await downloading;
  expect(download.suggestedFilename()).toBe('questions-answers.csv');
  expect(readFileSync(await download.path(), 'utf8')).toBe('\uFEFFid,question,answer,problem\r\n"line-1","Capital?","Vienna, \u00fc",""\r\n"line-2","2+2?","Four",""\r\n"line-3","Last?","","Too late"\r\n');

  await page.route('**/v1/batches/batch_1', (route) => { expect(route.request().method()).toBe('DELETE'); jobs = []; return json(route, { id: 'batch_1', object: 'batch', deleted: true }); });
  await card.getByRole('button', { name: 'Delete questions.txt' }).click();
  await page.getByRole('dialog').getByRole('button', { name: 'Delete' }).click();
  await expect(card).toHaveCount(0);
});

test('an admin sees and stops the files of others, and wrong lines are named', async ({ page }) => {
  await connect(page, 'admin');
  let stopped = '';
  const mine = job({ id: 'batch_2', status: 'failed', metadata: null, request_counts: { total: 0, completed: 0, failed: 0 }, errors: { data: [{ line: 7, message: 'This is not a JSON object' }] } });
  await page.route(/\/v1\/batches(\?.*)?$/, (route) => json(route, {
    object: 'list', has_more: false,
    data: route.request().url().includes('all=true')
      ? [{ ...job(), owner: { id: 'k', name: 'Ben', is_me: false } }, { ...job({ id: 'batch_3', status: 'completed', output_file_id: 'file-x' }), owner: { id: 'k', name: 'Ben', is_me: false } }] : [mine],
  }));
  await page.route('**/v1/batches/*/cancel', (route) => { stopped = route.request().url(); return json(route, job({ status: 'cancelling' })); });
  await page.goto('/batch');
  await expect(page.getByText('Line 7: This is not a JSON object')).toBeVisible();
  await page.getByRole('switch', { name: 'Show the files of everybody' }).click();
  await expect(page.getByTestId('batch-batch_3').getByText('Ben')).toBeVisible();
  await expect(page.getByTestId('batch-batch_3').getByRole('button')).toHaveCount(0);  // Only Ben can read the answers
  await page.getByRole('button', { name: 'Stop questions.txt' }).click();
  await expect.poll(() => stopped).toContain('/v1/batches/batch_1/cancel');
});
