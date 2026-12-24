<script setup>
/*
 * DDS 本地资源关系图。
 *
 * Cytoscape.js 负责绘制和交互，D3 Force 提供持续的弹性布局；本组件只把
 * Web API 返回的本地 DDS 资源转换为节点和关系，不保存第二份资源状态。
 */
import cytoscape from 'cytoscape'
import { onBeforeUnmount, onMounted, ref, watch } from 'vue'
import UiIcon from './UiIcon.vue'
import { createElasticLayout } from './elasticLayout'
import { sampleForType as makeSampleForType } from '../schemaDefaults'

const props = defineProps({
  participant: { type: Object, default: null },
  participantId: { type: Number, required: true },
  topics: { type: Array, default: () => [] },
  publisherIds: { type: Array, default: () => [] },
  subscriberIds: { type: Array, default: () => [] },
  writers: { type: Array, default: () => [] },
  readers: { type: Array, default: () => [] },
  publishers: { type: Array, default: () => [] },
  subscribers: { type: Array, default: () => [] },
  adapters: { type: Array, default: () => [] },
  loading: { type: Boolean, default: false },
})
const emit = defineEmits(['action', 'action-error'])

const graphContainer = ref(null)
const zoomPercent = ref(100)
const isEmpty = ref(true)
const selectedNode = ref(null)
const nodeAction = ref('')
const actionForm = ref({
  type_name: '',
  topic_name: '',
  // 没有字段元数据时保持空对象，避免误用某个旧类型的字段。
  json: '{}',
  timeout_ms: 30000,
})
const selectedPinned = ref(false)
const physicsEnabled = ref(true)
const isSettling = ref(false)
let cy = null
let elasticLayout = null
let resizeObserver = null
let selectedId = null
let renderedParticipantId = null
let fitWhenSettled = false

function uniqueIds(values) {
  return [...new Set(values.filter((value) => Number.isInteger(value) && value > 0))]
}

// QoS 是嵌套对象，直接交给模板渲染会变成 [object Object]；统一转成可读的多行 JSON。
function formatQos(qos) {
  if (!qos || typeof qos !== 'object' || Object.keys(qos).length === 0) return '未配置'
  return JSON.stringify(qos, null, 2)
}

// Web API 的写者/读者创建协议仍使用内部 topic_id；界面只展示可读的 Topic 名称。
function topicIdByName(topicName) {
  return props.topics.find((topic) => topic.topic_name === topicName)?.topic_id
}

