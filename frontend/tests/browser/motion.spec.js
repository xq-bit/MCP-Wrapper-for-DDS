import { test, expect } from '@playwright/test'
import { mockDds } from './fixture'

const navigate = (page, name) =>
  page.getByRole('navigation', { name: '主导航' }).getByRole('button', { name, exact: true }).click()
const activeAnimations = (scope) =>
  scope.evaluate(
    (el) =>
      el.getAnimations({ subtree: true }).filter((animation) => animation.playState === 'running').length,
  )

test('the complete work area moves with navigation while chrome stays fixed and drafts survive', async ({
  page,
}) => {
  await mockDds(page)
  await page.goto('/')
  await expect.poll(() => activeAnimations(page.locator('main'))).toBe(0)
  const sampleNavigation = (name) =>
    page.evaluate(async (name) => {
      const header = document.querySelector('.workspace-bar').getBoundingClientRect().toJSON()
      document.querySelector(`nav [aria-label="${name}"]`).click()
      const frames = []
      for (let i = 0; i < 12; i++) {
        await new Promise(requestAnimationFrame)
        const main = document.querySelector('main')
        const transform = getComputedStyle(main).transform
        frames.push({
          x: transform === 'none' ? 0 : new DOMMatrixReadOnly(transform).m41,
          view: main.dataset.view,
        })
      }
      return {
        frames,
        header,
        after: document.querySelector('.workspace-bar').getBoundingClientRect().toJSON(),
        count: document.querySelectorAll('main').length,
      }
    }, name)
  const forward = await sampleNavigation('IDL 构建')
  expect(forward.frames.some((frame) => frame.x > 6)).toBe(true)
  expect(forward.frames.every((frame) => frame.view === 'idl')).toBe(true)
  expect(forward.header).toEqual(forward.after)
  expect(forward.count).toBe(1)
  const editor = page.getByRole('textbox', { name: 'IDL 类型定义' })
  await editor.fill('struct RetainedDuringMotion { long id; };')
  const backward = await sampleNavigation('模型对话')
  expect(backward.frames.some((frame) => frame.x < -6)).toBe(true)
  await navigate(page, 'IDL 构建')
  await expect(editor).toContainText('RetainedDuringMotion')
  await expect(page.getByRole('heading', { name: 'IDL 构建', exact: true })).toHaveCount(1)
  await expect.poll(() => activeAnimations(page.locator('main'))).toBe(0)
})

test('titles remain complete and the communication example and brand settle, replay and respect reduced motion', async ({
  page,
}) => {
  await mockDds(page)
  await page.goto('/')
  const hero = page.getByRole('heading', { name: '让数据连接，从这里开始。', exact: true })
  await expect(hero).toBeVisible()
  await expect(hero).toHaveText(/让数据连接，\s*从这里开始。/)
  const example = page.getByRole('figure', { name: 'DDS 发布订阅通信示意' })
  await expect(example).toContainText('主题')
  await expect(example).toContainText('发布')
  await expect(example).toContainText('订阅')
  await expect.poll(() => activeAnimations(example)).toBe(0)
  await page.getByRole('button', { name: '重播 DDS 通信示意' }).click()
  await expect.poll(() => activeAnimations(example)).toBeGreaterThan(0)
  await page.getByRole('button', { name: 'DDS MCP 首页' }).hover()
  await expect.poll(() => activeAnimations(page.locator('.animated-brand'))).toBeGreaterThan(0)
  await page.emulateMedia({ reducedMotion: 'reduce' })
  await expect.poll(() => activeAnimations(example)).toBe(0)
  await expect.poll(() => activeAnimations(page.locator('.animated-brand'))).toBe(0)
  await navigate(page, '任务中心')
  await expect(page.getByRole('heading', { name: '任务中心', exact: true })).toHaveText('任务中心')
  expect(await activeAnimations(page.locator('main'))).toBe(0)
  await page.emulateMedia({ reducedMotion: 'no-preference' })
  await navigate(page, '实体操作')
  await expect.poll(() => activeAnimations(page.locator('.page-heading h1'))).toBeGreaterThan(0)
  await page.emulateMedia({ reducedMotion: 'reduce' })
  await expect.poll(() => activeAnimations(page.locator('main'))).toBe(0)
  await expect(page.getByRole('heading', { name: '实体操作', exact: true })).toHaveText('实体操作')
  await expect(page.getByRole('heading', { name: '建立通信域', exact: true })).toHaveText('建立通信域')
})

