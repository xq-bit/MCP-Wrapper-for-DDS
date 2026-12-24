<script setup>
/*
 * DDS MCP 可视化控制台
 *
 * 页面只维护表单、选中项和操作日志等 UI 状态。Participant、Topic、端点、
 * Adapter 和异步任务的真实状态都通过 web_api.py 从 DDSService 重新查询。
 */
import {
  computed,
  defineAsyncComponent,
  watch,
  nextTick,
  onBeforeUnmount,
  onMounted,
  reactive,
  ref,
} from 'vue'
import DdsForceGraph from './components/DdsForceGraph.vue'
import DdsLivePanel from './components/DdsLivePanel.vue'
import ResourceMonitor from './components/ResourceMonitor.vue'
import UiIcon from './components/UiIcon.vue'
const CodeEditor = defineAsyncComponent(() => import('./components/CodeEditor.vue'))
import EntityWorkbench from './components/EntityWorkbench.vue'
import ModelSettingsDialog from './components/ModelSettingsDialog.vue'
import SelectionIndicator from './components/SelectionIndicator.vue'
import SignalStudy from './components/SignalStudy.vue'
import PageViewport from './components/PageViewport.vue'
import KineticText from './components/KineticText.vue'
import AnimatedBrand from './components/AnimatedBrand.vue'
import { vReveal, vFeedback } from './motion.js'
import { sampleForType } from './schemaDefaults.js'

// 页面导航和用于快速演示的默认 IDL；它们不代表后端已有资源。
const views = [
  { id: 'chat', label: '模型对话', icon: 'chat', subtitle: '从意图到执行，让对话连接你的 DDS 资源。' },
  { id: 'overview', label: '运行总览', icon: 'network', subtitle: '查看资源关系与运行状态。' },
  { id: 'idl', label: 'IDL 构建', icon: 'code', subtitle: '定义数据结构，生成可用的数据类型。' },
  { id: 'tasks', label: '任务中心', icon: 'tasks', subtitle: '追踪后台执行，查看进度与最终结果。' },
  { id: 'entities', label: '实体操作', icon: 'layers', subtitle: '配置通信资源，管理数据流与生命周期。' },
]

const sampleIdl = `struct VisualSensor {
    long sensor_id; //@key
    double value;
    string name;
};`

// 页面级状态：定时器句柄和 refreshing 标志用于防止刷新请求重叠。
const activeView = ref('chat')
const brandMark = ref(null)
const currentView = computed(() => views.find((view) => view.id === activeView.value))
const showActivity = ref(false)
const showModelSettings = ref(false)
const sessionsOpen = ref(false)
const entityTab = ref('setup')
const entityStep = ref('participant')
const activityPanel = ref(null)
let activityTrigger = null
watch(showActivity, async (open) => {
  if (open) activityTrigger = document.activeElement
  await nextTick()
  if (open) activityPanel.value?.querySelector('[aria-label="关闭操作记录"]')?.focus()
  else if (activityTrigger?.isConnected) activityTrigger.focus()
})
function trapActivityFocus(event) {
  const items = [...activityPanel.value.querySelectorAll('button:not(:disabled), summary')]
  const first = items[0]
  const last = items.at(-1)
  if (event.shiftKey && document.activeElement === first) {
    event.preventDefault()
    last?.focus()
  } else if (!event.shiftKey && document.activeElement === last) {
    event.preventDefault()
    first?.focus()
  }
}
const noticeItem = ref(null)
const taskFilter = ref('all')
const taskSearch = ref('')
const snapshot = ref(null)
const loading = ref(false)
const adapterUploadBusy = ref(false)
const adapterFileName = ref('')
const connected = ref(false)
const lastRefresh = ref('尚未刷新')
const selectedParticipant = ref(1)
const selectedTaskId = ref('')
const taskDetail = ref(null)
const activities = ref([])
function closePanels() {
  showActivity.value = false
  sessionsOpen.value = false
}
function enablePanelInteraction(element) {
  element.inert = false
}
function disablePanelInteraction(element) {
  element.inert = true
}
function clearActivities() {
  activities.value = []
  noticeItem.value = null
}
function modelSettingsSaved(config, reset) {
  chatMeta.value = { ...chatMeta.value, model: config.model, model_base_url: config.base_url }
  addActivity(reset ? '已恢复环境配置' : '模型设置已保存', config)
}
let refreshTimer = null
let chatTimer = null
let refreshing = false

const chatMessages = ref([])
const chatInput = ref('')
const chatInputElement = ref(null)
const chatSessions = ref([])
const activeChatId = ref('')
const chatHistoryReady = ref(false)
watch(
  activeChatId,
  () => {
    chatHistoryReady.value = false
  },
  { flush: 'sync' },
)
const renamingChatId = ref('')
const renameTitle = ref('')
const chatBusy = reactive({})
const chatSending = computed(() => Boolean(chatBusy[activeChatId.value]))
const activeChat = computed(() => chatSessions.value.find((item) => item.session_id === activeChatId.value))
const chatMeta = ref({ model: 'Pro/zai-org/GLM-5.1', mcp_connected: false })
const chatScroller = ref(null)
const quickPrompts = [
  '查询当前有哪些域参与者',
  '查询当前已接入的数据类型',
  '列出当前异步任务',
  '在 DDS 域 80 创建一个域参与者',
]

const idlForm = reactive({ idl_text: sampleIdl })
const forms = reactive({
  participant: { domain_id: 80 },
  adapter: { type_name: '' },
  topic: { participant_id: 1, type_name: '', topic_name: 'VISUAL_SENSOR' },
  endpoint: {
    participant_id: 1,
    publisher_id: 1,
    subscriber_id: 1,
    topic_name: '',
    topic_id: 1,
    writer_id: 1,
    reader_id: 1,
  },
  publish: {
    writer_id: 1,
    json: '{}',
  },
  take: { reader_id: 1, timeout_ms: 30000 },
})

// DDSService 的部分查询使用统一 envelope，部分直接返回 payload。这里仅在展示层
// 解开 result，不改写后端事实和错误字段。
const unwrap = (value) => value?.result ?? value ?? {}
const participants = computed(() => unwrap(snapshot.value?.participants).participants ?? [])
const domains = computed(() => unwrap(snapshot.value?.domains).domains ?? [])
const adapters = computed(() => snapshot.value?.adapters?.adapters ?? [])
const tasks = computed(() => snapshot.value?.tasks?.tasks ?? [])
const topics = computed(() => unwrap(snapshot.value?.topics).topics ?? [])
const writers = computed(() => snapshot.value?.writers ?? [])
const readers = computed(() => snapshot.value?.readers ?? [])
const publishers = computed(() => snapshot.value?.publishers ?? [])
const subscribers = computed(() => snapshot.value?.subscribers ?? [])
const resourceMetrics = computed(() => snapshot.value?.metrics ?? {})
const lastAutoPublishSample = ref('')