function graphElements() {
  const elements = []
  const topicMap = new Map(props.topics.map((topic) => [topic.topic_id, topic]))
  const publisherMap = new Map(props.publishers.map((publisher) => [publisher.publisher_id, publisher]))
  const subscriberMap = new Map(props.subscribers.map((subscriber) => [subscriber.subscriber_id, subscriber]))

  // 端点引用的 Topic 理论上应出现在本地 Topic 列表中。若一次快照刷新期间
  // 暂时缺失，仍按真实 topic_id 补一个占位节点，避免隐藏端点绑定关系。
  for (const endpoint of [...props.writers, ...props.readers]) {
    if (!topicMap.has(endpoint.topic_id)) {
      topicMap.set(endpoint.topic_id, {
        topic_id: endpoint.topic_id,
        topic_name: `Topic #${endpoint.topic_id}`,
        type_name: endpoint.type_name || '未知类型',
      })
    }
  }

  const participantNode = `participant:${props.participantId}`
  elements.push({
    group: 'nodes',
    data: {
      id: participantNode,
      kind: 'participant',
      label: `Participant #${props.participantId}\nDomain ${props.participant?.domain_id ?? '—'}`,
      info: {
        kind: 'participant',
        participant_id: props.participantId,
        title: `Participant #${props.participantId}`,
        fields: [
          { label: '实体类型', value: 'DomainParticipant' },
          { label: '参与者编号', value: props.participantId },
          { label: '所属域号', value: props.participant?.domain_id ?? '—' },
          { label: '运行状态', value: props.participant?.state ?? '未知' },
        ],
      },
    },
    position: { x: 500, y: 285 },
  })

  const topics = [...topicMap.values()]
  topics.forEach((topic, index) => {
    const id = `topic:${topic.topic_id}`
    const name = String(topic.topic_name || `Topic #${topic.topic_id}`)
    elements.push({
      group: 'nodes',
      data: {
        id,
        kind: 'topic',
        label: `${name.length > 18 ? name.slice(0, 17) + '…' : name}\nTopic #${topic.topic_id}`,
        info: {
          kind: 'topic',
          topic_id: topic.topic_id,
          title: topic.topic_name,
          fields: [
            { label: '实体类型', value: 'Topic' },
            { label: 'Topic 编号', value: topic.topic_id },
            { label: 'Topic 名称', value: topic.topic_name },
            { label: '数据类型', value: topic.type_name },
            { label: '参与者编号', value: props.participantId },
            { label: 'QoS 配置', value: formatQos(topic.qos) },
          ],
        },
      },
      position: { x: 500 + (index - (topics.length - 1) / 2) * 180, y: 100 },
    })
    elements.push({
      group: 'edges',
      data: { id: `owns-topic-${topic.topic_id}`, source: participantNode, target: id, kind: 'owns' },
    })
  })

  const publisherIds = uniqueIds([
    ...props.publisherIds,
    ...props.writers.map((writer) => writer.publisher_id),
  ])
  publisherIds.forEach((publisherId, index) => {
    const id = `publisher:${publisherId}`
    elements.push({
      group: 'nodes',
      data: {
        id,
        kind: 'publisher',
        label: `Publisher #${publisherId}`,
        info: {
          kind: 'publisher',
          publisher_id: publisherId,
          title: `Publisher #${publisherId}`,
          fields: [
            { label: '实体类型', value: 'Publisher' },
            { label: '发布者编号', value: publisherId },
            { label: '参与者编号', value: props.participantId },
            { label: 'QoS 配置', value: formatQos(publisherMap.get(publisherId)?.qos) },
          ],
        },
      },
      position: { x: 245, y: 245 + index * 130 },
    })
    elements.push({
      group: 'edges',
      data: { id: `owns-publisher-${publisherId}`, source: participantNode, target: id, kind: 'owns' },
    })
  })

  const subscriberIds = uniqueIds([
    ...props.subscriberIds,
    ...props.readers.map((reader) => reader.subscriber_id),
  ])
  subscriberIds.forEach((subscriberId, index) => {
    const id = `subscriber:${subscriberId}`
    elements.push({
      group: 'nodes',
      data: {
        id,
        kind: 'subscriber',
        label: `Subscriber #${subscriberId}`,
        info: {
          kind: 'subscriber',
          subscriber_id: subscriberId,
          title: `Subscriber #${subscriberId}`,
          fields: [
            { label: '实体类型', value: 'Subscriber' },
            { label: '订阅者编号', value: subscriberId },
            { label: '参与者编号', value: props.participantId },
            { label: 'QoS 配置', value: formatQos(subscriberMap.get(subscriberId)?.qos) },
          ],
        },
      },
      position: { x: 755, y: 245 + index * 130 },
    })
    elements.push({
      group: 'edges',
      data: { id: `owns-subscriber-${subscriberId}`, source: participantNode, target: id, kind: 'owns' },
    })
  })

  props.writers.forEach((writer, index) => {
    const id = `writer:${writer.writer_id}`
    const topic = topicMap.get(writer.topic_id)
    elements.push({
      group: 'nodes',
      data: {
        id,
        kind: 'writer',
        label: `Writer #${writer.writer_id}\nTopic #${writer.topic_id}`,
        info: {
          kind: 'writer',
          writer_id: writer.writer_id,
          type_name: writer.type_name ?? topic?.type_name ?? '',
          title: `DataWriter #${writer.writer_id}`,
          fields: [
            { label: '实体类型', value: 'DataWriter' },
            { label: '写入器编号', value: writer.writer_id },
            { label: 'Publisher 编号', value: writer.publisher_id },
            { label: 'Topic 编号', value: writer.topic_id },
            { label: 'Topic 名称', value: topic?.topic_name ?? '未知' },
            { label: '数据类型', value: writer.type_name ?? topic?.type_name ?? '未知' },
            { label: 'QoS 配置', value: formatQos(writer.qos ?? topic?.qos) },
          ],
        },
      },
      position: { x: 105, y: 390 + index * 85 },
    })
    elements.push({
      group: 'edges',
      data: {
        id: `publisher-writer-${writer.writer_id}`,
        source: `publisher:${writer.publisher_id}`,
        target: id,
        kind: 'contains',
      },
    })
    elements.push({
      group: 'edges',
      data: {
        id: `writer-topic-${writer.writer_id}`,
        source: id,
        target: `topic:${writer.topic_id}`,
        kind: 'binds',
        label: '发布',
      },
    })
  })

  props.readers.forEach((reader, index) => {
    const id = `reader:${reader.reader_id}`
    const topic = topicMap.get(reader.topic_id)
    elements.push({
      group: 'nodes',
      data: {
        id,
        kind: 'reader',
        label: `Reader #${reader.reader_id}\nTopic #${reader.topic_id}`,
        info: {
          kind: 'reader',
          reader_id: reader.reader_id,
          title: `DataReader #${reader.reader_id}`,
          fields: [
            { label: '实体类型', value: 'DataReader' },
            { label: '读取器编号', value: reader.reader_id },
            { label: '接收方式', value: reader.streaming ? '持续接收' : '手动接收' },
            { label: 'Subscriber 编号', value: reader.subscriber_id },
            { label: 'Topic 编号', value: reader.topic_id },
            { label: 'Topic 名称', value: topic?.topic_name ?? '未知' },
            { label: '数据类型', value: reader.type_name ?? topic?.type_name ?? '未知' },
            { label: 'QoS 配置', value: formatQos(reader.qos ?? topic?.qos) },
          ],
        },
      },
      position: { x: 895, y: 390 + index * 85 },
    })
    elements.push({
      group: 'edges',
      data: {
        id: `subscriber-reader-${reader.reader_id}`,
        source: `subscriber:${reader.subscriber_id}`,
        target: id,
        kind: 'contains',
      },
    })
    elements.push({
      group: 'edges',
      data: {
        id: `topic-reader-${reader.reader_id}`,
        source: `topic:${reader.topic_id}`,
        target: id,
        kind: 'binds',
        label: '订阅',
      },
    })
  })

  return elements
}

