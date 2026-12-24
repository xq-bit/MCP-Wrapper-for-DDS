<script setup>
import { computed, defineAsyncComponent, watch } from 'vue'
import UiIcon from './UiIcon.vue'
import SelectionIndicator from './SelectionIndicator.vue'
import KineticText from './KineticText.vue'
import { vReveal } from '../motion.js'
const CodeEditor = defineAsyncComponent(() => import('./CodeEditor.vue'))
const props = defineProps({
  forms: Object,
  loading: Boolean,
  adapterUploadBusy: Boolean,
  adapterFileName: String,
  participants: Array,
  adapters: Array,
  topics: { type: Array, default: () => [] },
})
const emit = defineEmits(['action', 'upload', 'publish'])
const tab = defineModel('tab', { default: 'setup' })
const step = defineModel('step', { default: 'participant' })
const steps = [
  { id: 'participant', title: '域参与者', detail: 'DomainParticipant', icon: 'network' },
  { id: 'adapter', title: '数据类型', detail: 'IDL 数据类型', icon: 'file' },
  { id: 'topic', title: '主题', detail: 'Topic', icon: 'layers' },
  { id: 'endpoints', title: '发布与订阅端点', detail: 'Endpoints', icon: 'radio' },
]
const cleanup = [
  {
    name: 'Reader',
    group: 'endpoint',
    key: 'reader_id',
    action: 'delete_datareader',
    parameter: 'reader_id',
  },
  {
    name: 'Writer',
    group: 'endpoint',
    key: 'writer_id',
    action: 'delete_datawriter',
    parameter: 'writer_id',
  },
  {
    name: 'Subscriber',
    group: 'endpoint',
    key: 'subscriber_id',
    action: 'delete_subscriber',
    parameter: 'subscriber_id',
  },
  {
    name: 'Publisher',
    group: 'endpoint',
    key: 'publisher_id',
    action: 'delete_publisher',
    parameter: 'publisher_id',
  },
  { name: 'Topic', group: 'endpoint', key: 'topic_id', action: 'delete_topic', parameter: 'topic_id' },
  {
    name: '数据类型',
    group: 'adapter',
    key: 'type_name',
    action: 'unload_type_adapter',
    parameter: 'type_name',
  },
  {
    name: 'Participant',
    group: 'endpoint',
    key: 'participant_id',
    action: 'delete_domain_participant',
    parameter: 'participant_id',
  },
]
const act = (action, params, title) => emit('action', action, params, title)
const topicOptions = computed(() => props.topics ?? [])
const topicIdByName = (name) => topicOptions.value.find((topic) => topic.topic_name === name)?.topic_id
watch(
  topicOptions,
  (items) => {
    // 主题列表会随着当前 Participant 切换而刷新；如果当前名称不属于新列表，
    // 自动选择第一个可用主题，避免提交一个已经不存在的 topic_id。
    if (!items.some((topic) => topic.topic_name === props.forms.endpoint.topic_name)) {
      props.forms.endpoint.topic_name = items[0]?.topic_name ?? ''
    }
  },
  { immediate: true },
)
</script>