function writerTypeName(writerId) {
  const writer = writers.value.find((item) => Number(item.writer_id) === Number(writerId))
  if (!writer) return ''
  if (writer.type_name) return writer.type_name
  return topics.value.find((topic) => Number(topic.topic_id) === Number(writer.topic_id))?.type_name ?? ''
}

function refreshPublishTemplate() {
  const sample = sampleForType(adapters.value, writerTypeName(forms.publish.writer_id))
  if (!sample) return
  // 仅在内容为空或仍是上一次自动生成的模板时更新，避免覆盖用户手工编辑的数据。
  if (!forms.publish.json.trim() || forms.publish.json === lastAutoPublishSample.value || forms.publish.json === '{}') {
    forms.publish.json = sample
  }
  lastAutoPublishSample.value = sample
}

watch([writers, topics, adapters, () => forms.publish.writer_id], refreshPublishTemplate, { immediate: true })
const entityEnvelope = computed(() => unwrap(snapshot.value?.entities))
const entities = computed(() => entityEnvelope.value.entities ?? entityEnvelope.value)
const selectedParticipantRecord = computed(
  () => participants.value.find((item) => item.participant_id === Number(selectedParticipant.value)) ?? null,
)
const activeTasks = computed(() => tasks.value.filter((task) => ['queued', 'running'].includes(task.status)))
const completedTasks = computed(() =>
  tasks.value.filter((task) => ['succeeded', 'failed', 'cancelled'].includes(task.status)),
)
const filteredTasks = computed(() =>
  tasks.value.filter((task) => {
    const matchesStatus =
      taskFilter.value === 'all' ||
      (taskFilter.value === 'active'
        ? ['queued', 'running'].includes(task.status)
        : ['succeeded', 'failed', 'cancelled'].includes(task.status))
    return (
      matchesStatus &&
      `${task.task_id} ${task.task_operation} ${task.request_id}`
        .toLowerCase()
        .includes(taskSearch.value.toLowerCase())
    )
  }),
)
const selectedTask = computed(() => {
  if (taskDetail.value?.task_id === selectedTaskId.value) return taskDetail.value
  return tasks.value.find((task) => task.task_id === selectedTaskId.value) ?? null
})

function timestamp() {
  // 所有页面活动使用本地 24 小时时间，后端日志仍保留自己的完整时间戳。
  return new Intl.DateTimeFormat('zh-CN', {
    hour: '2-digit',
    minute: '2-digit',
    second: '2-digit',
    hour12: false,
  }).format(new Date())
}

function addActivity(title, response, tone = 'normal') {
  // 活动列表只保留最近 30 条，避免长时间演示造成页面状态无限增长。
  activities.value.unshift({
    id: `${Date.now()}-${Math.random()}`,
    time: timestamp(),
    title,
    tone: response?.ok === false ? 'danger' : tone,
    response,
  })
  activities.value = activities.value.slice(0, 30)
  noticeItem.value = activities.value[0]
}

function absorbResult(response) {
  // 把后端真实返回的句柄带入下一步表单，减少演示时手工复制；它们仍不是
  // 前端注册表，刷新后的资源事实始终来自 DDSService 查询。
  const value = response?.result ?? response ?? {}
  const mappings = [
    ['participant_id', forms.endpoint, 'participant_id'],
    ['participant_id', forms.adapter, 'participant_id'],
    ['participant_id', forms.topic, 'participant_id'],
    ['topic_id', forms.endpoint, 'topic_id'],
    ['publisher_id', forms.endpoint, 'publisher_id'],
    ['subscriber_id', forms.endpoint, 'subscriber_id'],
    ['writer_id', forms.endpoint, 'writer_id'],
    ['writer_id', forms.publish, 'writer_id'],
    ['reader_id', forms.endpoint, 'reader_id'],
    ['reader_id', forms.take, 'reader_id'],
  ]
  for (const [source, target, field] of mappings) {
    if (Number.isInteger(value[source]) && value[source] > 0) target[field] = value[source]
  }
  if (typeof value.type_name === 'string') {
    forms.adapter.type_name = value.type_name
    forms.topic.type_name = value.type_name
  }
  if (typeof value.topic_name === 'string') forms.endpoint.topic_name = value.topic_name
  if (typeof value.dll_path === 'string') forms.adapter.dll_path = value.dll_path
  if (Number.isInteger(value.participant_id) && value.participant_id > 0) {
    selectedParticipant.value = value.participant_id
  }
}

async function api(path, options = {}) {
  // 集中处理 JSON 编解码和 HTTP 错误，其余页面函数只关注业务动作。
  const response = await fetch(path, {
    headers: { 'Content-Type': 'application/json', ...(options.headers ?? {}) },
    ...options,
  })
  const body = await response.json().catch(() => ({ ok: false, error: 'HTTP 响应不是 JSON' }))
  if (!response.ok) throw new Error(body.error || `HTTP ${response.status}`)
  return body
}

async function refresh({ quiet = false } = {}) {
  // 快照始终从后端重新读取；quiet 模式供定时轮询使用，避免按钮闪烁。
  if (refreshing) return
  refreshing = true
  if (!quiet) loading.value = true
  try {
    const participant = Number(selectedParticipant.value)
    snapshot.value = await api(`/api/snapshot?participant_id=${participant}`)
    connected.value = true
    lastRefresh.value = timestamp()
    if (selectedTaskId.value) await loadTask(selectedTaskId.value, true)
  } catch (error) {
    connected.value = false
    if (!quiet) addActivity('刷新运行状态失败', { ok: false, error: error.message })
  } finally {
    refreshing = false
    loading.value = false
  }
}

async function loadTask(taskId, quiet = false) {
  // 读取一个任务的权威状态，并吸收其中已经生成的类型名和 DLL 路径。
  selectedTaskId.value = taskId
  try {
    taskDetail.value = await api(`/api/tasks/${encodeURIComponent(taskId)}`)
    absorbResult(taskDetail.value)
  } catch (error) {
    if (!quiet) addActivity(`查询 ${taskId} 失败`, { ok: false, error: error.message })
  }
}