const graphStyle = [
  {
    selector: 'node',
    style: {
      shape: 'round-rectangle',
      width: 158,
      height: 64,
      'background-color': '#ffffff',
      'border-width': 1.5,
      'border-color': '#94a6b4',
      label: 'data(label)',
      color: '#26384d',
      'font-family': 'Noto Sans SC, Microsoft YaHei UI, Segoe UI, sans-serif',
      'font-size': 16,
      'font-weight': 500,
      'text-wrap': 'wrap',
      'text-max-width': 146,
      'text-overflow-wrap': 'anywhere',
      'text-valign': 'center',
      'text-halign': 'center',
      'overlay-opacity': 0,
    },
  },
  {
    selector: 'node[kind = "participant"]',
    style: {
      width: 174,
      height: 74,
      'background-color': '#edf0fb',
      'border-width': 2,
      'border-color': '#667ec8',
      color: '#3456a0',
      'font-size': 17,
    },
  },
  { selector: 'node[kind = "topic"]', style: { 'border-color': '#a19879', 'background-color': '#f4f2e9' } },
  {
    selector: 'node[kind = "publisher"]',
    style: { 'border-color': '#b79065', 'background-color': '#faf3e9' },
  },
  {
    selector: 'node[kind = "subscriber"]',
    style: { 'border-color': '#789d93', 'background-color': '#edf5f1' },
  },
  {
    selector: 'node[kind = "writer"]',
    style: { 'border-color': '#b79065', 'background-color': '#faf3e9' },
  },
  {
    selector: 'node[kind = "reader"]',
    style: { 'border-color': '#789d93', 'background-color': '#edf5f1' },
  },
  {
    selector: 'edge',
    style: {
      width: 1.5,
      'line-color': '#9eb0c2',
      'curve-style': 'bezier',
      opacity: 0.82,
      'overlay-opacity': 0,
    },
  },
  {
    selector: 'edge[kind = "binds"]',
    style: {
      'line-style': 'dashed',
      'line-color': '#9a9d93',
      'target-arrow-shape': 'triangle',
      'target-arrow-color': '#9a9d93',
      'arrow-scale': 0.7,
      label: 'data(label)',
      'font-size': 12,
      color: '#818778',
      'text-rotation': 'autorotate',
      'text-background-color': '#fafbf8',
      'text-background-opacity': 1,
      'text-background-padding': '3px',
    },
  },
  { selector: 'node.pinned', style: { 'border-style': 'double', 'border-width': 5 } },
  { selector: '.faded', style: { opacity: 0.22 } },
  { selector: 'edge.highlighted', style: { width: 2.5, opacity: 1 } },
  {
    selector: 'node:selected',
    style: {
      'border-width': 3,
      'overlay-color': '#667ec8',
      'overlay-opacity': 0.08,
      'overlay-padding': 8,
    },
  },
]

