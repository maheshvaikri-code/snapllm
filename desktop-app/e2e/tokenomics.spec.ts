import { expect, test } from '@playwright/test';
import AxeBuilder from '@axe-core/playwright';

const day = (back: number) => new Date(Date.UTC(2026, 0, 30 - back)).toISOString().slice(0, 10);
const row = (back: number, key: string, model: string, input: number, cached: number, output: number, cost = 0) => ({
  date: day(back), key_id: key, key_name: key === 'admin' ? 'Admin' : 'Website chatbot', model, requests: 40,
  input_tokens: input, cached_tokens: cached, output_tokens: output, total_tokens: input + output, latency_ms: 5, cost,
  team_id: null, team_name: null,
});

test('the dashboard shows what tokens cost and what own models save', async ({ page }) => {
  let rows = [
    row(9, 'admin', 'qwen3-8b', 2_000_000, 500_000, 400_000),
    row(3, 'key_1', 'qwen3-8b', 1_000_000, 500_000, 100_000),
    row(1, 'key_1', 'openrouter/large', 600_000, 0, 200_000, 6),
  ];
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok', version: '1.18.1' } }));
  await page.route('**/api/v1/usage?**', (route) => route.fulfill({
    json: { from: day(29), to: day(0), server_date: day(0), rows },
  }));

  await page.goto('/');
  const section = page.getByRole('region', { name: 'Token economics' });
  await expect(section.getByText('Tokens used').locator('..')).toContainText('4.3M');
  await expect(section.getByText('Cloud costs').locator('..')).toContainText('$6');
  await expect(section.getByText('About $18 in 30 days at this pace')).toBeVisible();
  await expect(section.getByText('Input reused').locator('..')).toContainText('28%');
  await expect(section.getByText('Answered by your own models').locator('..')).toContainText('81%');
  await expect(section.getByText('Cloud models cost $7.50 per million tokens')).toBeVisible();
  // The most expensive model first, although it has fewer tokens
  await expect(section.locator('tbody tr').first()).toContainText('openrouter/large');

  await section.getByRole('button', { name: 'Enter a price' }).click();
  await expect(section.getByRole('button', { name: 'Compare' })).toBeDisabled();
  await section.getByLabel('Tokens read').fill('2');
  await section.getByLabel('Tokens written').fill('10');
  await section.getByRole('button', { name: 'Compare' }).click();
  await expect(section.getByText('Saved by your own models').locator('..')).toContainText('$9');
  await section.getByRole('button', { name: 'By API key' }).click();
  await expect(section.locator('tbody tr').first()).toContainText('Website chatbot');

  for (const dark of [false, true]) {
    await page.evaluate((on) => document.documentElement.classList.toggle('dark', on), dark);
    await section.evaluate((element) => Promise.all(element.getAnimations({ subtree: true }).map(({ finished }) => finished)));  // Colors fade
    const { violations } = await new AxeBuilder({ page }).include('section[aria-labelledby="token-economics"]').analyze();
    expect(violations.map((v) => `${v.id}: ${v.nodes[0]?.html}`)).toEqual([]);
    if (process.env.SHOTS) await section.screenshot({ path: `${process.env.SHOTS}/tokenomics-${dark ? 'dark' : 'light'}.png` });
  }
  await page.setViewportSize({ width: 375, height: 800 });
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(375);
  if (process.env.SHOTS) await section.screenshot({ path: `${process.env.SHOTS}/tokenomics-phone.png` });

  // The price stays in this browser
  await page.reload();
  await expect(section.getByText('Saved by your own models')).toBeVisible();
  rows = [];
  await page.reload();
  await expect(page.getByRole('heading', { name: 'Dashboard' })).toBeVisible();
  await expect(section).toHaveCount(0);
});