async function submitIdl() {
  // IDL 生成可能耗时，接口只提交任务，任务详情由任务中心继续轮询。
  loading.value = true
  try {
    const result = await api('/api/idl/prepare', {
      method: 'POST',
      body: JSON.stringify(idlForm),
    })
    addActivity('IDL 构建任务已提交', result, 'accent')
    if (result.task_id) {
      selectedTaskId.value = result.task_id
      activeView.value = 'tasks'
    }
    await refresh({ quiet: true })
  } catch (error) {
    addActivity('IDL 提交失败', { ok: false, error: error.message })
  } finally {
    loading.value = false
  }
}

async function cancelTask(taskId) {
  // 取消是协作式请求；最终状态仍需通过后续 refresh 从后端确认。
  try {
    const result = await api(`/api/tasks/${encodeURIComponent(taskId)}/cancel`, {
      method: 'POST',
      body: '{}',
    })
    addActivity(`取消任务 ${taskId}`, result)
    await refresh({ quiet: true })
  } catch (error) {
    addActivity(`取消任务 ${taskId} 失败`, { ok: false, error: error.message })
  }
}

async function runAction(action, params, title) {
  // 所有实体按钮共用白名单 action 入口，浏览器不能发送任意后端命令。
  loading.value = true
  try {
    const result = await api('/api/action', {
      method: 'POST',
      body: JSON.stringify({ action, params }),
    })
    addActivity(title, result, result.status === 'accepted' ? 'accent' : 'normal')
    absorbResult(result)
    if (result.task_id) {
      selectedTaskId.value = result.task_id
      activeView.value = 'tasks'
    }
    await refresh({ quiet: true })
  } catch (error) {
    addActivity(`${title}失败`, { ok: false, error: error.message })
  } finally {
    loading.value = false
  }
}

async function uploadAdapterFile(event) {
  // 浏览器不会暴露本地绝对路径，因此先把所选 DLL 上传到后端受控的 work 目录。
  const input = event.target
  const file = input.files?.[0]
  input.value = ''
  if (!file) return
  if (!file.name.toLowerCase().endsWith('.dll')) {
    addActivity('选择数据类型失败', { ok: false, error: '请选择 .dll 文件' })
    return
  }
  adapterUploadBusy.value = true
  adapterFileName.value = file.name
  try {
    const result = await api('/api/files/type-adapter', {
      method: 'POST',
      headers: {
        'Content-Type': 'application/octet-stream',
        'X-File-Name': encodeURIComponent(file.name),
      },
      body: file,
    })
    forms.adapter.dll_path = result.dll_path
    addActivity('本地 DLL 已准备', result)
  } catch (error) {
    adapterFileName.value = ''
    addActivity('上传数据类型失败', { ok: false, error: error.message })
  } finally {
    adapterUploadBusy.value = false
  }
}

function publish() {
  // 在浏览器侧先拒绝非法 JSON；字段和 IDL 类型仍由适配器权威校验。
  try {
    const data = JSON.parse(forms.publish.json)
    runAction('publish_data', { writer_id: Number(forms.publish.writer_id), data }, '发布样本')
  } catch (error) {
    addActivity('发布样本失败', { ok: false, error: `JSON 格式错误：${error.message}` })
  }
}

function useParticipant(id) {
  // 同步各表单的 Participant 上下文，便于沿同一资源树继续创建实体。
  selectedParticipant.value = id
  forms.adapter.participant_id = id
  forms.topic.participant_id = id
  forms.endpoint.participant_id = id
  refresh()
}

function statusLabel(status) {
  // 后端状态值保持英文协议常量，页面在最后一步映射为中文标签。
  return (
    {
      queued: '排队中',
      running: '执行中',
      succeeded: '成功',
      failed: '失败',
      cancelled: '已取消',
      accepted: '已受理',
    }[status] ??
    status ??
    '未知'
  )
}

function operationLabel(operation) {
  return (
    { prepare_idl: '生成数据类型', take_data: '接收数据', take_data_async: '异步接收数据' }[operation] ||
    operation
  )
}

function pretty(value) {
  // 原始工具轨迹与任务详情采用稳定缩进，方便演示时检查协议事实。
  return JSON.stringify(value ?? {}, null, 2)
}

async function scrollChat() {
  // 等 Vue 刷新 DOM 后再滚动，否则新消息高度尚未计算。
  await nextTick()
  if (chatScroller.value) chatScroller.value.scrollTop = chatScroller.value.scrollHeight
}

function resizeChatInput(element = chatInputElement.value) {
  // 输入框初始保持单行；Shift+Enter 或自动换行后按内容增高，最高 120px。
  if (!element) return
  element.style.height = '42px'
  element.style.height = `${Math.min(120, Math.max(42, element.scrollHeight))}px`
}

async function loadChatHistory(quiet = true) {
  // 轮询当前会话历史，同时防止切换会话后的旧响应覆盖新页面。
  const sessionId = activeChatId.value
  if (!sessionId) return
  try {
    const result = await api(`/api/chat/${encodeURIComponent(sessionId)}/history`)
    if (sessionId !== activeChatId.value) return
    const oldLastId = chatMessages.value.at(-1)?.id
    chatMessages.value = result.messages ?? []
    chatMeta.value = result
    if (chatMessages.value.at(-1)?.id !== oldLastId) await scrollChat()
    await nextTick()
    if (sessionId === activeChatId.value) chatHistoryReady.value = true
  } catch (error) {
    if (!quiet) addActivity('读取对话历史失败', { ok: false, error: error.message })
  }
}

async function loadChatSessions() {
  // 首次没有会话时自动创建一个；以后只恢复服务端仍存在的会话。
  try {
    const result = await api('/api/chat/sessions')
    chatSessions.value = result.sessions ?? []
    if (!chatSessions.value.length) {
      await createChat('接收端对话')
      return
    }
    if (!chatSessions.value.some((item) => item.session_id === activeChatId.value)) {
      activeChatId.value = chatSessions.value[0].session_id
    }
    await loadChatHistory(false)
  } catch (error) {
    addActivity('读取对话列表失败', { ok: false, error: error.message })
  }
}

async function createChat(title = '') {
  // 每个 Web 会话拥有独立模型上下文和 MCP stdio 连接，但共享 DDSService。
  try {
    const result = await api('/api/chat/sessions', {
      method: 'POST',
      body: JSON.stringify({ title }),
    })
    if (result.ok === false) throw new Error(result.error)
    activeChatId.value = result.session_id
    chatMessages.value = []
    await loadChatSessions()
  } catch (error) {
    addActivity('创建对话失败', { ok: false, error: error.message })
  }
}