function fitGraph() {
  if (!cy || cy.width() <= 0 || cy.height() <= 0) return
  cy.fit(undefined, 35)
  // A small graph should stay readable without magnifying a single node.
  if (cy.zoom() > 1) cy.zoom({ level: 1, renderedPosition: { x: cy.width() / 2, y: cy.height() / 2 } })
}

function layoutGraph() {
  if (!cy) return
  cy.nodes().removeClass('pinned')
  selectedPinned.value = false
  physicsEnabled.value = true
  elasticLayout.setEnabled(true)
  elasticLayout.sync({ reset: true })
  fitWhenSettled = true
  fitGraph()
}

function updateSelection() {
  cy.elements().removeClass('faded highlighted')
  const node = selectedId ? cy.getElementById(selectedId) : null
  if (!node?.length) {
    selectedId = null
    selectedNode.value = null
    selectedPinned.value = false
    return
  }
  selectedNode.value = node.data('info')
  if (selectedNode.value?.kind === 'participant' && !actionForm.value.type_name) {
    actionForm.value.type_name = props.adapters[0]?.type_name ?? ''
  }
  selectedPinned.value = node.hasClass('pinned')
  const neighborhood = node.closedNeighborhood()
  cy.elements().difference(neighborhood).addClass('faded')
  neighborhood.edges().addClass('highlighted')
}

function clearSelection() {
  selectedId = null
  cy?.nodes().unselect()
  if (cy) updateSelection()
}

function beginAction(action) {
  nodeAction.value = nodeAction.value === action ? '' : action
  const info = selectedNode.value
  if (info?.kind === 'participant' && action === 'create_topic') {
    actionForm.value.type_name = props.adapters[0]?.type_name ?? actionForm.value.type_name
  }
  if (info?.kind === 'writer' && action === 'publish_data') {
    actionForm.value.json = makeSampleForType(props.adapters, info.type_name) || actionForm.value.json
  }
  if (['create_datawriter', 'create_datareader'].includes(action)) {
    const currentTopic = topicIdByName(actionForm.value.topic_name)
    if (!currentTopic) actionForm.value.topic_name = props.topics[0]?.topic_name ?? ''
  }
}

function submitNodeAction() {
  const info = selectedNode.value
  if (!info || !nodeAction.value) return
  const action = nodeAction.value
  let params = {}
  let title = action
  if (action === 'create_topic') {
    params = { participant_id: info.participant_id, type_name: actionForm.value.type_name.trim(), topic_name: actionForm.value.topic_name.trim() }
    title = '创建 Topic'
  } else if (action === 'create_datawriter') {
    params = { publisher_id: info.publisher_id, topic_id: topicIdByName(actionForm.value.topic_name) }
    title = '创建 DataWriter'
  } else if (action === 'create_datareader') {
    params = { subscriber_id: info.subscriber_id, topic_id: topicIdByName(actionForm.value.topic_name) }
    title = '创建 DataReader'
  } else if (action === 'publish_data') {
    try {
      params = { writer_id: info.writer_id, data: JSON.parse(actionForm.value.json) }
    } catch (error) {
      emit('action-error', `JSON 格式错误：${error.message}`)
      return
    }
    title = '发布数据'
  } else if (action === 'take_data') {
    params = { reader_id: info.reader_id, timeout_ms: Number(actionForm.value.timeout_ms) }
    title = '接收数据'
  }
  emit('action', action, params, title)
  nodeAction.value = ''
}

