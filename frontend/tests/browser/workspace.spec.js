import { test, expect } from '@playwright/test'
import { mockDds } from './fixture'

const navigate = (page, name) =>
  page.getByRole('navigation', { name: '主导航' }).getByRole('button', { name, exact: true }).click()
const editCode = async (page, name, value) => {
  const editor = page.getByRole('textbox', { name, exact: true })
  await editor.click()
  await editor.press('ControlOrMeta+a')
  await editor.fill(value)
}

test('all pages fit desktop, laptop, tablet and phone; chat input remains visible', async ({ page }) => {
  await mockDds(page, { empty: true })
  const errors = []
  page.on('pageerror', (error) => errors.push(error.message))
  await page.goto('/')
  for (const viewport of [
    { width: 1440, height: 960 },
    { width: 1366, height: 768 },
    { width: 820, height: 900 },
    { width: 390, height: 844 },
  ]) {
    await page.setViewportSize(viewport)
    for (const name of ['模型对话', '运行总览', 'IDL 构建', '任务中心', '实体操作']) {
      await navigate(page, name)
      await expect(page.locator('main')).toBeVisible()
      expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(
        viewport.width,
      )
      if (name === '模型对话') {
        const box = await page.getByRole('textbox', { name: '对话消息' }).boundingBox()
        expect(box.y + box.height).toBeLessThan(viewport.height - (viewport.width <= 700 ? 63 : 30))
        await expect(page.getByRole('button', { name: '发送消息' })).toBeInViewport()
      }
      if (name === '运行总览') {
        await expect(page.locator('.graph-placeholder')).toBeVisible()
        await expect(page.locator('.force-graph')).toHaveCount(0)
      }
    }
  }
  expect(errors).toEqual([])
})

test('resource configuration, DLL upload, all cleanup operations, and data transport are retained', async ({
  page,
}) => {
  const state = await mockDds(page)
  await page.goto('/')
  await navigate(page, '实体操作')
  const clickAction = async (name, action, expected) => {
    const count = state.requests.length
    const button = page.getByRole('main').getByRole('button', { name, exact: true })
    await button.click()
    await expect
      .poll(() => state.requests.slice(count).find((request) => request.body?.action === action)?.body.params)
      .toEqual(expected)
    await expect(button).toBeEnabled()
  }
  await clickAction('创建参与者', 'create_domain_participant', { domain_id: 80 })
  await page
    .locator('.setup-steps')
    .getByRole('button', { name: /类型适配器/ })
    .click()
  await page.locator('input[type=file]').setInputFiles({
    name: 'Sensor.dll',
    mimeType: 'application/octet-stream',
    buffer: Buffer.from('fixture'),
  })
  await expect(page.getByLabel('适配器路径')).toHaveValue('D:/work/TypeAdapter.dll')
  await clickAction('加载 DLL', 'load_type_adapter', { dll_path: 'D:/work/TypeAdapter.dll' })
  await clickAction('注册类型', 'register_type_adapter', { type_name: 'VisualSensor', participant_id: 1 })
  await page.locator('.setup-steps').getByRole('button', { name: /03/ }).click()
  await clickAction('创建 Topic', 'create_topic', {
    participant_id: 1,
    type_name: 'VisualSensor',
    topic_name: 'VISUAL_SENSOR',
  })
  await page
    .locator('.setup-steps')
    .getByRole('button', { name: /发布与订阅端点/ })
    .click()
  await clickAction('Publisher', 'create_publisher', { participant_id: 1 })
  await clickAction('Subscriber', 'create_subscriber', { participant_id: 1 })
  await clickAction('创建 DataWriter', 'create_datawriter', { publisher_id: 1, topic_id: 1 })
  await clickAction('创建 DataReader', 'create_datareader', { subscriber_id: 1, topic_id: 1 })
  await page.getByRole('button', { name: '资源回收', exact: true }).click()
  for (const [name, action, key] of [
    ['Reader', 'delete_datareader', 'reader_id'],
    ['Writer', 'delete_datawriter', 'writer_id'],
    ['Subscriber', 'delete_subscriber', 'subscriber_id'],
    ['Publisher', 'delete_publisher', 'publisher_id'],
    ['Topic', 'delete_topic', 'topic_id'],
    ['Participant', 'delete_domain_participant', 'participant_id'],
  ]) {
    await clickAction(`删除 ${name}`, action, { [key]: 1 })
  }
  await clickAction('卸载 Adapter', 'unload_type_adapter', { type_name: 'VisualSensor' })
  await page.getByRole('button', { name: '数据收发', exact: true }).click()
  await editCode(page, '发布 JSON 样本', '{"sensor_id":7,"value":12.5}')
  await clickAction('发布数据', 'publish_data', { writer_id: 1, data: { sensor_id: 7, value: 12.5 } })
  await page.getByLabel('等待时间').fill('0')
  await clickAction('开始接收', 'take_data', { reader_id: 1, timeout_ms: 0 })
  await page.getByLabel('等待时间').fill('5000')
  await page.getByRole('button', { name: '开始接收', exact: true }).click()
  await expect(page.locator('.page-heading h1')).toHaveText('任务中心')
  await expect(page.locator('.task-detail')).toContainText('task-new-read')
  await page.getByRole('button', { name: '操作记录', exact: true }).first().click()
  await expect(page.locator('.activity-drawer')).toContainText('接收数据')
  await page.locator('.activity-detail summary').first().click()
  await expect(page.locator('.activity-detail pre').first()).toContainText('task-new-read')
})

