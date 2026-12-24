// Every API request is intercepted. These tests never operate on a live DDS service.
export async function mockDds(page, { empty = false } = {}) {
  const state = {
    modelSettings: {
      ok: true,
      base_url: 'https://api.siliconflow.cn/v1',
      model: 'Pro/zai-org/GLM-5.1',
      api_key_configured: true,
      api_key_source: 'environment',
      source: 'environment',
    },
    settingsFailure: false,
    requests: [],
    failAction: false,
    offline: false,
    sessions: [{ session_id: 'session-1', title: '传感器联调', message_count: 0, mcp_connected: true }],
    histories: { 'session-1': [] },
    tasks: empty
      ? []
      : [
          {
            task_id: 'task-build',
            task_operation: 'prepare_idl',
            request_id: 'req-build',
            status: 'running',
            progress: 42,
            duration_ms: 2300,
          },
          {
            task_id: 'task-read',
            task_operation: 'take_data',
            request_id: 'req-read',
            status: 'succeeded',
            progress: 100,
            duration_ms: 1300,
            result: { samples: [{ sensor_id: 1, value: 23.5 }] },
          },
          {
            task_id: 'task-failed',
            task_operation: 'prepare_idl',
            request_id: 'req-failed',
            status: 'failed',
            progress: 60,
            error: 'Invalid IDL',
          },
        ],
    snapshot: {
      dds_service: '127.0.0.1:45890',
      participants: {
        participants: empty
          ? []
          : [
              { participant_id: 1, domain_id: 80, state: 'alive' },
              { participant_id: 2, domain_id: 81, state: 'alive' },
            ],
      },
      domains: { domains: empty ? [] : [80, 81] },
      adapters: {
        adapters: empty ? [] : [{ type_name: 'SensorData', registered_participant_count: 1 }],
      },
      topics: {
        topics: empty
          ? []
          : [
              { topic_id: 1, topic_name: 'Temperature', type_name: 'SensorData' },
              { topic_id: 2, topic_name: 'DeviceStatus', type_name: 'SensorData' },
            ],
      },
      entities: { publisher_ids: empty ? [] : [1], subscriber_ids: empty ? [] : [1] },
      writers: empty
        ? []
        : [
            { writer_id: 1, publisher_id: 1, topic_id: 1 },
            { writer_id: 2, publisher_id: 1, topic_id: 2 },
          ],
      readers: empty
        ? []
        : [
            { reader_id: 1, subscriber_id: 1, topic_id: 1 },
            { reader_id: 2, subscriber_id: 1, topic_id: 2 },
          ],
    },
  }
  await page.route('**/api/**', async (route) => {
    const request = route.request()
    const path = new URL(request.url()).pathname
    const method = request.method()
    let body = {}
    if (method === 'POST' && !path.includes('/files/')) body = request.postDataJSON()
    if (method === 'POST') state.requests.push({ path, body, headers: request.headers() })
    const reply = (json, status = 200) => route.fulfill({ json, status })
    if (path.startsWith('/api/settings/model')) {
      if (state.settingsFailure) return reply({ ok: false, error: '配置目录暂时不可写' }, 400)
      if (path.endsWith('/reset')) {
        state.modelSettings = {
          ok: true,
          base_url: 'https://api.siliconflow.cn/v1',
          model: 'Pro/zai-org/GLM-5.1',
          api_key_configured: true,
          api_key_source: 'environment',
          source: 'environment',
        }
      } else if (method === 'POST') {
        state.modelSettings = {
          ...state.modelSettings,
          base_url: body.base_url,
          model: body.model,
          source: 'local',
          api_key_configured: true,
          api_key_source: body.api_key ? 'local' : state.modelSettings.api_key_source,
        }
      }
      return reply(state.modelSettings)
    }
    if (path === '/api/snapshot')
      return state.offline
        ? reply({ error: 'DDS service unavailable' }, 503)
        : reply({ ...state.snapshot, tasks: { tasks: state.tasks } })
    if (path === '/api/chat/sessions') {
      if (method === 'POST') {
        const id = `session-${state.sessions.length + 1}`
        state.sessions.push({
          session_id: id,
          title: body.title || '新对话',
          message_count: 0,
          mcp_connected: true,
        })
        state.histories[id] = []
        return reply({ ok: true, session_id: id })
      }
      return reply({ sessions: state.sessions })
    }
    if (path.startsWith('/api/chat/')) {
      const [, , , id, operation] = path.split('/')
      if (operation === 'rename') {
        state.sessions.find((session) => session.session_id === id).title = body.title
        return reply({ ok: true, title: body.title })
      }
      if (operation === 'close') {
        state.sessions = state.sessions.filter((session) => session.session_id !== id)
        return reply({ ok: true })
      }
      if (operation === 'reset') {
        state.histories[id] = []
        return reply({ ok: true })
      }
      if (operation === 'messages') {
        state.histories[id] = [
          { id: 1, role: 'user', content: body.message, created_at: '10:20:00' },
          {
            id: 2,
            role: 'assistant',
            content: '已查询域参与者，当前共有 2 个参与者。',
            kind: 'tool_result',
            created_at: '10:20:01',
            tool_call: { name: 'list_domain_participants', arguments: {} },
            tool_result: { participants: [1, 2] },
          },
          {
            id: 3,
            role: 'assistant',
            content: '后台接收任务已完成。',
            kind: 'task_completion',
            created_at: '10:20:02',
            task_id: 'task-read',
            tool_result: { samples: [{ sensor_id: 1 }] },
          },
        ]
        return reply({ history: state.histories[id] })
      }
      return reply({
        messages: state.histories[id] || [],
        model: state.modelSettings.model,
        model_base_url: state.modelSettings.base_url,
        mcp_connected: true,
      })
    }
    if (path === '/api/files/type-adapter') return reply({ dll_path: 'D:/work/TypeAdapter.dll' })
    if (path === '/api/action') {
      if (state.failAction) return reply({ error: '操作未完成：测试失败反馈' }, 400)
      if (body.action === 'take_data' && body.params.timeout_ms > 0) {
        state.tasks.push({
          task_id: 'task-new-read',
          task_operation: 'take_data',
          request_id: 'req-new-read',
          status: 'running',
          progress: 0,
        })
        return reply({ ok: true, status: 'accepted', task_id: 'task-new-read' })
      }
      return reply({ ok: true, operation: body.action, result: body.params })
    }
    if (path === '/api/idl/prepare') {
      state.tasks.push({
        task_id: 'task-new-build',
        task_operation: 'prepare_idl',
        request_id: 'req-new-build',
        status: 'queued',
        progress: 0,
      })
      return reply({ status: 'accepted', task_id: 'task-new-build' })
    }
    if (path.startsWith('/api/tasks/')) {
      const id = path.split('/')[3]
      const task = state.tasks.find((item) => item.task_id === id)
      if (path.endsWith('/cancel')) {
        task.status = 'cancelled'
        return reply({ ok: true })
      }
      return reply(task || {})
    }
    throw new Error(`Unmocked API request: ${method} ${path}`)
  })
  return state
}