function deleteSelectedNode() {
  const info = selectedNode.value
  if (!info) return
  const actions = {
    participant: ['delete_domain_participant', { participant_id: info.participant_id }, '删除 Participant'],
    topic: ['delete_topic', { topic_id: info.topic_id }, '删除 Topic'],
    publisher: ['delete_publisher', { publisher_id: info.publisher_id }, '删除 Publisher'],
    subscriber: ['delete_subscriber', { subscriber_id: info.subscriber_id }, '删除 Subscriber'],
    writer: ['delete_datawriter', { writer_id: info.writer_id }, '删除 DataWriter'],
    reader: ['delete_datareader', { reader_id: info.reader_id }, '删除 DataReader'],
  }
  const request = actions[info.kind]
  if (request) emit('action', ...request)
}

function togglePin() {
  if (!selectedId) return
  elasticLayout.setPinned(selectedId, !selectedPinned.value)
  updateSelection()
}

function togglePhysics() {
  physicsEnabled.value = !physicsEnabled.value
  elasticLayout.setEnabled(physicsEnabled.value)
  fitWhenSettled = false
}

function rebuild() {
  if (!cy) return
  const elements = graphElements()
  const reset = renderedParticipantId !== props.participantId
  renderedParticipantId = props.participantId
  if (reset) clearSelection()
  const nextIds = new Set(elements.map((element) => element.data.id))
  cy.batch(() => {
    if (reset) cy.elements().remove()
    else
      cy.elements()
        .filter((element) => !nextIds.has(element.id()))
        .remove()
    // Add nodes before moving/adding edges, including endpoints rebound to a new parent.
    const ordered = [
      ...elements.filter((element) => element.group === 'nodes'),
      ...elements.filter((element) => element.group === 'edges'),
    ]
    for (const element of ordered) {
      const existing = cy.getElementById(element.data.id)
      if (existing.length) {
        if (
          existing.isEdge() &&
          (existing.data('source') !== element.data.source || existing.data('target') !== element.data.target)
        ) {
          existing.move({ source: element.data.source, target: element.data.target })
        }
        existing.data(element.data)
      } else cy.add(element)
    }
  })
  isEmpty.value = elements.filter((item) => item.group === 'nodes').length <= 1
  elasticLayout.sync({ reset })
  updateSelection()
  if (reset) {
    fitWhenSettled = true
    fitGraph()
  }
}

function changeZoom(delta) {
  if (!cy) return
  fitWhenSettled = false
  const next = Math.min(cy.maxZoom(), Math.max(cy.minZoom(), cy.zoom() * (1 + delta)))
  cy.zoom({ level: next, renderedPosition: { x: cy.width() / 2, y: cy.height() / 2 } })
}

onMounted(() => {
  cy = cytoscape({
    container: graphContainer.value,
    elements: [],
    layout: { name: 'preset' },
    style: graphStyle,
    minZoom: 0.08,
    maxZoom: 2.5,
    selectionType: 'single',
    boxSelectionEnabled: false,
  })
  elasticLayout = createElasticLayout(cy, {
    onRunning: (running) => {
      isSettling.value = running
    },
    onSettled: () => {
      if (fitWhenSettled) {
        fitGraph()
        fitWhenSettled = false
      }
    },
  })
  cy.on('grab dragpan scrollzoom pinchzoom', () => {
    fitWhenSettled = false
  })
  cy.on('tap', 'node', (event) => {
    fitWhenSettled = false
    selectedId = event.target.id()
    nodeAction.value = ''
    updateSelection()
  })
  cy.on('tap', (event) => {
    if (event.target === cy) clearSelection()
  })
  cy.on('zoom', () => {
    zoomPercent.value = Math.round(cy.zoom() * 100)
  })
  rebuild()
  resizeObserver = new ResizeObserver(() => {
    cy.resize()
    if (fitWhenSettled) fitGraph()
  })
  resizeObserver.observe(graphContainer.value)
})

watch(
  () =>
    JSON.stringify([
      props.participantId,
      props.participant?.domain_id,
      props.participant?.state,
      props.topics,
      props.publisherIds,
      props.subscriberIds,
      props.writers,
      props.readers,
      props.publishers,
      props.subscribers,
    ]),
  rebuild,
)

onBeforeUnmount(() => {
  resizeObserver?.disconnect()
  elasticLayout?.destroy()
  cy?.destroy()
  cy = null
})
</script>