<template>
  <div class="entity-workbench">
    <div class="tab-strip" aria-label="实体操作分类">
      <button
        v-for="item in [
          { id: 'setup', name: '资源配置', icon: 'settings' },
          { id: 'data', name: '数据收发', icon: 'radio' },
          { id: 'cleanup', name: '资源回收', icon: 'trash' },
        ]"
        :key="item.id"
        :class="{ active: tab === item.id }"
        :aria-pressed="tab === item.id"
        @click="tab = item.id"
      >
        <UiIcon :name="item.icon" :size="16" />{{ item.name }}
        <SelectionIndicator v-if="tab === item.id" layout-id="entity-category" />
      </button>
    </div>

    <div v-show="tab === 'setup'" class="setup-layout">
      <aside class="setup-steps">
        <span class="section-caption">资源结构</span>
        <button
          v-for="(item, index) in steps"
          :key="item.id"
          :class="{ active: step === item.id }"
          :aria-pressed="step === item.id"
          @click="step = item.id"
        >
          <span class="step-index">0{{ index + 1 }}</span
          ><span
            ><strong>{{ item.title }}</strong
            ><small>{{ item.detail }}</small></span
          ><UiIcon name="chevronRight" :size="15" />
          <SelectionIndicator v-if="step === item.id" layout-id="entity-step" />
        </button>
        <div class="resource-note">
          <UiIcon name="network" :size="22" /><span>同一参与者下的资源<br />共享 DDS 通信上下文。</span>
        </div>
      </aside>
      <div v-reveal="step" class="setup-content">
        <section v-if="step === 'participant'" class="configuration-form">
          <div class="form-title">
            <span class="section-caption">01 / PARTICIPANT</span>
            <KineticText text="建立通信域" :replay="tab" />
            <p>创建域参与者，作为主题与端点的资源入口。</p>
          </div>
          <label
            >域号 <span class="field-type">Domain ID · 0–232</span
            ><input v-model.number="forms.participant.domain_id" type="number" min="0" max="232"
          /></label>
          <div class="form-actions">
            <button
              class="primary-button"
              :disabled="loading"
              @click="act('create_domain_participant', forms.participant, '创建 Participant')"
            >
              创建参与者<UiIcon name="arrowRight" :size="16" />
            </button>
          </div>
          <div class="existing-resources">
            <span class="section-caption">当前参与者 · {{ participants.length }}</span>
            <div v-if="!participants.length" class="inline-empty">还没有参与者</div>
            <div v-for="p in participants" :key="p.participant_id" class="resource-row">
              <UiIcon name="network" /><strong>#{{ p.participant_id }}</strong
              ><span>域 {{ p.domain_id }}</span
              ><span class="pill success">{{ p.state }}</span>
            </div>
          </div>
        </section>
        <section v-else-if="step === 'adapter'" class="configuration-form">
          <div class="form-title">
            <span class="section-caption">02 / DATA TYPE</span>
            <KineticText text="接入数据类型" :replay="tab" />
            <p>填写 IDL 类型名称，系统会从 work 目录自动找到并加载对应 DLL。</p>
          </div>
          <label
            >数据类型名称<input v-model="forms.adapter.type_name" placeholder="例如 SensorData"
          /></label>
          <div class="form-actions">
            <button
              class="primary-button"
              :disabled="loading || !forms.adapter.type_name.trim()"
              @click="act('load_type_adapter', { type_name: forms.adapter.type_name }, '接入数据类型')"
            >
              接入类型<UiIcon name="arrowRight" :size="16" />
            </button>
          </div>
        </section>
        <section v-else-if="step === 'topic'" class="configuration-form">
          <div class="form-title">
            <span class="section-caption">03 / TOPIC</span>
            <KineticText text="定义消息主题" :replay="tab" />
            <p>为数据类型指定一个通信主题。</p>
          </div>
          <div class="inline-fields">
            <label>参与者 ID<input v-model.number="forms.topic.participant_id" type="number" min="1" /></label
            ><label
              >数据类型<select v-model="forms.topic.type_name">
                <option value="" disabled>选择已接入的数据类型</option>
                <option v-for="adapter in adapters" :key="adapter.type_name" :value="adapter.type_name">
                  {{ adapter.type_name }}
                </option>
              </select></label
            >
          </div>
          <label>主题名称<input v-model="forms.topic.topic_name" placeholder="SENSOR_DATA" /></label>
          <div class="form-actions">
            <button
              class="primary-button"
              :disabled="loading"
              @click="act('create_topic', forms.topic, '创建 Topic')"
            >
              创建 Topic<UiIcon name="arrowRight" :size="16" />
            </button>
          </div>
        </section>
        <section v-else class="configuration-form endpoints-form">
          <div class="form-title">
            <span class="section-caption">04 / ENDPOINTS</span>
            <KineticText text="连接发布与订阅" :replay="tab" />
            <p>创建容器，再将读写端点绑定到主题。</p>
          </div>
          <label
            >参与者 ID<input v-model.number="forms.endpoint.participant_id" type="number" min="1"
          /></label>
          <div class="endpoint-columns">
            <div>
              <h3><UiIcon name="arrowUpRight" />发布链路</h3>
              <button
                class="secondary-button full-width"
                :disabled="loading"
                @click="
                  act('create_publisher', { participant_id: forms.endpoint.participant_id }, '创建 Publisher')
                "
              >
                <UiIcon name="plus" :size="16" />Publisher
              </button>
              <div class="inline-fields">
                <label
                  >Publisher ID<input
                    v-model.number="forms.endpoint.publisher_id"
                    type="number"
                    min="1" /></label
                ><label
                  >Topic<select v-model="forms.endpoint.topic_name">
                    <option value="" disabled>选择 Topic</option>
                    <option v-for="topic in topicOptions" :key="topic.topic_id" :value="topic.topic_name">
                      {{ topic.topic_name }}
                    </option>
                  </select></label
                >
              </div>
              <button
                class="primary-button full-width"
                :disabled="loading || !topicIdByName(forms.endpoint.topic_name)"
                @click="
                  act(
                    'create_datawriter',
                    {
                      publisher_id: forms.endpoint.publisher_id,
                      topic_id: topicIdByName(forms.endpoint.topic_name),
                    },
                    '创建 DataWriter',
                  )
                "
              >
                创建 DataWriter
              </button>
            </div>
            <div>
              <h3><UiIcon name="arrowDown" />订阅链路</h3>
              <button
                class="secondary-button full-width"
                :disabled="loading"
                @click="
                  act(
                    'create_subscriber',
                    { participant_id: forms.endpoint.participant_id },
                    '创建 Subscriber',
                  )
                "
              >
                <UiIcon name="plus" :size="16" />Subscriber
              </button>
              <div class="inline-fields">
                <label
                  >Subscriber ID<input
                    v-model.number="forms.endpoint.subscriber_id"
                    type="number"
                    min="1" /></label
                ><label
                  >Topic<select v-model="forms.endpoint.topic_name">
                    <option value="" disabled>选择 Topic</option>
                    <option v-for="topic in topicOptions" :key="topic.topic_id" :value="topic.topic_name">
                      {{ topic.topic_name }}
                    </option>
                  </select></label
                >
              </div>
              <button
                class="primary-button full-width"
                :disabled="loading || !topicIdByName(forms.endpoint.topic_name)"
                @click="
                  act(
                    'create_datareader',
                    {
                      subscriber_id: forms.endpoint.subscriber_id,
                      topic_id: topicIdByName(forms.endpoint.topic_name),
                    },
                    '创建 DataReader',
                  )
                "
              >
                创建 DataReader
              </button>
            </div>
          </div>
        </section>
      </div>
    </div>

    <div v-if="tab === 'data'" v-reveal class="data-workspace">
      <section class="publish-workspace">
        <div class="panel-heading">
          <div>
            <span class="section-caption">PUBLISH</span>
            <h2>发布样本</h2>
          </div>
          <UiIcon name="arrowUpRight" :size="24" />
        </div>
        <div class="data-fields">
          <label>Writer ID<input v-model.number="forms.publish.writer_id" type="number" min="1" /></label
          ><span class="file-tag">payload.json</span>
        </div>
        <CodeEditor v-model="forms.publish.json" language="json" label="发布 JSON 样本" />
        <div class="form-actions">
          <button class="primary-button" :disabled="loading" @click="emit('publish')">
            发布数据<UiIcon name="arrowUpRight" :size="16" />
          </button>
        </div>
      </section>
      <section class="receive-workspace">
        <div class="panel-heading">
          <div>
            <span class="section-caption">SUBSCRIBE</span>
            <h2>接收样本</h2>
          </div>
          <UiIcon name="arrowDown" :size="24" />
        </div>
        <div class="receive-fields">
          <label>Reader ID<input v-model.number="forms.take.reader_id" type="number" min="1" /></label
          ><label
            >等待时间 <span class="field-type">毫秒</span
            ><input v-model.number="forms.take.timeout_ms" type="number" min="0" max="600000"
          /></label>
          <div class="receive-mode">
            <UiIcon name="radio" :size="28" /><strong>{{
              forms.take.timeout_ms > 0 ? '异步等待' : '立即取样'
            }}</strong>
            <p>
              {{
                forms.take.timeout_ms > 0 ? '接收进度与结果会出现在后台任务中。' : '立即返回当前可用样本。'
              }}
            </p>
          </div>
          <button
            class="primary-button full-width"
            :disabled="loading"
            @click="act('take_data', forms.take, '接收数据')"
          >
            开始接收<UiIcon name="arrowDown" :size="16" />
          </button>
        </div>
      </section>
    </div>

    <section v-if="tab === 'cleanup'" v-reveal class="cleanup-workspace">
      <div class="form-title">
        <span class="section-caption">RESOURCE LIFECYCLE</span>
        <h2>回收资源</h2>
        <p>从读写端点开始，按依赖顺序释放资源。</p>
      </div>
      <div class="cleanup-table">
        <div v-for="(item, index) in cleanup" :key="item.key" class="cleanup-row">
          <span class="step-index">0{{ index + 1 }}</span
          ><strong>{{ item.name }}</strong
          ><label
            ><span class="sr-only">{{ item.name }} {{ item.group === 'adapter' ? '类型名称' : 'ID' }}</span
            ><input
              v-model="forms[item.group][item.key]"
              :type="item.group === 'adapter' ? 'text' : 'number'"
              :min="item.group === 'adapter' ? undefined : 1" /></label
          ><button
            class="danger-button"
            :disabled="loading"
            @click="
              act(
                item.action,
                {
                  [item.parameter]:
                    item.group === 'adapter'
                      ? forms[item.group][item.key]
                      : Number(forms[item.group][item.key]),
                },
                `${item.group === 'adapter' ? '卸载' : '删除'} ${item.name}`,
              )
            "
          >
            <UiIcon name="trash" :size="15" />{{ item.group === 'adapter' ? '卸载' : '删除' }} {{ item.name }}
          </button>
        </div>
      </div>
    </section>
  </div>
</template>