test('IDL editor preserves source, restores example and submits a background build', async ({ page }) => {
  const state = await mockDds(page)
  await page.goto('/')
  await navigate(page, 'IDL 构建')
  const source = 'struct TestSensor {\n  long sensor_id; //@key\n  double value;\n};'
  await editCode(page, 'IDL 类型定义', source)
  await navigate(page, '模型对话')
  await navigate(page, 'IDL 构建')
  await expect(page.getByRole('textbox', { name: 'IDL 类型定义' })).toContainText('TestSensor')
  await page.getByRole('button', { name: '恢复示例' }).click()
  await expect(page.getByRole('textbox', { name: 'IDL 类型定义' })).toContainText('VisualSensor')
  await editCode(page, 'IDL 类型定义', source)
  await page.getByRole('button', { name: '生成 TypeAdapter', exact: true }).click()
  await expect
    .poll(() => state.requests.find((request) => request.path === '/api/idl/prepare')?.body)
    .toEqual({ idl_text: source })
  await expect(page.locator('.task-detail')).toContainText('task-new-build')
})

test('task filtering, progress, raw results and cancellation remain accessible', async ({ page }) => {
  const state = await mockDds(page)
  await page.goto('/')
  await page.locator('.task-shortcut').click()
  await expect(page.locator('.task-row')).toHaveCount(3)
  await page.getByRole('button', { name: /^进行中/ }).click()
  await expect(page.locator('.task-row')).toHaveCount(1)
  await page.locator('.task-row').click()
  await expect(page.locator('.progress-header')).toContainText('42')
  await page.getByRole('button', { name: '取消任务', exact: true }).click()
  await expect.poll(() => state.tasks[0].status).toBe('cancelled')
  await expect(page.locator('.task-detail')).toContainText('已取消')
  await page.getByRole('button', { name: /^已结束/ }).click()
  await page.getByRole('textbox', { name: '搜索任务' }).fill('req-read')
  await expect(page.locator('.task-row')).toHaveCount(1)
  await page.locator('.task-row').click()
  await expect(page.locator('.task-detail pre')).toContainText('23.5')
})

test('conversations support create, rename, switch, close, reset, tool traces and task results', async ({
  page,
}) => {
  const state = await mockDds(page)
  await page.goto('/')
  await page.getByRole('textbox', { name: '对话消息' }).fill('查询域参与者')
  await page.getByRole('button', { name: '发送消息' }).click()
  await expect(page.locator('.tool-trace')).toHaveCount(2)
  await page.locator('.tool-trace summary').first().click()
  await expect(page.locator('.tool-trace pre').first()).toContainText('participants')
  await page.locator('.tool-trace summary').last().click()
  await expect(page.locator('.tool-trace pre').last()).toContainText('samples')
  await page.getByRole('button', { name: '新建对话', exact: true }).first().click()
  await expect(page.locator('.conversation-entry')).toHaveCount(2)
  await page.getByRole('button', { name: '重命名 新对话', exact: true }).click()
  await page.getByRole('textbox', { name: '对话名称' }).fill('发送端')
  await page.getByRole('textbox', { name: '对话名称' }).press('Enter')
  await expect(page.locator('.chat-heading h1')).toHaveText('发送端')
  await page.locator('.conversation-select').filter({ hasText: '传感器联调' }).click()
  await expect(page.locator('.message-row')).toHaveCount(3)
  await page.getByRole('button', { name: '关闭 发送端', exact: true }).click()
  await expect(page.locator('.conversation-entry')).toHaveCount(1)
  await page.getByRole('button', { name: '清空对话', exact: true }).click()
  await expect(page.locator('.message-row')).toHaveCount(0)
  await expect(page.locator('.quick-prompts button')).toHaveCount(4)
  await page.locator('.quick-prompts button').first().click()
  await expect
    .poll(() => state.requests.filter((request) => request.path.endsWith('/messages')).length)
    .toBe(2)
})

test('API failure feedback and offline service state are visible outside the activity panel', async ({
  page,
}) => {
  const state = await mockDds(page)
  await page.goto('/')
  state.failAction = true
  await navigate(page, '实体操作')
  await page.getByRole('button', { name: '创建参与者', exact: true }).click()
  await expect(page.getByRole('status')).toContainText('创建 Participant失败')
  await page.getByRole('status').getByRole('button').first().click()
  await page.locator('.activity-detail summary').first().click()
  await expect(page.locator('.activity-detail pre').first()).toContainText('测试失败反馈')
  await page.getByRole('button', { name: '关闭操作记录' }).click()
  state.offline = true
  await page.getByRole('button', { name: '刷新状态' }).click()
  await expect(page.locator('.runtime-menu summary')).toContainText('连接中断')
})

