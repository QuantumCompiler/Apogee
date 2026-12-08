import { dirname, resolve } from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'
import { expect, test } from '@playwright/test'
import type { Page } from '@playwright/test'

/**
 * The Claude mod's two surfaces (design 2a), opened from the built file at
 * their presets: the browser page in its tab frame, never the Mac window's
 * shell, the dialog a real modal that Esc cancels, the CLI's graph page in a
 * sandboxed frame, and the pane's glance with its link's token elided.
 */
const root = resolve(dirname(fileURLToPath(import.meta.url)), '..')
const built = pathToFileURL(resolve(root, '../main.html')).href

function watch(page: Page) {
  const errors: string[] = []
  page.on('console', (message) => {
    if (message.type() === 'error') errors.push(message.text())
  })
  page.on('pageerror', (error) => errors.push(error.message))
  return errors
}

test('?start=web: the page in a browser tab, its seven sections in the pane’s order, no Mac sidebar, no console error (design 2a)', async ({ page }) => {
  const errors = watch(page)
  await page.goto(`${built}?start=web&still=true`)
  await expect(page.getByRole('heading', { name: 'Apogee', level: 1 })).toBeVisible()
  await expect(page.getByText('127.0.0.1:52817/')).toBeVisible()
  await expect(page.getByRole('complementary', { name: 'Sidebar' })).toHaveCount(0)
  const sections = page.getByRole('heading', { level: 2 })
  await expect(sections).toHaveText(['Running now', 'Roles', 'Backends and models', 'Training', 'Version ledger', 'Graphs', 'Knowledge'])
  await expect(page.getByRole('button', { name: 'Promote…' }).first()).toBeVisible()
  await expect(page.getByRole('button', { name: 'Roll back…' })).toBeVisible()
  expect(errors).toEqual([])
})

test('?start=web:confirm-rollback: the dialog shows the exact command with focus on Cancel, and Esc cancels it (design 2a)', async ({ page }) => {
  await page.goto(`${built}?start=web:confirm-rollback&still=true`)
  const dialog = page.getByRole('dialog', { name: 'Roll back tuned to v1?' })
  await expect(dialog).toBeVisible()
  await expect(dialog.locator('code')).toHaveText('apogee train rollback tuned')
  await expect(dialog.getByRole('button', { name: 'Cancel' })).toBeFocused()
  await page.keyboard.press('Escape')
  await expect(dialog).toHaveCount(0)
})

test('?start=web:graph: the CLI’s own graph page in a frame sandboxed to scripts alone (design 2a)', async ({ page }) => {
  await page.goto(`${built}?start=web:graph&still=true`)
  const frame = page.locator('iframe[sandbox]')
  await expect(frame).toHaveAttribute('sandbox', 'allow-scripts')
  await expect.poll(async () => (await frame.getAttribute('srcdoc'))?.length ?? 0).toBeGreaterThan(1000)
})

test('?start=pane:glance: the glance in a Claude Code pane, Open, Copy link and Stop, its link’s token elided (design 2a)', async ({ page }) => {
  await page.goto(`${built}?start=pane:glance&still=true`)
  const pane = page.getByRole('complementary', { name: 'Apogee pane' })
  await expect(pane.getByText(/^Apogee: /)).toBeVisible()
  for (const name of ['Open', 'Copy link', 'Stop']) await expect(pane.getByRole('button', { name, exact: true })).toBeVisible()
  await expect(pane.getByText('http://127.0.0.1:52817/open?token=…')).toBeVisible()
  await expect(page.locator('body')).not.toContainText(/token=[0-9A-Za-z_-]{8,}/)
})
