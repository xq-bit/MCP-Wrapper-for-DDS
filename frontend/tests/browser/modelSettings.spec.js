import { test, expect } from '@playwright/test'
import { mockDds } from './fixture'

test('model settings save, retain a blank key, restore defaults and protect the existing secret', async ({
  page,
}) => {
  const state = await mockDds(page)
  await page.goto('/')
  const trigger = page.getByRole('button', { name: '模型设置', exact: true })
  await trigger.click()
  const dialog = page.getByRole('dialog', { name: '模型设置', exact: true })
  await expect(dialog.getByLabel('API Key', { exact: true })).toHaveValue('')
  await expect(dialog).toContainText('API Key 已配置')
  await dialog.getByLabel('Base URL', { exact: true }).fill('https://model.example.test/v1')
  await dialog.getByLabel('模型名称', { exact: true }).fill('custom-model')
  await dialog.getByRole('button', { name: '保存设置' }).click()
  expect(state.requests.filter((r) => r.path === '/api/settings/model')).toHaveLength(0)
  await dialog.getByLabel('API Key', { exact: true }).fill('test-only-secret')
  await expect(dialog.getByLabel('API Key', { exact: true })).toHaveAttribute('type', 'password')
  await dialog.getByRole('button', { name: '显示 API Key', exact: true }).click()
  await expect(dialog.getByLabel('API Key', { exact: true })).toHaveAttribute('type', 'text')
  await dialog.getByRole('button', { name: '保存设置' }).click()
  await expect(dialog).toHaveCount(0)
  expect(state.requests.filter((r) => r.path === '/api/settings/model').at(-1).body).toEqual({
    base_url: 'https://model.example.test/v1',
    model: 'custom-model',
    api_key: 'test-only-secret',
  })
  await expect(page.locator('.session-bottom strong')).toHaveText('custom-model')
  await expect(trigger).toBeFocused()
  await trigger.click()
  await expect(dialog.getByLabel('API Key', { exact: true })).toHaveValue('')
  await dialog.getByLabel('模型名称', { exact: true }).fill('second-model')
  await dialog.getByRole('button', { name: '保存设置' }).click()
  await expect(dialog).toHaveCount(0)
  expect(state.requests.filter((r) => r.path === '/api/settings/model').at(-1).body.api_key).toBe('')
  await trigger.click()
  await dialog.getByRole('button', { name: '恢复环境配置' }).click()
  await expect(dialog).toHaveCount(0)
  await expect(page.locator('.session-bottom strong')).toHaveText('Pro/zai-org/GLM-5.1')
  await page.getByRole('button', { name: '操作记录', exact: true }).first().click()
  for (const detail of await page.locator('.activity-detail summary').all()) await detail.click()
  await expect(page.locator('.activity-drawer')).not.toContainText('test-only-secret')
  expect(await page.evaluate(() => JSON.stringify(localStorage))).not.toContain('test-only-secret')
})

test('settings remain usable on a phone and report load/save failures without losing inputs', async ({
  page,
}) => {
  const state = await mockDds(page)
  state.settingsFailure = true
  await page.setViewportSize({ width: 390, height: 844 })
  await page.goto('/')
  await page.getByRole('button', { name: '模型设置', exact: true }).click()
  const dialog = page.getByRole('dialog', { name: '模型设置', exact: true })
  await expect(dialog.getByRole('alert')).toContainText('无法读取模型配置')
  state.settingsFailure = false
  await dialog.getByRole('button', { name: '重新读取' }).click()
  await dialog.getByLabel('模型名称', { exact: true }).fill('not-lost')
  state.settingsFailure = true
  await dialog.getByRole('button', { name: '保存设置' }).click()
  await expect(dialog.getByRole('alert')).toContainText('配置目录暂时不可写')
  await expect(dialog.getByLabel('模型名称', { exact: true })).toHaveValue('not-lost')
  expect(await dialog.evaluate((element) => element.scrollWidth <= element.clientWidth)).toBe(true)
  await expect(dialog.getByRole('button', { name: '保存设置' })).toBeInViewport()
  await page.keyboard.press('Escape')
  await expect(dialog).toHaveCount(0)
  await expect(page.getByRole('button', { name: '模型设置', exact: true })).toBeFocused()
})