async function switchChat(sessionId) {
  // 先清空旧消息，再加载目标会话的权威历史，避免短暂混合显示。
  sessionsOpen.value = false
  if (sessionId === activeChatId.value) return
  activeChatId.value = sessionId
  chatMessages.value = []
  await loadChatHistory(false)
}

async function startRenameChat(session) {
  // 改名只修改会话池中的展示标题，不清空上下文，也不重建 MCP 连接。
  renamingChatId.value = session.session_id
  renameTitle.value = session.title
  await nextTick()
  document.getElementById(`rename-${session.session_id}`)?.select()
}

function cancelRenameChat() {
  renamingChatId.value = ''
  renameTitle.value = ''
}

async function renameChat(sessionId) {
  if (renamingChatId.value !== sessionId) return
  const title = renameTitle.value.trim()
  if (!title) {
    cancelRenameChat()
    return
  }
  // 先退出编辑态，避免 Enter 触发的 blur 再次提交同一个请求。
  cancelRenameChat()
  try {
    const result = await api(`/api/chat/${encodeURIComponent(sessionId)}/rename`, {
      method: 'POST',
      body: JSON.stringify({ title }),
    })
    if (result.ok === false) throw new Error(result.error)
    const session = chatSessions.value.find((item) => item.session_id === sessionId)
    if (session) session.title = result.title
  } catch (error) {
    addActivity('修改对话名称失败', { ok: false, error: error.message })
  }
}

async function closeChat(sessionId) {
  // 忙碌会话不能关闭，防止 HTTP 调用中途销毁其 MCP 会话。
  if (chatBusy[sessionId]) return
  try {
    const result = await api(`/api/chat/${encodeURIComponent(sessionId)}/close`, {
      method: 'POST',
      body: '{}',
    })
    if (result.ok === false) throw new Error(result.error)
    if (activeChatId.value === sessionId) activeChatId.value = ''
    await loadChatSessions()
  } catch (error) {
    addActivity('关闭对话失败', { ok: false, error: error.message })
  }
}

async function sendChat(preset = '') {
  const message = (preset || chatInput.value).trim()
  const sessionId = activeChatId.value
  if (!message || !sessionId || chatBusy[sessionId]) return
  chatInput.value = ''
  await nextTick()
  resizeChatInput()
  chatBusy[sessionId] = true
  // 先显示本地临时消息；HTTP 返回后使用服务端带顺序 ID 的权威历史替换。
  chatMessages.value.push({
    id: `pending-${Date.now()}`,
    role: 'user',
    content: message,
    created_at: timestamp(),
  })
  await scrollChat()
  try {
    const result = await api(`/api/chat/${encodeURIComponent(sessionId)}/messages`, {
      method: 'POST',
      body: JSON.stringify({ message }),
    })
    if (sessionId === activeChatId.value) {
      chatMessages.value = result.history ?? chatMessages.value
      await scrollChat()
    }
    await loadChatSessions()
    await refresh({ quiet: true })
  } catch (error) {
    if (sessionId === activeChatId.value) {
      chatMessages.value.push({
        id: `error-${Date.now()}`,
        role: 'assistant',
        kind: 'error',
        content: `对话请求失败：${error.message}`,
        created_at: timestamp(),
      })
    } else {
      addActivity('后台对话请求失败', { ok: false, error: error.message })
    }
  } finally {
    delete chatBusy[sessionId]
    await scrollChat()
  }
}

async function resetChat() {
  // 重置只清理模型对话和本地 watcher，不删除 DDSService 中的实体或任务。
  const sessionId = activeChatId.value
  if (!sessionId || chatBusy[sessionId]) return
  try {
    await api(`/api/chat/${encodeURIComponent(sessionId)}/reset`, { method: 'POST', body: '{}' })
    chatMessages.value = []
    await loadChatSessions()
  } catch (error) {
    addActivity('重置对话失败', { ok: false, error: error.message })
  }
}

onMounted(() => {
  refresh()
  // 活跃任务时快速刷新，空闲时降低轮询频率。定时器本身固定 1 秒，空闲轮次跳过。
  let idleTicks = 0
  refreshTimer = window.setInterval(() => {
    idleTicks += 1
    if (activeTasks.value.length > 0 || idleTicks % 3 === 0) refresh({ quiet: true })
  }, 1000)
  loadChatSessions()
  // 异步任务完成播报由 Web Agent 写入聊天历史，页面轮询只负责显示，不会
  // 触发第二次工具调用或修改 DDSService 任务状态。
  chatTimer = window.setInterval(() => loadChatHistory(true), 1000)
})

onBeforeUnmount(() => {
  // 组件销毁时必须清除轮询器，避免热更新或离开页面后继续请求。
  window.clearInterval(refreshTimer)
  window.clearInterval(chatTimer)
})
</script>

