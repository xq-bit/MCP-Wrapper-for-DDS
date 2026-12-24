<script setup>
// DDSService 资源监控视图。所有数值来自后端 MetricsManager，本组件只负责展示。
import { computed } from 'vue'

const props = defineProps({ metrics: { type: Object, default: () => ({}) } })

const available = computed(() => props.metrics?.ok === true)
const service = computed(() => props.metrics?.service ?? {})
const resources = computed(() => props.metrics?.dds_resources ?? {})
const tasks = computed(() => props.metrics?.tasks ?? {})
const events = computed(() => props.metrics?.events ?? {})
const control = computed(() => props.metrics?.control_plane ?? {})
const operations = computed(() => control.value.operations ?? [])
const cpuPercent = computed(() => Math.min(100, Math.max(0, Number(service.value.cpu_percent) || 0)))
// 工作集与历史峰值的比例只用于可视化当前/峰值关系，不能当作整机内存占用率。
const memoryPeakPercent = computed(() => {
  const current = Number(service.value.working_set_bytes) || 0
  const peak = Number(service.value.peak_working_set_bytes) || 0
  return peak > 0 ? Math.min(100, current * 100 / peak) : 0
})
const taskTotal = computed(() => Number(tasks.value.queued || 0) + Number(tasks.value.running || 0) + Number(tasks.value.succeeded || 0) + Number(tasks.value.failed || 0) + Number(tasks.value.cancelled || 0))
const controlTotal = computed(() => Number(control.value.requests) || 0)
const controlSuccessPercent = computed(() => controlTotal.value ? Math.round((Number(control.value.succeeded) || 0) * 100 / controlTotal.value) : 0)
const entityRows = computed(() => {
  const rows = [
    ['域', resources.value.domain_count], ['参与者', resources.value.participant_count],
    ['Topic', resources.value.topic_count], ['Publisher', resources.value.publisher_count],
    ['Subscriber', resources.value.subscriber_count], ['Writer', resources.value.writer_count],
    ['Reader', resources.value.reader_count], ['数据类型', resources.value.adapter_count],
  ].map(([label, value]) => ({ label, value: Number(value) || 0 }))
  return rows
})

const maxOperationRequests = computed(() => Math.max(1, ...operations.value.map((item) => Number(item.requests) || 0)))

// 操作图表按请求总数显示长度，再用绿色/红色分段表示成功与失败。
function operationTrackStyle(item) {
  const requests = Number(item.requests) || 0
  return { width: `${requests ? Math.max(6, requests * 100 / maxOperationRequests.value) : 0}%` }
}

function operationPartStyle(item, part) {
  const requests = Number(item.requests) || 0
  const value = Number(item[part]) || 0
  return { width: `${requests ? value * 100 / requests : 0}%` }
}

// 以 conic-gradient 绘制无需额外图表依赖的环形仪表。
function ringStyle(value, color) {
  const amount = Math.min(100, Math.max(0, Number(value) || 0))
  return { background: `conic-gradient(${color} ${amount}%, #e8eee9 0)` }
}

// 把后端统一使用的字节数转换成紧凑显示单位。
function bytes(value) {
  let size = Number(value) || 0
  const units = ['B', 'KB', 'MB', 'GB']
  let index = 0
  while (size >= 1024 && index < units.length - 1) { size /= 1024; index += 1 }
  return `${size.toFixed(index === 0 ? 0 : 1)} ${units[index]}`
}

// 将毫秒运行时间压缩为天、小时和分钟。
function uptime(value) {
  let seconds = Math.floor((Number(value) || 0) / 1000)
  const days = Math.floor(seconds / 86400)
  seconds %= 86400
  const hours = Math.floor(seconds / 3600)
  const minutes = Math.floor((seconds % 3600) / 60)
  return [days ? `${days}天` : '', hours ? `${hours}时` : '', `${minutes}分`].filter(Boolean).join(' ')
}
</script>