test('selection follows rapid navigation and resizing; overlays restore focus without leaving blockers', async ({
  page,
}) => {
  await mockDds(page)
  await page.goto('/')
  const travel = await page.evaluate(async () => {
    const nav = document.querySelector('nav[aria-label="主导航"]')
    const start = nav.querySelector('.selection-indicator').getBoundingClientRect().y
    const target = nav.querySelector('[aria-label="任务中心"]')
    const end = target.getBoundingClientRect().y
    target.click()
    const samples = []
    for (let i = 0; i < 18; i++) {
      await new Promise(requestAnimationFrame)
      samples.push(nav.querySelector('.selection-indicator').getBoundingClientRect().y)
    }
    return { start, end, samples }
  })
  expect(travel.samples.some((y) => y > travel.start + 3 && y < travel.end - 3)).toBe(true)
  // No wait for the preceding navigation animation to finish.
  for (const name of ['任务中心', 'IDL 构建', '实体操作', '模型对话', '实体操作']) await navigate(page, name)
  const alignment = async () =>
    page.locator('nav[aria-label="主导航"]').evaluate((nav) => {
      const marker = nav.querySelector('.selection-indicator').getBoundingClientRect()
      const selected = nav.querySelector('[aria-current="page"]').getBoundingClientRect()
      return (
        Math.abs(marker.x - selected.x) +
        Math.abs(marker.y - selected.y) +
        Math.abs(marker.width - selected.width)
      )
    })
  await expect.poll(alignment).toBeLessThan(2)
  await page.setViewportSize({ width: 390, height: 844 })
  await expect.poll(alignment).toBeLessThan(2)
  await page.getByRole('button', { name: '操作记录', exact: true }).first().click()
  await expect(page.getByRole('button', { name: '关闭操作记录' })).toBeFocused()
  await page.keyboard.press('Escape')
  await page.getByRole('button', { name: '操作记录', exact: true }).first().click()
  await expect(page.getByRole('dialog', { name: '操作记录面板' })).toHaveCount(1)
  await page.keyboard.press('Escape')
  await expect(page.locator('.drawer-backdrop')).toHaveCount(0)
  const trigger = page.getByRole('button', { name: '模型设置', exact: true })
  await trigger.click()
  await page.keyboard.press('Escape')
  await expect(page.getByRole('dialog', { name: '模型设置' })).toHaveCount(0)
  await expect(trigger).toBeFocused()
  await navigate(page, 'IDL 构建')
  await expect(page.getByRole('textbox', { name: 'IDL 类型定义' })).toBeEditable()
})

test('unchanged polling keeps task and editor DOM stable; motion can be disabled while running', async ({
  page,
}) => {
  const state = await mockDds(page)
  await page.goto('/')
  await page.locator('.signal-study').hover()
  await expect.poll(() => activeAnimations(page.locator('.signal-study'))).toBeGreaterThan(0)
  await page.emulateMedia({ reducedMotion: 'reduce' })
  await expect.poll(() => activeAnimations(page.locator('.signal-study'))).toBe(0)
  await navigate(page, '任务中心')
  await page.locator('.task-row').first().click()
  const detail = page.locator('.task-detail-body')
  await detail.evaluate((el) => {
    window.motionDetail = el
  })
  for (let i = 0; i < 2; i++) {
    await page.getByRole('button', { name: '刷新状态' }).click()
    await expect(page.getByRole('button', { name: '刷新状态' })).toBeEnabled()
  }
  expect(await detail.evaluate((el) => el === window.motionDetail)).toBe(true)
  expect(await activeAnimations(detail)).toBe(0)
  state.tasks[0].status = 'succeeded'
  state.tasks[0].progress = 100
  await page.getByRole('button', { name: '刷新状态' }).click()
  await expect(detail.locator('.progress-header')).toContainText('100')
  await expect(detail.locator('.pill')).toHaveText('成功')
  expect(await activeAnimations(detail)).toBe(0)
  await navigate(page, 'IDL 构建')
  const editor = page.getByRole('textbox', { name: 'IDL 类型定义' })
  await editor.fill('struct MotionCheck { long id; };')
  await editor.evaluate((el) => {
    window.motionEditor = el
  })
  await page.waitForResponse((response) => response.url().includes('/api/snapshot'))
  expect(await editor.evaluate((el) => el === window.motionEditor)).toBe(true)
  await expect(editor).toContainText('MotionCheck')
  await expect(editor).toBeFocused()
  expect(await activeAnimations(page.locator('main'))).toBe(0)
})

test('historical messages and unchanged polls stay still, while a new result animates once', async ({
  page,
}) => {
  const state = await mockDds(page)
  state.histories['session-1'] = [
    { id: 1, role: 'assistant', content: '已有的对话记录', created_at: '10:20:00' },
  ]
  await page.goto('/')
  await expect(page.locator('.message-row')).toHaveCount(1)
  expect(await activeAnimations(page.locator('.message-row'))).toBe(0)
  await page.evaluate(() => {
    window.messageEntrances = 0
    const original = Element.prototype.animate
    Element.prototype.animate = function (...args) {
      if (this.classList.contains('message-row')) window.messageEntrances++
      return original.apply(this, args)
    }
  })
  state.histories['session-1'].push({
    id: 2,
    role: 'assistant',
    content: '新的任务结果',
    kind: 'task_completion',
    created_at: '10:21:00',
  })
  await expect(page.locator('.message-row')).toHaveCount(2)
  await expect.poll(() => page.evaluate(() => window.messageEntrances)).toBeGreaterThan(0)
  const firstEntrance = await page.evaluate(() => window.messageEntrances)
  await page.waitForResponse((response) => response.url().includes('/history'))
  // Motion can split opacity and transform into separate native animations.
  // A repeated poll must not create any more of either.
  expect(await page.evaluate(() => window.messageEntrances)).toBe(firstEntrance)
})