<template>
  <div class="force-graph-shell" :class="{ 'has-inspector': selectedNode }">
    <div class="graph-toolbar">
      <div class="graph-legend">
        <span><i class="participant"></i>参与者</span>
        <span><i class="topic"></i>主题</span>
        <span><i class="publication"></i>发布链路</span>
        <span><i class="subscription"></i>订阅链路</span>
      </div>
      <div class="graph-controls">
        <button
          class="physics-toggle"
          :class="{ active: physicsEnabled }"
          :aria-pressed="physicsEnabled"
          title="开启或暂停拖拽时的弹性布局"
          @click="togglePhysics"
        >
          {{ physicsEnabled ? '弹性开启' : '弹性暂停' }}
        </button>
        <button title="缩小" aria-label="缩小拓扑图" @click="changeZoom(-0.12)">−</button>
        <span>{{ zoomPercent }}%</span>
        <button title="放大" aria-label="放大拓扑图" @click="changeZoom(0.12)">＋</button>
        <button class="relayout" title="将所有节点缩放到画布内" @click="fitGraph">适应画布</button>
        <button class="relayout" title="释放固定节点并恢复弹性布局" @click="layoutGraph">重新布局</button>
      </div>
    </div>
    <div ref="graphContainer" class="force-graph"></div>
    <aside v-if="selectedNode" class="node-inspector">
      <div class="inspector-heading">
        <div>
          <small>节点信息</small><strong>{{ selectedNode.title }}</strong>
        </div>
        <button title="关闭" aria-label="关闭节点信息" @click="clearSelection">
          <UiIcon name="close" :size="16" />
        </button>
      </div>
      <button class="pin-control" :aria-pressed="selectedPinned" @click="togglePin">
        {{ selectedPinned ? '取消固定' : '固定此节点' }}
      </button>
      <dl>
        <div v-for="field in selectedNode.fields" :key="field.label">
          <dt>{{ field.label }}</dt>
          <dd :class="{ 'qos-value': field.label === 'QoS 配置' }">{{ field.value }}</dd>
        </div>
      </dl>
      <div class="node-actions">
        <small class="action-caption">节点操作</small>
        <div class="action-buttons">
          <button v-if="selectedNode.kind === 'participant'" class="secondary-button" @click="beginAction('create_topic')">
            创建 Topic
          </button>
          <button v-if="selectedNode.kind === 'participant'" class="secondary-button" :disabled="loading" @click="emit('action', 'create_publisher', { participant_id: selectedNode.participant_id }, '创建 Publisher')">
            创建 Publisher
          </button>
          <button v-if="selectedNode.kind === 'participant'" class="secondary-button" :disabled="loading" @click="emit('action', 'create_subscriber', { participant_id: selectedNode.participant_id }, '创建 Subscriber')">
            创建 Subscriber
          </button>
          <button v-if="selectedNode.kind === 'publisher'" class="secondary-button" @click="beginAction('create_datawriter')">
            创建 DataWriter
          </button>
          <button v-if="selectedNode.kind === 'subscriber'" class="secondary-button" @click="beginAction('create_datareader')">
            创建 DataReader
          </button>
          <button v-if="selectedNode.kind === 'writer'" class="secondary-button" @click="beginAction('publish_data')">
            发布数据
          </button>
          <button v-if="selectedNode.kind === 'reader'" class="secondary-button" @click="beginAction('take_data')">
            接收数据
          </button>
          <button v-if="selectedNode.kind === 'reader'" class="secondary-button" :disabled="loading"
            @click="emit('action', 'set_reader_streaming', { reader_id: selectedNode.reader_id, enabled: true }, '开启持续接收')">持续接收</button>
          <button v-if="selectedNode.kind === 'reader'" class="secondary-button" :disabled="loading"
            @click="emit('action', 'set_reader_streaming', { reader_id: selectedNode.reader_id, enabled: false }, '停止持续接收')">停止持续接收</button>
          <button class="danger-button" :disabled="loading" @click="deleteSelectedNode">
            <UiIcon name="trash" :size="14" />删除
          </button>
        </div>
        <div v-if="nodeAction === 'create_topic'" class="node-action-form">
          <label
            >类型名称<select v-model="actionForm.type_name">
              <option value="" disabled>选择已接入的数据类型</option>
              <option v-for="adapter in adapters" :key="adapter.type_name" :value="adapter.type_name">
                {{ adapter.type_name }}
              </option>
            </select></label
          >
          <label>Topic 名称<input v-model="actionForm.topic_name" placeholder="SENSOR_TOPIC" /></label>
          <button class="primary-button full-width" :disabled="loading || !actionForm.type_name.trim() || !actionForm.topic_name.trim()" @click="submitNodeAction">
            创建 Topic<UiIcon name="arrowRight" :size="15" />
          </button>
        </div>
        <div v-if="['create_datawriter', 'create_datareader'].includes(nodeAction)" class="node-action-form">
          <label
            >Topic<select v-model="actionForm.topic_name">
              <option value="" disabled>选择 Topic</option>
              <option v-for="topic in topics" :key="topic.topic_id" :value="topic.topic_name">
                {{ topic.topic_name }}
              </option>
            </select></label
          >
          <button class="primary-button full-width" :disabled="loading || !topicIdByName(actionForm.topic_name)" @click="submitNodeAction">
            {{ nodeAction === 'create_datawriter' ? '创建 DataWriter' : '创建 DataReader' }}<UiIcon name="arrowRight" :size="15" />
          </button>
        </div>
        <div v-if="nodeAction === 'publish_data'" class="node-action-form">
          <label>JSON 样本<textarea v-model="actionForm.json" rows="5" spellcheck="false"></textarea></label>
          <button class="primary-button full-width" :disabled="loading" @click="submitNodeAction">
            发布数据<UiIcon name="arrowUpRight" :size="15" />
          </button>
        </div>
        <div v-if="nodeAction === 'take_data'" class="node-action-form">
          <label>等待时间（毫秒）<input v-model.number="actionForm.timeout_ms" type="number" min="0" max="600000" /></label>
          <button class="primary-button full-width" :disabled="loading" @click="submitNodeAction">
            开始接收<UiIcon name="arrowDown" :size="15" />
          </button>
        </div>
      </div>
    </aside>
    <div v-if="isEmpty" class="graph-empty">当前 Participant 还没有 Topic、Publisher 或 Subscriber</div>
    <div class="graph-hint">
      <span class="physics-status" :class="{ settling: isSettling }">{{
        !physicsEnabled ? '布局已暂停' : isSettling ? '布局舒展中' : '布局已稳定'
      }}</span
      >拖动节点 · 滚轮缩放 · 点击查看详情
    </div>
  </div>