<template>
  <article class="resource-monitor panel">
    <header class="monitor-heading">
      <div><h2>服务资源监控</h2><p>本次 DDSService 启动周期内的实时资源与累计运行指标</p></div>
      <span class="monitor-state" :class="{ unavailable: !available }">{{ available ? `运行中 · PID ${service.pid}` : '监控暂不可用' }}</span>
    </header>
    <p v-if="!available" class="monitor-error">
      后端返回：{{ metrics?.error || '没有返回监控数据' }}。请确认 DDSService 已使用包含资源监控的最新构建并重新启动。
    </p>

    <div class="monitor-visuals">
      <section class="gauge-card">
        <div class="ring" :style="ringStyle(cpuPercent, '#2e7d57')"><div><strong>{{ cpuPercent.toFixed(1) }}%</strong><small>CPU</small></div></div>
        <div><h3>进程 CPU</h3><p>两次采样间归一化占用</p></div>
      </section>
      <section class="memory-card">
        <div class="memory-lines">
          <div><span>当前工作集</span><strong>{{ bytes(service.working_set_bytes) }}</strong></div>
          <div class="memory-track"><i :style="{ width: `${memoryPeakPercent}%` }"></i></div>
          <div><span>历史峰值</span><strong>{{ bytes(service.peak_working_set_bytes) }}</strong></div>
          <div class="memory-track peak"><i></i></div>
        </div>
        <div><h3>进程内存</h3><p>当前值与本次服务启动后的历史峰值对比，不代表整机内存使用率。</p></div>
      </section>
      <section class="monitor-summary">
        <div><span>运行时间</span><strong>{{ uptime(service.uptime_ms) }}</strong></div>
        <div><span>执行线程</span><strong>{{ service.thread_count ?? 0 }}</strong><small>个</small></div>
        <div><span>系统句柄</span><strong>{{ service.handle_count ?? 0 }}</strong><small>个</small></div>
        <div><span>成功率</span><strong>{{ controlSuccessPercent }}%</strong><small>{{ controlTotal }} 次请求</small></div>
      </section>
    </div>

    <div class="monitor-details">
      <section class="monitor-block">
        <h3>DDS 实体</h3>
        <div class="entity-grid">
          <div v-for="row in entityRows" :key="row.label" class="entity-tile">
            <span class="entity-mark">{{ row.label.slice(0, 1) }}</span>
            <div><strong>{{ row.value }}</strong><small>{{ row.label }}</small></div>
          </div>
        </div>
        <p>类型注册 {{ resources.type_registration_count ?? 0 }} 次；持续接收 {{ resources.streaming_reader_count ?? 0 }} 个；等待接收 {{ resources.active_reader_wait_count ?? 0 }} 个。</p>
      </section>

      <section class="monitor-block capacity-block">
        <h3>后台容量</h3>
        <label>任务队列 <span>{{ tasks.queued ?? 0 }}/{{ tasks.queue_capacity ?? 0 }}</span></label>
        <progress :value="tasks.queued ?? 0" :max="tasks.queue_capacity || 1"></progress>
        <label>事件缓存 <span>{{ events.buffered ?? 0 }}/{{ events.capacity ?? 0 }}</span></label>
        <progress :value="events.buffered ?? 0" :max="events.capacity || 1"></progress>
        <div class="task-visual">
          <div class="task-stack" :title="`任务总数 ${taskTotal}`">
            <i class="queued" :style="{ width: `${taskTotal ? (tasks.queued || 0) * 100 / taskTotal : 0}%` }"></i>
            <i class="running" :style="{ width: `${taskTotal ? (tasks.running || 0) * 100 / taskTotal : 0}%` }"></i>
            <i class="succeeded" :style="{ width: `${taskTotal ? (tasks.succeeded || 0) * 100 / taskTotal : 0}%` }"></i>
            <i class="failed" :style="{ width: `${taskTotal ? (tasks.failed || 0) * 100 / taskTotal : 0}%` }"></i>
          </div>
          <div class="task-legend"><span><i class="queued"></i>排队 {{ tasks.queued ?? 0 }}</span><span><i class="running"></i>运行 {{ tasks.running ?? 0 }}</span><span><i class="succeeded"></i>完成 {{ tasks.succeeded ?? 0 }}</span><span><i class="failed"></i>失败 {{ tasks.failed ?? 0 }}</span></div>
        </div>
        <p>任务运行 {{ tasks.running ?? 0 }}，完成 {{ tasks.succeeded ?? 0 }}，失败 {{ tasks.failed ?? 0 }}，取消 {{ tasks.cancelled ?? 0 }}；事件累计写入 {{ events.pushed ?? 0 }}，淘汰 {{ events.evicted ?? 0 }}。</p>
      </section>
    </div>

    <details class="operation-metrics" open>
      <summary>查看各操作累计指标（{{ operations.length }} 类）</summary>
      <div class="operation-chart">
        <div v-for="item in operations" :key="`chart-${item.operation}`" class="operation-row">
          <div class="operation-label"><code>{{ item.operation }}</code><span>{{ item.requests }} 次</span></div>
          <div class="operation-track" :style="operationTrackStyle(item)">
            <i class="success" :style="operationPartStyle(item, 'succeeded')"></i>
            <i class="failed" :style="operationPartStyle(item, 'failed')"></i>
          </div>
          <small>成功 {{ item.succeeded }} · 失败 {{ item.failed }} · 平均 {{ item.average_duration_ms }} ms</small>
        </div>
      </div>
      <div class="operation-table-wrap">
        <table>
          <thead><tr><th>操作</th><th>请求</th><th>成功</th><th>失败</th><th>平均耗时</th><th>最大耗时</th><th>传输量</th></tr></thead>
          <tbody>
            <tr v-for="item in operations" :key="item.operation">
              <td><code>{{ item.operation }}</code></td><td>{{ item.requests }}</td><td>{{ item.succeeded }}</td><td>{{ item.failed }}</td>
              <td>{{ item.average_duration_ms }} ms</td><td>{{ item.max_duration_ms }} ms</td>
              <td>{{ bytes((item.request_bytes ?? 0) + (item.response_bytes ?? 0)) }}</td>
            </tr>
          </tbody>
        </table>
      </div>
    </details>
  </article>