<template>
  <div class="app-shell" @keydown.esc="closePanels">
    <a href="#workspace" class="skip-link" :inert="showActivity">跳到工作区</a>
    <aside class="app-rail" :inert="showActivity">
      <button
        class="brand"
        aria-label="DDS MCP 首页"
        @click="activeView = 'chat'"
        @pointerenter="brandMark?.play()"
        @focus="brandMark?.play()"
      >
        <AnimatedBrand ref="brandMark" :replay="activeView" />
        <span>DDS<span class="brand-dot">.</span></span>
      </button>
      <nav aria-label="主导航">
        <button
          v-for="view in views"
          :key="view.id"
          class="nav-item"
          :aria-label="view.label"
          :class="{ active: activeView === view.id }"
          :aria-current="activeView === view.id ? 'page' : undefined"
          @click="activeView = view.id"
        >
          <UiIcon :name="view.icon" :size="21" /><span>{{ view.label }}</span
          ><b v-if="view.id === 'tasks' && activeTasks.length" class="rail-badge">{{ activeTasks.length }}</b>
          <SelectionIndicator v-if="activeView === view.id" layout-id="workspace-navigation" />
        </button>
      </nav>
      <div class="rail-bottom">
        <span class="rail-edition">MCP</span><span class="rail-version">WORKSPACE</span
        ><span
          class="rail-status"
          :class="{ online: connected }"
          :title="connected ? '服务在线' : '服务离线'"
        ></span>
      </div>
    </aside>

    <div class="workspace-shell" :inert="showActivity">
      <header class="workspace-bar">
        <div class="workspace-identity">
          <strong>DDS MCP</strong><span class="bar-divider"></span><span>本地工作空间</span>
        </div>
        <div class="workspace-actions">
          <button class="task-shortcut" aria-label="查看后台任务" @click="activeView = 'tasks'">
            <UiIcon name="activity" :size="16" /><span>后台任务</span
            ><b v-feedback="activeTasks.length" :class="{ working: activeTasks.length }">{{
              activeTasks.length
            }}</b>
          </button>
          <button
            class="icon-button"
            title="操作记录"
            aria-label="操作记录"
            :aria-expanded="showActivity"
            @click="showActivity = !showActivity"
          >
            <UiIcon name="terminal" /><i v-if="activities.length" class="notification-dot"></i>
          </button>
          <details class="runtime-menu">
            <summary :aria-label="connected ? '运行环境：服务在线' : '运行环境：连接中断'">
              <span class="status-dot" :class="{ online: connected }"></span
              ><span>{{ connected ? '服务在线' : '连接中断' }}</span
              ><UiIcon name="chevronDown" :size="14" />
            </summary>
            <div class="runtime-popover">
              <strong>运行环境</strong>
              <dl>
                <div>
                  <dt>DDS Service</dt>
                  <dd>{{ snapshot?.dds_service || '127.0.0.1:45890' }}</dd>
                </div>
                <div>
                  <dt>模型</dt>
                  <dd>{{ chatMeta.model }}</dd>
                </div>
                <div>
                  <dt>服务地址</dt>
                  <dd>{{ chatMeta.model_base_url || '—' }}</dd>
                </div>
                <div>
                  <dt>MCP 会话</dt>
                  <dd>{{ chatMeta.mcp_connected ? '已连接' : '未连接' }}</dd>
                </div>
              </dl>
            </div>
          </details>
          <button
            class="icon-button"
            title="模型设置"
            aria-label="模型设置"
            @click="showModelSettings = true"
          >
            <UiIcon name="settings" :size="18" />
          </button>
          <button
            class="icon-button"
            :disabled="loading"
            title="刷新状态"
            aria-label="刷新状态"
            @click="refresh()"
          >
            <UiIcon name="refresh" :class="{ spinning: loading }" :size="17" />
          </button>
        </div>
      </header>

      <PageViewport
        id="workspace"
        class="workspace-body"
        :class="{ 'is-chat': activeView === 'chat' }"
        :view="activeView"
        :order="views.findIndex((view) => view.id === activeView)"
      >
        <section v-if="activeView === 'chat'" class="chat-workspace">
          <aside class="session-rail" :class="{ open: sessionsOpen }">
            <div class="session-heading">
              <span
                >独立对话 <small>{{ chatSessions.length }}/6</small></span
              ><button
                class="icon-button"
                aria-label="新建对话"
                title="新建对话"
                :disabled="chatSessions.length >= 6"
                @click="createChat('')"
              >
                <UiIcon name="plus" :size="18" />
              </button>
            </div>
            <button class="new-session" :disabled="chatSessions.length >= 6" @click="createChat('')">
              <UiIcon name="plus" :size="16" />新建对话
            </button>
            <div class="conversation-list">
              <div
                v-for="session in chatSessions"
                :key="session.session_id"
                class="conversation-entry"
                :class="{ active: session.session_id === activeChatId }"
              >
                <button
                  v-if="renamingChatId !== session.session_id"
                  class="conversation-select"
                  @click="switchChat(session.session_id)"
                >
                  <UiIcon name="chat" :size="16" /><span
                    ><strong>{{ session.title }}</strong
                    ><small
                      >{{ session.message_count }} 条消息
                      <span v-if="chatBusy[session.session_id]">· 执行中</span></small
                    ></span
                  >
                </button>
                <input
                  v-else
                  :id="`rename-${session.session_id}`"
                  v-model="renameTitle"
                  class="conversation-name-input"
                  maxlength="60"
                  aria-label="对话名称"
                  @keydown.enter.stop.prevent="renameChat(session.session_id)"
                  @keydown.esc.stop.prevent="cancelRenameChat"
                  @blur="renameChat(session.session_id)"
                />
                <div class="conversation-actions">
                  <button
                    title="修改对话名称"
                    :aria-label="`重命名 ${session.title}`"
                    @click="startRenameChat(session)"
                  >
                    <UiIcon name="pencil" :size="13" /></button
                  ><button
                    title="关闭对话"
                    :aria-label="`关闭 ${session.title}`"
                    :disabled="chatBusy[session.session_id]"
                    @click="closeChat(session.session_id)"
                  >
                    <UiIcon name="close" :size="14" />
                  </button>
                </div>
              </div>
            </div>
            <div class="session-bottom">
              <span class="section-caption">当前模型</span><strong>{{ chatMeta.model }}</strong
              ><span
                ><i class="status-dot" :class="{ online: chatMeta.mcp_connected }"></i
                >{{ chatMeta.mcp_connected ? 'MCP 已连接' : 'MCP 未连接' }}</span
              >
            </div>
          </aside>
          <article class="chat-stage">
            <div class="chat-heading">
              <div>
                <button
                  class="icon-button session-toggle"
                  aria-label="切换对话列表"
                  :aria-expanded="sessionsOpen"
                  @click="sessionsOpen = !sessionsOpen"
                >
                  <UiIcon name="panel" />
                </button>
                <h1>{{ activeChat?.title || '模型对话' }}</h1>
                <span class="chat-mode">DDS Agent</span>
              </div>
              <button class="text-button" :disabled="chatSending" @click="resetChat">
                <UiIcon name="trash" :size="15" />清空对话
              </button>
            </div>
            <div ref="chatScroller" class="chat-thread">
              <div v-if="chatMessages.length === 0" class="chat-welcome">
                <div class="welcome-composition">
                  <div class="welcome-copy">
                    <span class="section-caption"><i></i>DDS / INTELLIGENT WORKSPACE</span>
                    <h2 class="welcome-title" aria-label="让数据连接，从这里开始。">
                      <KineticText as="span" text="让数据连接，" :delay="0.14" />
                      <KineticText as="span" text="从这里开始。" :delay="0.3" />
                    </h2>
                    <p>查询资源、构建类型、收发数据。<br />用自然语言，让下一步发生。</p>
                  </div>
                  <SignalStudy />
                </div>
                <div class="prompt-heading"><span>从一个操作开始</span><span>QUICK START</span></div>
                <div class="quick-prompts">
                  <button
                    v-for="(prompt, index) in quickPrompts"
                    :key="prompt"
                    :disabled="chatSending || !activeChatId"
                    @click="sendChat(prompt)"
                  >
                    <span class="prompt-index">0{{ index + 1 }}</span
                    ><span>{{ prompt }}</span
                    ><UiIcon name="arrowUpRight" :size="16" />
                  </button>
                </div>
              </div>
              <div
                v-for="message in chatMessages"
                :key="message.id"
                v-reveal.once="
                  chatHistoryReady && (message.role !== 'user' || String(message.id).startsWith('pending-'))
                "
                class="message-row"
                :class="message.role"
              >
                <div v-if="message.role !== 'user'" class="avatar"><UiIcon name="network" :size="17" /></div>
                <div class="message-wrap">
                  <div class="message-meta">
                    <strong>{{ message.role === 'user' ? '你' : 'DDS Agent' }}</strong
                    ><span v-if="message.kind === 'task_completion'" class="pill succeeded">任务结果</span
                    ><span v-else-if="message.kind === 'tool_result'" class="pill running">工具调用</span
                    ><span v-else-if="message.kind === 'error'" class="pill failed">请求失败</span
                    ><time>{{ message.created_at }}</time>
                  </div>
                  <div class="message-bubble" :class="{ error: message.kind === 'error' }">
                    {{ message.content }}
                  </div>
                  <details v-if="message.tool_call" class="tool-trace">
                    <summary>
                      <UiIcon name="terminal" :size="15" /><strong>{{ message.tool_call.name }}</strong
                      ><UiIcon name="chevronDown" :size="15" />
                    </summary>
                    <pre>{{
                      pretty({ arguments: message.tool_call.arguments, result: message.tool_result })
                    }}</pre>
                  </details>
                  <details
                    v-else-if="message.kind === 'task_completion' && message.tool_result"
                    class="tool-trace"
                  >
                    <summary>
                      <UiIcon name="tasks" :size="15" /><strong>{{ message.task_id }}</strong
                      ><UiIcon name="chevronDown" :size="15" />
                    </summary>
                    <pre>{{ pretty(message.tool_result) }}</pre>
                  </details>
                </div>
              </div>
              <div v-if="chatSending" class="typing-row">
                <span class="processing-bars" aria-hidden="true"><i></i><i></i><i></i></span
                ><span>正在处理请求…</span>
              </div>
            </div>
            <div class="composer-area">
              <div class="chat-composer">
                <textarea
                  ref="chatInputElement"
                  v-model="chatInput"
                  rows="1"
                  aria-label="对话消息"
                  placeholder="描述你想执行的 DDS 操作…"
                  @input="resizeChatInput($event.target)"
                  @keydown.enter.exact.prevent="sendChat()"
                ></textarea
                ><button
                  class="send-button"
                  title="发送"
                  aria-label="发送消息"
                  :disabled="chatSending || !chatInput.trim() || !activeChatId"
                  @click="sendChat()"
                >
                  <UiIcon name="arrowUp" :size="20" />
                </button>
              </div>
              <div class="composer-caption">
                <span>Enter 发送 · Shift + Enter 换行</span
                ><button @click="activeView = 'tasks'">
                  {{ activeTasks.length ? `${activeTasks.length} 个任务正在后台执行` : '后台任务'
                  }}<UiIcon name="arrowRight" :size="13" />
                </button>
              </div>
            </div>
          </article>
        </section>

        <div v-else class="page-content">
          <header class="page-heading">
            <div>
              <span class="section-caption">{{
                {
                  overview: '01 / OBSERVE',
                  idl: '02 / BUILD',
                  tasks: '03 / EXECUTE',
                  entities: '04 / CONFIGURE',
                }[activeView]
              }}</span>
              <KineticText as="h1" :text="currentView.label" :delay="0.12" />
              <p>{{ currentView.subtitle }}</p>
            </div>
            <button v-if="activeView === 'entities'" class="secondary-button" @click="showActivity = true">
              <UiIcon name="terminal" :size="16" />操作记录<span class="button-count">{{
                activities.length
              }}</span></button
            ><div v-if="activeView === 'overview'" class="overview-actions">
              <label class="compact-domain-field"
                >域号<input v-model.number="forms.participant.domain_id" type="number" min="0" max="232"
              /></label>
              <button
                class="primary-button"
                :disabled="loading"
                @click="runAction('create_domain_participant', { domain_id: forms.participant.domain_id }, '创建 Participant')"
              >
                <UiIcon name="plus" :size="16" />创建参与者
              </button>
            </div>
          </header>

          <section v-if="activeView === 'overview'" class="overview-workspace">
            <div class="metric-strip">
              <div>
                <span>域参与者</span><strong>{{ participants.length.toString().padStart(2, '0') }}</strong
                ><small>{{ domains.length }} 个本地域</small>
              </div>
              <div>
                <span>数据类型</span><strong>{{ adapters.length.toString().padStart(2, '0') }}</strong
                ><small>已加载</small>
              </div>
              <div>
                <span>本地主题</span><strong>{{ topics.length.toString().padStart(2, '0') }}</strong
                ><small>{{
                  selectedParticipantRecord ? `参与者 #${selectedParticipant}` : '未选择参与者'
                }}</small>
              </div>
              <button @click="activeView = 'tasks'">
                <span>后台任务<UiIcon name="arrowUpRight" :size="16" /></span
                ><strong>{{ activeTasks.length.toString().padStart(2, '0') }}</strong
                ><small>{{ completedTasks.length }} 个已结束</small>
              </button>
            </div>
            <ResourceMonitor :metrics="resourceMetrics" />
            <article class="topology-panel panel">
              <div class="panel-heading">
                <div class="heading-inline">
                  <UiIcon name="network" />
                  <h2>本地实体拓扑</h2>
                </div>
                <label class="participant-select"
                  ><span>参与者</span
                  ><select
                    :value="selectedParticipantRecord ? selectedParticipant : ''"
                    aria-label="选择观察的参与者"
                    @change="useParticipant(Number($event.target.value))"
                  >
                    <option v-if="!selectedParticipantRecord" value="" disabled>未选择</option>
                    <option
                      v-for="item in participants"
                      :key="item.participant_id"
                      :value="item.participant_id"
                    >
                      #{{ item.participant_id }} · 域 {{ item.domain_id }}
                    </option>
                  </select></label
                >
              </div>
              <DdsForceGraph
                v-if="selectedParticipantRecord"
                :participant="selectedParticipantRecord"
                :participant-id="Number(selectedParticipant)"
                :topics="topics"
                :adapters="adapters"
                :loading="loading"
                :publisher-ids="entities.publisher_ids ?? []"
                :subscriber-ids="entities.subscriber_ids ?? []"
                :writers="writers"
                :readers="readers"
                :publishers="publishers"
                :subscribers="subscribers"
                @action="runAction"
                @action-error="(message) => addActivity('节点操作失败', { ok: false, error: message })"
              />
              <div v-else class="graph-placeholder">
                <div class="empty-network" aria-hidden="true">
                  <span></span><i></i><span></span><i></i><span></span>
                </div>
                <h3>{{ participants.length ? '选择一个参与者' : '通信网络，等待建立' }}</h3>
                <p>
                  {{
                    participants.length
                      ? '从右上角选择参与者，查看资源之间的关系。'
                      : '创建第一个域参与者后，主题与端点将在这里展开。'
                  }}
                </p>
                <button v-if="!participants.length" class="text-button" @click="activeView = 'entities'">
                  创建参与者<UiIcon name="arrowRight" :size="16" />
                </button>
              </div>
            </article>
            <div class="inventory-grid">
              <DdsLivePanel v-if="selectedParticipantRecord" style="grid-column: 1 / -1"
                :participant-id="Number(selectedParticipant)" :readers="readers" :loading="loading"
                @action="runAction" />
              <section class="inventory-section">
                <div class="section-heading">
                  <h2>域参与者</h2>
                  <span>{{ participants.length }}</span>
                </div>
                <div class="table-wrap">
                  <table>
                    <thead>
                      <tr>
                        <th>参与者</th>
                        <th>域号</th>
                        <th>状态</th>
                        <th></th>
                      </tr>
                    </thead>
                    <tbody>
                      <tr v-for="item in participants" :key="item.participant_id">
                        <td class="mono">#{{ item.participant_id }}</td>
                        <td>{{ item.domain_id }}</td>
                        <td>
                          <span class="pill success">{{ item.state }}</span>
                        </td>
                        <td>
                          <button class="text-button" @click="useParticipant(item.participant_id)">
                            {{ selectedParticipant === item.participant_id ? '观察中' : '观察'
                            }}<UiIcon name="arrowUpRight" :size="14" />
                          </button>
                        </td>
                      </tr>
                    </tbody>
                  </table>
                  <div v-if="!participants.length" class="inline-empty">暂无参与者</div>
                </div>
              </section>
              <section class="inventory-section">
                <div class="section-heading">
                  <h2>已接入的数据类型</h2>
                  <span>{{ adapters.length }}</span>
                </div>
                <div v-for="adapter in adapters" :key="adapter.type_name" class="adapter-row">
                  <UiIcon name="file" /><strong>{{ adapter.type_name }}</strong
                  ><small>已接入</small>
                </div>
                <div v-if="!adapters.length" class="inline-empty">暂无已接入的数据类型</div>
              </section>
            </div>
          </section>

          <section v-else-if="activeView === 'idl'" class="idl-workspace">
            <article class="editor-document">
              <div class="editor-tab">
                <span><UiIcon name="file" :size="16" />类型定义.idl</span
                ><button class="text-button" @click="idlForm.idl_text = sampleIdl">
                  <UiIcon name="refresh" :size="14" />恢复示例
                </button>
              </div>
              <CodeEditor v-model="idlForm.idl_text" label="IDL 类型定义" />
              <div class="editor-status">
                <span>IDL <i>UTF-8</i></span
                ><span>{{ idlForm.idl_text.split('\n').length }} 行</span>
              </div>
            </article>
            <aside class="build-sidebar idl-constraints">
              <div class="build-heading">
                <span class="section-caption">IDL CONSTRAINTS</span>
                <h2>IDL 类型约束</h2>
                <p>系统会先校验 IDL，再调用 zrddsgen 生成类型代码和 DLL。</p>
              </div>
              <div class="constraint-list">
                <section class="constraint-group">
                  <h3>支持的定义</h3>
                  <p>struct、enum、typedef，以及嵌套结构、固定数组和 sequence。</p>
                </section>
                <section class="constraint-group">
                  <h3>支持的字段类型</h3>
                  <p>boolean、octet、char、short、long、long long、unsigned short、unsigned long、unsigned long long、float、double 和 string。</p>
                </section>
                <section class="constraint-group">
                  <h3>字段与主键</h3>
                  <p>每个字段必须以分号结束；主键在字段后使用 <code>//@key</code> 标记。string 和 sequence 可设置长度上限。</p>
                </section>
                <section class="constraint-group constraint-warning">
                  <h3>当前不支持</h3>
                  <p>union、module 命名空间和 IDL <code>#include</code>。请将被引用定义合并到同一份 IDL 中。</p>
                </section>
              </div>
              <div class="build-submit">
                <button
                  class="primary-button full-width"
                  :disabled="loading || !idlForm.idl_text.trim()"
                  @click="submitIdl"
                >
                  <UiIcon :name="loading ? 'loader' : 'code'" :class="{ spinning: loading }" :size="17" />生成
                  数据类型<UiIcon name="arrowRight" :size="16" /></button
                ><button class="text-button" @click="activeView = 'tasks'">
                  查看后台任务<UiIcon name="arrowUpRight" :size="14" />
                </button>
              </div>
            </aside>
          </section>

          <section v-else-if="activeView === 'tasks'" class="task-workspace">
            <div class="task-toolbar">
              <div class="tab-strip">
                <button
                  v-for="filter in [
                    { id: 'all', name: '全部', count: tasks.length },
                    { id: 'active', name: '进行中', count: activeTasks.length },
                    { id: 'completed', name: '已结束', count: completedTasks.length },
                  ]"
                  :key="filter.id"
                  :class="{ active: taskFilter === filter.id }"
                  :aria-pressed="taskFilter === filter.id"
                  @click="taskFilter = filter.id"
                >
                  {{ filter.name }}<span>{{ filter.count }}</span>
                  <SelectionIndicator v-if="taskFilter === filter.id" layout-id="task-filter" />
                </button>
              </div>
              <label class="search-field"
                ><UiIcon name="search" :size="16" /><input
                  v-model="taskSearch"
                  aria-label="搜索任务"
                  placeholder="搜索任务、操作或请求 ID"
              /></label>
            </div>
            <div class="task-split">
              <div class="task-list">
                <button
                  v-for="task in filteredTasks"
                  :key="task.task_id"
                  class="task-row"
                  :class="{ selected: task.task_id === selectedTaskId }"
                  @click="loadTask(task.task_id)"
                >
                  <span class="task-symbol" :class="task.status"
                    ><UiIcon
                      :name="
                        task.status === 'succeeded' ? 'check' : task.status === 'failed' ? 'close' : 'tasks'
                      "
                      :size="18"
                  /></span>
                  <div>
                    <strong>{{ operationLabel(task.task_operation) }}</strong
                    ><small
                      >{{ task.task_operation }} <span class="task-id-divider">/</span>
                      {{ task.task_id }}</small
                    >
                    <div class="mini-progress">
                      <i :style="{ width: `${Math.min(100, Math.max(0, task.progress ?? 0))}%` }"></i>
                    </div>
                  </div>
                  <span v-feedback="task.status" class="pill" :class="task.status">{{
                    statusLabel(task.status)
                  }}</span>
                </button>
                <div v-if="!filteredTasks.length" class="empty-state">
                  <UiIcon name="tasks" :size="32" />
                  <h3>{{ tasks.length ? '没有匹配的任务' : '队列已就绪' }}</h3>
                  <p>
                    {{ tasks.length ? '试试其他关键词或任务状态。' : 'IDL 构建与异步接收任务会出现在这里。' }}
                  </p>
                  <button v-if="!tasks.length" class="text-button" @click="activeView = 'idl'">
                    开始构建<UiIcon name="arrowRight" :size="15" />
                  </button>
                </div>
              </div>
              <article class="task-detail">
                <template v-if="selectedTask"
                  ><div class="panel-heading">
                    <div>
                      <span class="section-caption">任务详情</span>
                      <h2>{{ operationLabel(selectedTask.task_operation) }}</h2>
                      <span class="task-operation-code">{{ selectedTask.task_operation }}</span>
                    </div>
                    <button
                      v-if="['queued', 'running'].includes(selectedTask.status)"
                      class="danger-button"
                      @click="cancelTask(selectedTask.task_id)"
                    >
                      取消任务
                    </button>
                  </div>
                  <div
                    v-reveal="selectedTask.task_id"
                    class="task-detail-body"
                    :data-status="selectedTask.status"
                  >
                    <div class="progress-header">
                      <span v-feedback="selectedTask.status" class="pill" :class="selectedTask.status">{{
                        statusLabel(selectedTask.status)
                      }}</span
                      ><strong v-feedback="selectedTask.progress"
                        >{{ selectedTask.progress ?? 0 }}<small>%</small></strong
                      >
                    </div>
                    <div class="progress-track">
                      <i :style="{ width: `${Math.min(100, Math.max(0, selectedTask.progress ?? 0))}%` }"></i>
                    </div>
                    <dl class="detail-grid">
                      <div>
                        <dt>任务 ID</dt>
                        <dd>{{ selectedTask.task_id }}</dd>
                      </div>
                      <div>
                        <dt>执行时长</dt>
                        <dd>{{ selectedTask.duration_ms ?? 0 }} ms</dd>
                      </div>
                      <div class="full">
                        <dt>请求 ID</dt>
                        <dd>{{ selectedTask.request_id }}</dd>
                      </div>
                    </dl>
                    <div class="result-heading"><span>执行结果</span><span>JSON</span></div>
                    <pre>{{ pretty(selectedTask) }}</pre>
                  </div></template
                >
                <div v-else class="detail-placeholder">
                  <span class="detail-cross" aria-hidden="true">+</span>
                  <h3>{{ tasks.length ? '查看执行细节' : '准备接收执行结果' }}</h3>
                  <p>
                    {{
                      tasks.length
                        ? '选择一项任务，查看进度和完整返回。'
                        : '任务开始后，可在此追踪进度与查看结果。'
                    }}
                  </p>
                </div>
              </article>
            </div>
          </section>

          <EntityWorkbench
            v-else
            v-model:tab="entityTab"
            v-model:step="entityStep"
            :forms="forms"
            :loading="loading"
            :adapter-upload-busy="adapterUploadBusy"
            :adapter-file-name="adapterFileName"
            :participants="participants"
            :adapters="adapters"
            :topics="topics"
            @action="runAction"
            @upload="uploadAdapterFile"
            @publish="publish"
          />
        </div>
      </PageViewport>
      <footer class="status-bar">
        <span
          ><i class="status-dot" :class="{ online: connected }"></i
          >{{ snapshot?.dds_service || '127.0.0.1:45890' }}</span
        ><button aria-label="查看最近操作记录" @click="showActivity = true">
          <UiIcon name="terminal" :size="12" />{{
            activities.length ? activities[0].title : '操作记录'
          }}</button
        ><span>更新于 {{ lastRefresh }}</span>
      </footer>
    </div>

    <ModelSettingsDialog
      v-if="showModelSettings"
      @close="showModelSettings = false"
      @saved="modelSettingsSaved"
    />
    <Transition name="backdrop">
      <div v-if="showActivity" class="drawer-backdrop" @click="showActivity = false"></div>
    </Transition>
    <Transition name="drawer" @before-enter="enablePanelInteraction" @before-leave="disablePanelInteraction">
      <aside
        v-if="showActivity"
        ref="activityPanel"
        class="activity-drawer"
        role="dialog"
        aria-modal="true"
        aria-label="操作记录面板"
        @keydown.tab="trapActivityFocus"
      >
        <div class="panel-heading">
          <div>
            <span class="section-caption">ACTIVITY</span>
            <h2>
              操作记录 <small>{{ activities.length }}</small>
            </h2>
          </div>
          <div class="heading-inline">
            <button class="text-button" @click="clearActivities">清空</button
            ><button class="icon-button" aria-label="关闭操作记录" @click="showActivity = false">
              <UiIcon name="close" />
            </button>
          </div>
        </div>
        <div class="activity-list">
          <div v-if="!activities.length" class="empty-state">
            <UiIcon name="terminal" :size="30" />
            <h3>暂无操作记录</h3>
            <p>操作反馈与完整返回将保留在这里。</p>
          </div>
          <details v-for="item in activities" :key="item.id" class="activity-detail">
            <summary>
              <span class="activity-mark" :class="item.tone"></span>
              <div>
                <strong>{{ item.title }}</strong
                ><time>{{ item.time }}</time>
              </div>
              <UiIcon name="chevronDown" :size="15" />
            </summary>
            <pre>{{ pretty(item.response) }}</pre>
          </details>
        </div>
      </aside>
    </Transition>
    <Transition name="toast" @before-leave="disablePanelInteraction">
      <div
        v-if="noticeItem && !showActivity"
        :key="noticeItem.id"
        class="feedback-toast"
        :class="{ error: noticeItem.response?.ok === false }"
        role="status"
      >
        <UiIcon :name="noticeItem.response?.ok === false ? 'close' : 'check'" :size="18" /><button
          @click="showActivity = true"
        >
          {{ noticeItem.title }}<span>查看记录</span></button
        ><button class="icon-button" aria-label="关闭通知" @click="noticeItem = null">
          <UiIcon name="close" :size="15" />
        </button>
      </div>
    </Transition>
  </div>
</template>