</template>

<style scoped>
.force-graph-shell {
  position: relative;
  overflow: hidden;
  background: #fafbf8;
  min-height: 480px;
}
.graph-toolbar {
  position: relative;
  z-index: 3;
  min-height: 51px;
  padding: 10px 18px;
  display: flex;
  flex-wrap: wrap;
  gap: 12px;
  align-items: center;
  justify-content: space-between;
  border-bottom: 1px solid #e8ece3;
  background: #fff;
}
.graph-legend,
.graph-controls {
  display: flex;
  align-items: center;
  gap: 14px;
  flex-wrap: wrap;
}
.graph-legend span {
  display: flex;
  align-items: center;
  gap: 6px;
  color: #889180;
  font-size: 11px;
}
.graph-legend i {
  width: 7px;
  height: 7px;
  border-radius: 2px;
  background: #667ec8;
}
.graph-legend i.topic {
  background: #a19879;
}
.graph-legend i.publication {
  background: #b79065;
}
.graph-legend i.subscription {
  background: #789d93;
}
.graph-controls {
  gap: 5px;
}
.graph-controls button {
  min-width: 28px;
  height: 28px;
  padding: 0 8px;
  border: 1px solid #dfe5d8;
  border-radius: 5px;
  color: #6d7863;
  background: #fff;
  cursor: pointer;
  font-size: 11px;
}
.graph-controls button:hover {
  color: #3456a0;
  border-color: #a6b4d9;
  background: #f3f5fc;
}
.graph-controls span {
  min-width: 40px;
  text-align: center;
  color: #7f8b73;
  font:
    10px Consolas,
    monospace;
}
.graph-controls .physics-toggle.active {
  color: #5267a5;
  border-color: #d3dcf0;
  background: #f2f4fb;
}
.force-graph {
  position: relative;
  width: 100%;
  height: 430px;
}
.has-inspector .force-graph {
  width: calc(100% - 260px);
}
.node-inspector {
  position: absolute;
  z-index: 4;
  top: 72px;
  right: 14px;
  bottom: 40px;
  width: 238px;
  padding: 16px;
  overflow: auto;
  border: 1px solid #e0e5da;
  border-radius: 7px;
  background: #fff;
  box-shadow: 0 5px 15px #202a2e08;
}
.inspector-heading {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  gap: 10px;
  padding-bottom: 13px;
  border-bottom: 1px solid #e7ebe2;
}
.inspector-heading small,
.inspector-heading strong {
  display: block;
}
.inspector-heading small {
  color: #97a18d;
  font-size: 10px;
}
.inspector-heading strong {
  margin-top: 5px;
  color: #37452d;
  font-size: 14px;
  overflow-wrap: anywhere;
}
.inspector-heading button {
  width: 26px;
  height: 26px;
  border: 0;
  border-radius: 5px;
  color: #89967d;
  background: #f6f8f2;
  cursor: pointer;
}
.node-inspector dl {
  margin: 8px 0 0;
}
.node-inspector dl div {
  padding: 10px 0;
  border-bottom: 1px solid #edf0e9;
}
.node-inspector dt {
  color: #929f84;
  font-size: 11px;
}
.node-inspector dd {
  margin: 5px 0 0;
  color: #58654d;
  font:
    12px Consolas,
    monospace;
  overflow-wrap: anywhere;
}
.node-inspector dd.qos-value {
  white-space: pre-wrap;
  word-break: break-word;
  font-family: ui-monospace, SFMono-Regular, Consolas, monospace;
  font-size: 12px;
  line-height: 1.45;
  max-height: 240px;
  overflow: auto;
}
.node-actions {
  margin-top: 16px;
  padding-top: 14px;
  border-top: 1px solid #e7ebe2;
}
.action-caption {
  display: block;
  margin-bottom: 9px;
  color: #97a18d;
  font-size: 10px;
}
.action-buttons {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 7px;
}
.action-buttons button {
  min-height: 30px;
  padding: 5px 7px;
  font-size: 11px;
}
.node-action-form {
  display: grid;
  gap: 9px;
  margin-top: 11px;
  padding: 10px;
  border: 1px solid #e1e7dc;
  border-radius: 6px;
  background: #fafbf8;
}
.node-action-form label {
  display: grid;
  gap: 5px;
  color: #76816d;
  font-size: 11px;
}
.node-action-form input,
.node-action-form textarea {
  width: 100%;
  box-sizing: border-box;
  padding: 7px 8px;
  border: 1px solid #dce3d7;
  border-radius: 4px;
  color: #3f4b38;
  background: #fff;
  font: 11px Consolas, monospace;
}
.node-action-form textarea {
  min-height: 92px;
  resize: vertical;
}
.node-action-form .primary-button {
  min-height: 31px;
  padding: 6px 9px;
  font-size: 11px;
}
.pin-control {
  width: 100%;
  margin-top: 12px;
  padding: 8px;
  border: 1px solid #d5dded;
  border-radius: 5px;
  color: #5267a5;
  background: #f3f5fc;
  cursor: pointer;
  font-size: 12px;
}
.graph-hint {
  position: absolute;
  right: 17px;
  bottom: 12px;
  z-index: 3;
  color: #959f8b;
  font-size: 10px;
  pointer-events: none;
}
.physics-status {
  margin-right: 14px;
  color: #7e8e6f;
}
.physics-status::before {
  content: '';
  display: inline-block;
  width: 5px;
  height: 5px;
  margin-right: 5px;
  border-radius: 50%;
  background: #a3ad99;
}
.physics-status.settling::before {
  background: #667ec8;
}
.graph-empty {
  position: absolute;
  left: 50%;
  bottom: 52px;
  transform: translateX(-50%);
  color: #929f84;
  font-size: 12px;
  pointer-events: none;
  text-align: center;
  width: 90%;
}
@media (max-width: 900px) {
  .has-inspector .force-graph {
    width: 100%;
  }
  .node-inspector {
    top: auto;
    bottom: 39px;
    max-height: 240px;
  }
  .graph-hint {
    left: 14px;
    right: 14px;
    line-height: 1.6;
  }
}
</style>
