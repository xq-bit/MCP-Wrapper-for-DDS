<script setup>
// 真实 DDS Listener 事件通过 SSE 接收；网络发现独立于本地资源拓扑。
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
const props = defineProps({
  participantId: { type: Number, required: true },
  readers: { type: Array, default: () => [] },
  loading: Boolean,
})
const emit = defineEmits(['action'])
const records = ref([])
const connection = ref('连接中')
const notice = ref('')
const discovery = ref(null)
const discovering = ref(false)
const discoveryError = ref('')
const chosenReader = ref('')
const activeReader = computed(() => props.readers.find(r => r.reader_id === Number(chosenReader.value)))
let source
let discoveryGeneration = 0
const names = { sample: '收到样本', data_available: '数据已到达', stream_error: '持续接收失败' }

function connect() {
  // EventSource 自动重连，并携带服务端最后发送的事件 id；这里仅消费事件，
  // 不直接创建、删除或读取 DDS 实体。
  source = new EventSource('/api/events')
  source.addEventListener('heartbeat', () => { connection.value = '已连接' })
  source.addEventListener('dds', ({ data }) => {
    records.value.unshift(JSON.parse(data))
    records.value = records.value.slice(0, 100)
  })
  source.addEventListener('gap', ({ data }) => {
    notice.value = '有 ' + JSON.parse(data).lost_events + ' 条旧事件已超出服务缓存，无法重放。'
  })
  source.addEventListener('reset', () => {
    records.value = []
    notice.value = 'DDS 服务已重启，已切换到新的事件序列。'
  })
  source.addEventListener('backend_error', ({ data }) => {
    connection.value = '后端不可用'
    notice.value = JSON.parse(data).error || '事件接口不可用'
  })
  source.onerror = () => { connection.value = '重连中' }
}

async function discover() {
  const generation = ++discoveryGeneration
  discovering.value = true
  discovery.value = null
  discoveryError.value = ''
  try {
    const response = await fetch('/api/discovery?participant_id=' + props.participantId)
    const body = await response.json()
    if (!response.ok) throw new Error(body.error || '发现查询失败')
    if (generation === discoveryGeneration) discovery.value = body
  } catch (error) {
    if (generation === discoveryGeneration) discoveryError.value = error.message
  } finally {
    if (generation === discoveryGeneration) discovering.value = false
  }
}

watch(() => props.participantId, () => { chosenReader.value = ''; discover() })
onMounted(() => { connect(); discover() })
onBeforeUnmount(() => { source?.close(); discoveryGeneration++ })
</script>

<template>
  <section class="live-grid">
    <article class="panel live-card">
      <div class="live-heading"><h2>实时接收</h2><span>{{ connection }}</span></div>
      <div class="live-controls">
        <select v-model="chosenReader" aria-label="选择持续接收的数据读者">
          <option value="">选择数据读者</option>
          <option v-for="reader in readers" :key="reader.reader_id" :value="reader.reader_id">
            读者 {{ reader.reader_id }} · {{ reader.type_name }}{{ reader.streaming ? ' · 接收中' : '' }}
          </option>
        </select>
        <button class="primary-button" :disabled="loading || !activeReader"
          @click="emit('action', 'set_reader_streaming', { reader_id: activeReader.reader_id, enabled: !activeReader.streaming }, activeReader.streaming ? '停止持续接收' : '开启持续接收')">
          {{ activeReader?.streaming ? '停止持续接收' : '开启持续接收' }}
        </button>
      </div>
      <p>开启后自动取出并显示样本；停止后可恢复“接收一次”。关闭页面不会停止持续接收。列表显示本服务最近 100 条事件。</p>
      <p v-if="notice" role="status">{{ notice }}</p>
      <div class="live-records">
        <p v-if="!records.length">等待 DDS 数据到达。</p>
        <article v-for="item in records" :key="item.event_id" class="live-record">
          <strong>{{ names[item.event.type] || item.event.type }} · 读者 {{ item.event.reader_id }}</strong>
          <time>{{ new Date(item.timestamp_ms).toLocaleTimeString() }}</time>
          <pre v-if="item.event.data !== undefined">{{ JSON.stringify(item.event.data, null, 2) }}</pre>
          <p v-else-if="item.event.type === 'data_available'">数据已进入 Reader 缓存，尚未由本通知取出。</p>
          <pre v-else-if="item.event.result">{{ JSON.stringify(item.event.result, null, 2) }}</pre>
        </article>
      </div>
    </article>
    <article class="panel live-card">
      <div class="live-heading">
        <h2>网络发现</h2>
        <button class="secondary-button" :disabled="discovering" @click="discover">{{ discovering ? '查询中' : '刷新发现' }}</button>
      </div>
      <p>以参与者 {{ participantId }} 为观察者。发现结果只读，可能包含同机其他服务；网络标识不能作为本地实体编号使用。</p>
      <p v-if="discoveryError" role="alert">{{ discoveryError }}</p>
      <template v-for="(label, key) in { participants: '外部参与者', topics: '发现的主题' }" :key="key">
        <h3>{{ label }}</h3>
        <template v-if="discovery?.[key]">
          <p v-if="discovery[key].ok === false" role="alert">{{ discovery[key].error }}（{{ discovery[key].return_code }}）</p>
          <template v-else>
            <p v-if="discovery[key].skipped_count">有 {{ discovery[key].skipped_count }} 项在读取时不可用，请刷新。</p>
            <p v-if="!discovery[key][key]?.length">当前未发现。</p>
            <div class="discovery-list">
              <div v-for="item in discovery[key][key]" :key="item.handle" class="discovery-record">
                <strong>{{ item.topic_name || ('域 ' + item.domain_id + ' 的外部参与者') }}</strong>
                <span v-if="item.type_name">类型：{{ item.type_name }}</span>
                <code>{{ item.handle }}</code>
              </div>
            </div>
          </template>
        </template>
      </template>
    </article>
  </section>
</template>

<style scoped>
.live-grid { display: grid; grid-template-columns: minmax(0, 1fr) minmax(0, 1fr); gap: 20px; margin: 20px 0; }
.live-card { padding: 22px; min-width: 0; }
.live-heading, .live-controls { display: flex; align-items: center; justify-content: space-between; gap: 12px; flex-wrap: wrap; }
.live-controls { margin-top: 16px; }
.live-controls select { flex: 1; min-width: 150px; padding: 10px; border: 1px solid #d5ded9; border-radius: 8px; background: white; color: #20352a; }
.live-card p { font-size: 14px; color: #52605a; line-height: 1.6; margin: 12px 0; }
.live-card h2 { font-size: 20px; margin: 0; }
.live-card h3 { margin: 18px 0 8px; font-size: 16px; }
.live-records, .discovery-list { max-height: 330px; overflow: auto; }
.live-record, .discovery-record { border-top: 1px solid #e6ebe8; padding: 12px 0; }
.live-record time { display: block; font-size: 12px; color: #67756d; margin: 6px 0; }
.live-record pre { background: #f4f7f5; padding: 12px; white-space: pre-wrap; overflow-wrap: anywhere; border-radius: 8px; font-size: 14px; }
.discovery-record { display: grid; gap: 6px; }
.discovery-record code { font-size: 12px; overflow-wrap: anywhere; }
@media (max-width: 1100px) { .live-grid { grid-template-columns: 1fr; } }
</style>