test('entity workspace remembers the current operation and activity dialog supports keyboard navigation', async ({
  page,
}) => {
  await mockDds(page)
  await page.goto('/')
  await navigate(page, '实体操作')
  await page
    .locator('.setup-steps')
    .getByRole('button', { name: /类型适配器/ })
    .click()
  await page.getByLabel('适配器路径').fill('D:/local/Sensor.dll')
  await page.getByRole('button', { name: '数据收发', exact: true }).click()
  await navigate(page, '运行总览')
  await navigate(page, '实体操作')
  await expect(page.locator('.data-workspace')).toBeVisible()
  await page.getByRole('button', { name: '资源配置', exact: true }).click()
  await expect(page.getByLabel('适配器路径')).toHaveValue('D:/local/Sensor.dll')
  await page.getByRole('button', { name: '加载 DLL', exact: true }).click()
  const trigger = page.getByRole('button', { name: '操作记录', exact: true }).first()
  await trigger.click()
  const dialog = page.getByRole('dialog', { name: '操作记录面板' })
  await expect(dialog.getByRole('button', { name: '关闭操作记录' })).toBeFocused()
  await page.keyboard.press('Tab')
  await expect(dialog.locator('summary').last()).toBeFocused()
  await page.keyboard.press('Tab')
  await expect(dialog.getByRole('button', { name: '清空', exact: true })).toBeFocused()
  await page.keyboard.press('Shift+Tab')
  await expect(dialog.locator('summary').last()).toBeFocused()
  await page.keyboard.press('Escape')
  await expect(dialog).toHaveCount(0)
  await expect(trigger).toBeFocused()
})

test('populated topology supports selection, pinning, elastic dragging and participant switching', async ({
  page,
}) => {
  const state = await mockDds(page)
  await page.goto('/')
  await navigate(page, '运行总览')
  await expect(page.locator('.physics-status')).toHaveText('布局已稳定', { timeout: 15000 })
  const point = (id) =>
    page.evaluate((id) => {
      const canvas = document.querySelector('.force-graph')
      const p = canvas._cyreg.cy.getElementById(id).renderedPosition()
      const box = canvas.getBoundingClientRect()
      return { x: box.x + p.x, y: box.y + p.y }
    }, id)
  const participant = await point('participant:1')
  await page.mouse.click(participant.x, participant.y)
  await expect(page.locator('.node-inspector')).toContainText('Participant #1')
  await page.getByRole('button', { name: '固定此节点', exact: true }).click()
  await page.getByRole('button', { name: '关闭节点信息' }).click()
  await page.getByRole('button', { name: '适应画布', exact: true }).click()
  const getPosition = (id) =>
    page.evaluate(
      (id) => ({ ...document.querySelector('.force-graph')._cyreg.cy.getElementById(id).position() }),
      id,
    )
  const pinned = await getPosition('participant:1')
  const writer = await point('writer:1')
  const neighborBefore = await getPosition('publisher:1')
  await page.mouse.move(writer.x, writer.y)
  await page.mouse.down()
  await page.mouse.move(writer.x + 90, writer.y + 40, { steps: 12 })
  await expect
    .poll(async () => {
      const p = await getPosition('publisher:1')
      return Math.hypot(p.x - neighborBefore.x, p.y - neighborBefore.y)
    })
    .toBeGreaterThan(3)
  await page.mouse.up()
  expect(await getPosition('participant:1')).toEqual(pinned)
  await page.getByRole('button', { name: '弹性开启', exact: true }).click()
  const positions = await page.evaluate(() =>
    document
      .querySelector('.force-graph')
      ._cyreg.cy.nodes()
      .map((n) => ({ ...n.position() })),
  )
  state.snapshot.participants.participants[0].state = 'updated'
  await page.getByRole('button', { name: '刷新状态' }).click()
  await expect(page.getByRole('button', { name: '刷新状态' })).toBeEnabled()
  expect(
    await page.evaluate(() =>
      document
        .querySelector('.force-graph')
        ._cyreg.cy.nodes()
        .map((n) => ({ ...n.position() })),
    ),
  ).toEqual(positions)
  await page.getByRole('combobox', { name: '选择观察的参与者' }).selectOption('2')
  await expect
    .poll(() =>
      page.evaluate(() =>
        document.querySelector('.force-graph')._cyreg.cy.nodes('[kind="participant"]').id(),
      ),
    )
    .toBe('participant:2')
  await page.getByRole('button', { name: '重新布局', exact: true }).click()
  expect(
    await page.evaluate(() => document.querySelector('.force-graph')._cyreg.cy.nodes('.pinned').length),
  ).toBe(0)
})