</template>

<style scoped>
.resource-monitor { padding: 22px; }
.monitor-heading { display: flex; justify-content: space-between; align-items: flex-start; gap: 20px; }
.monitor-heading h2 { margin: 0; font-size: 21px; color: #182b21; }
.monitor-heading p, .monitor-block p { margin: 7px 0 0; color: #5a6961; font-size: 14px; line-height: 1.55; }
.monitor-state { border: 1px solid #b9d7c7; background: #edf7f1; color: #226143; border-radius: 999px; padding: 7px 12px; white-space: nowrap; font-size: 14px; }
.monitor-state.unavailable { border-color: #e2c9c1; background: #fff3ef; color: #9b412d; }
.monitor-error { margin: 14px 0 0; padding: 10px 12px; border-radius: 8px; background: #fff3ef; color: #8e3e2c; font-size: 14px; }
.monitor-visuals { display: grid; grid-template-columns: minmax(220px, 1fr) minmax(250px, 1.1fr) minmax(300px, 1.4fr); gap: 12px; margin-top: 18px; }
.gauge-card { border: 1px solid #dfe7e2; border-radius: 12px; padding: 14px; display: flex; align-items: center; gap: 14px; background: #fbfcfb; }
.ring { width: 82px; height: 82px; border-radius: 50%; padding: 7px; flex: 0 0 auto; box-sizing: border-box; }
.ring > div { width: 100%; height: 100%; display: grid; place-content: center; text-align: center; border-radius: 50%; background: #fff; }
.ring strong { color: #193b2a; font-size: 20px; line-height: 1; }
.ring small { color: #65736b; font-size: 11px; margin-top: 4px; }
.gauge-card h3 { margin: 0; font-size: 15px; color: #243c2f; }
.gauge-card p { margin: 6px 0 0; color: #65736b; font-size: 12px; line-height: 1.4; }
.memory-card { border: 1px solid #dfe7e2; border-radius: 12px; padding: 14px; display: flex; align-items: center; gap: 14px; background: #fbfcfb; }
.memory-lines { flex: 1 1 150px; min-width: 150px; }
.memory-lines > div:not(.memory-track) { display: flex; justify-content: space-between; align-items: baseline; gap: 8px; color: #65736b; font-size: 12px; }
.memory-lines strong { color: #193b2a; font-size: 15px; }
.memory-track { height: 9px; margin: 5px 0 8px; border-radius: 99px; background: #e6eee8; overflow: hidden; }
.memory-track i { display: block; height: 100%; border-radius: inherit; background: linear-gradient(90deg, #8eb8dd, #4b8cc8); }
.memory-track.peak i { width: 100%; background: #d8e2eb; }
.memory-card h3 { margin: 0; font-size: 15px; color: #243c2f; }
.memory-card p { margin: 6px 0 0; max-width: 170px; color: #65736b; font-size: 12px; line-height: 1.4; }
.monitor-summary { border: 1px solid #dfe7e2; border-radius: 12px; padding: 12px 15px; display: grid; grid-template-columns: repeat(2, 1fr); gap: 10px 18px; background: #f5f9f6; }
.monitor-summary div { display: flex; align-items: baseline; gap: 7px; flex-wrap: wrap; }
.monitor-summary span, .monitor-summary small { color: #65736b; font-size: 12px; }
.monitor-summary strong { color: #193b2a; font-size: 18px; }
.monitor-details { display: grid; grid-template-columns: minmax(0, 1.25fr) minmax(300px, .75fr); gap: 14px; margin-top: 14px; }
.monitor-block { border: 1px solid #e2e8e4; border-radius: 12px; padding: 16px; }
.monitor-block h3 { margin: 0 0 12px; font-size: 16px; color: #243c2f; }
.entity-grid { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 8px; }
.entity-tile { display: flex; align-items: center; gap: 8px; min-width: 0; padding: 9px; border: 1px solid #e4ebe6; border-radius: 9px; background: #fbfdfb; }
.entity-mark { display: grid; place-items: center; width: 27px; height: 27px; flex: 0 0 auto; border-radius: 50%; background: #e4f1e9; color: #2e7d57; font-size: 12px; font-weight: 700; }
.entity-tile div { min-width: 0; }
.entity-tile strong { display: block; color: #216544; font-size: 18px; line-height: 1.05; }
.entity-tile small { display: block; margin-top: 3px; overflow: hidden; color: #536159; font-size: 11px; text-overflow: ellipsis; white-space: nowrap; }
.capacity-block label { display: flex; justify-content: space-between; color: #3d5046; font-size: 14px; margin-top: 8px; }
.capacity-block progress { width: 100%; height: 9px; accent-color: #2e7d57; }
.task-visual { margin-top: 14px; }
.task-stack { display: flex; height: 13px; overflow: hidden; border-radius: 99px; background: #e8eee9; }
.task-stack i { min-width: 0; transition: width 240ms ease; }
.task-stack .queued, .task-legend .queued { background: #d6a64d; }
.task-stack .running, .task-legend .running { background: #4b8cc8; }
.task-stack .succeeded, .task-legend .succeeded { background: #43a273; }
.task-stack .failed, .task-legend .failed { background: #d56b5a; }
.task-legend { display: flex; flex-wrap: wrap; gap: 6px 12px; margin-top: 8px; color: #65736b; font-size: 11px; }
.task-legend span { display: inline-flex; align-items: center; gap: 4px; }
.task-legend i { width: 7px; height: 7px; border-radius: 50%; }
.operation-metrics { margin-top: 15px; border-top: 1px solid #e1e7e3; padding-top: 13px; }
.operation-metrics summary { cursor: pointer; color: #315b45; font-weight: 600; }
.operation-chart { display: grid; gap: 10px; margin-top: 14px; }
.operation-row { display: grid; grid-template-columns: minmax(170px, 1fr) minmax(160px, 2.5fr) minmax(170px, 1fr); align-items: center; gap: 10px; }
.operation-label { display: flex; justify-content: space-between; gap: 8px; color: #536159; font-size: 12px; }
.operation-label code { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.operation-label span, .operation-row small { color: #65736b; font-size: 11px; white-space: nowrap; }
.operation-track { display: flex; height: 12px; min-width: 0; overflow: hidden; border-radius: 99px; background: #e7ece9; }
.operation-track i { display: block; height: 100%; min-width: 0; }
.operation-track .success { background: #43a273; }
.operation-track .failed { background: #d56b5a; }
.operation-table-wrap { overflow: auto; margin-top: 12px; max-height: 280px; }
.operation-table-wrap table { width: 100%; border-collapse: collapse; font-size: 14px; }
.operation-table-wrap th, .operation-table-wrap td { padding: 9px; border-bottom: 1px solid #edf0ee; text-align: left; white-space: nowrap; }
.operation-table-wrap code { font-size: 13px; }
@media (max-width: 1100px) { .monitor-visuals { grid-template-columns: repeat(2, 1fr); } .monitor-summary { grid-column: 1 / -1; } }
@media (max-width: 1050px) { .monitor-details { grid-template-columns: 1fr; } }
@media (max-width: 760px) { .operation-row { grid-template-columns: 1fr; gap: 5px; } .operation-row small { white-space: normal; } }
@media (max-width: 620px) { .monitor-heading { display: grid; } .monitor-visuals { grid-template-columns: 1fr; } .monitor-summary { grid-column: auto; } .entity-grid { grid-template-columns: repeat(2, minmax(0, 1fr)); } .memory-card { align-items: stretch; flex-direction: column; } .memory-card p { max-width: none; } }
</style>
