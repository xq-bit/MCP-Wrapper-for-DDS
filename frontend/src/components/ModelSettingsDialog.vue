<script setup>
import { computed, nextTick, onBeforeUnmount, onMounted, reactive, ref, watch } from 'vue'
import { useAnimate, useReducedMotion } from 'motion-v'
import UiIcon from './UiIcon.vue'

const emit = defineEmits(['close', 'saved'])
const [dialog, animate] = useAnimate()
const reduced = useReducedMotion()
const current = ref(null)
const draft = reactive({ base_url: '', model: '', api_key: '' })
const loading = ref(true)
const saving = ref(false)
const error = ref('')
const revealKey = ref(false)
const closing = ref(false)
const addressChanged = computed(
  () => current.value && draft.base_url.trim().replace(/\/+$/, '') !== current.value.base_url,
)
let previousFocus
let motion
const stopMotion = () => motion?.complete()
watch(reduced, stopMotion)

async function request(path, body) {
  const response = await fetch(
    path,
    body === undefined
      ? {}
      : {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(body),
        },
  )
  const result = await response.json()
  if (!response.ok || result.ok === false) throw new Error(result.error || '模型配置请求失败')
  return result
}

function populate(result) {
  current.value = result
  draft.base_url = result.base_url
  draft.model = result.model
  draft.api_key = ''
  revealKey.value = false
}

async function load() {
  loading.value = true
  error.value = ''
  try {
    const result = await request('/api/settings/model')
    populate(result)
    error.value = result.error || ''
  } catch {
    error.value = '无法读取模型配置，请确认 Web 服务已更新并启动。'
  } finally {
    loading.value = false
  }
}

async function save(reset = false) {
  error.value = ''
  if (!reset && addressChanged.value && current.value?.api_key_configured && !draft.api_key.trim()) {
    error.value = '更换服务地址时，请重新填写对应的 API Key。'
    return
  }
  saving.value = true
  try {
    const result = await request(
      reset ? '/api/settings/model/reset' : '/api/settings/model',
      reset ? {} : { ...draft },
    )
    populate(result)
    emit('saved', result, reset)
    await dismiss()
  } catch (failure) {
    // Only the backend's safe validation text is displayed; never log request bodies.
    error.value = failure.message
  } finally {
    saving.value = false
  }
}

async function dismiss() {
  if (closing.value) return
  closing.value = true
  motion?.cancel()
  if (!reduced.value && dialog.value) {
    motion = animate(
      dialog.value,
      { opacity: [1, 0], transform: ['translateY(0) scale(1)', 'translateY(5px) scale(.99)'] },
      { duration: 0.14, ease: 'easeOut' },
    )
    try {
      await motion
    } catch {
      /* Reduced motion or unmount cancels the exit. */
    }
  }
  if (dialog.value?.isConnected) emit('close')
}
function close() {
  if (!saving.value) dismiss()
}
onMounted(() => {
  previousFocus = document.activeElement
  dialog.value.showModal()
  if (!reduced.value) {
    motion = animate(
      dialog.value,
      { opacity: [0, 1], transform: ['translateY(10px) scale(.985)', 'translateY(0) scale(1)'] },
      { duration: 0.26, ease: [0.22, 1, 0.36, 1] },
    )
  }
  load()
})
onBeforeUnmount(() => {
  stopMotion()
  draft.api_key = ''
  dialog.value?.close()
  nextTick(() => {
    const details = previousFocus?.closest('details')
    if (details && !details.open) details.querySelector('summary')?.focus()
    else if (previousFocus?.isConnected) previousFocus.focus()
  })
})
</script>

<template>
  <dialog
    ref="dialog"
    class="model-settings-dialog"
    :inert="closing"
    aria-labelledby="model-settings-title"
    @cancel.prevent="close"
    @click.self="close"
  >
    <form @submit.prevent="save()">
      <header class="settings-heading">
        <div>
          <span class="section-caption">MODEL CONNECTION</span>
          <h2 id="model-settings-title">模型设置</h2>
        </div>
        <button
          type="button"
          class="icon-button"
          aria-label="关闭模型设置"
          :disabled="saving"
          autofocus
          @click="close"
        >
          <UiIcon name="close" />
        </button>
      </header>
      <div class="settings-body">
        <p class="settings-intro">连接你的模型服务。所有对话从下一条消息起使用新配置。</p>
        <div v-if="loading" class="settings-loading">
          <UiIcon name="loader" class="spinning" />正在读取配置…
        </div>
        <template v-else-if="current">
          <div class="settings-source">
            <span
              ><i class="status-dot" :class="{ online: current.api_key_configured }"></i
              >{{ current.source === 'local' ? '使用本机配置' : '使用环境配置' }}</span
            ><small>{{ current.api_key_configured ? 'API Key 已配置' : '尚未配置 API Key' }}</small>
          </div>
          <fieldset :disabled="saving">
            <label
              >Base URL<input
                v-model="draft.base_url"
                aria-label="Base URL"
                type="url"
                required
                maxlength="2048"
                placeholder="https://api.siliconflow.cn/v1"
                autocomplete="off"
                spellcheck="false"
              /><span class="settings-hint"
                >填写 API 根地址，例如 /v1；支持 Chat Completions 兼容服务。</span
              ></label
            >
            <label
              >模型名称<input
                v-model="draft.model"
                aria-label="模型名称"
                required
                maxlength="200"
                placeholder="Pro/zai-org/GLM-5.1"
                autocomplete="off"
                spellcheck="false"
            /></label>
            <label
              >API Key
              <div class="settings-secret">
                <input
                  v-model="draft.api_key"
                  aria-label="API Key"
                  :type="revealKey ? 'text' : 'password'"
                  :required="!current.api_key_configured || addressChanged"
                  maxlength="4096"
                  :placeholder="current.api_key_configured ? '已配置，留空保持现有密钥' : '输入 API Key'"
                  autocomplete="new-password"
                  spellcheck="false"
                /><button
                  type="button"
                  class="icon-button"
                  :aria-label="revealKey ? '隐藏 API Key' : '显示 API Key'"
                  :aria-pressed="revealKey"
                  @click="revealKey = !revealKey"
                >
                  <UiIcon :name="revealKey ? 'eyeOff' : 'eye'" :size="17" />
                </button>
              </div>
              <span class="settings-hint">{{
                addressChanged && current.api_key_configured
                  ? '更换服务地址后，请填写对应的密钥。'
                  : '保存后不回显密钥；已有密钥不会填入浏览器。'
              }}</span></label
            >
          </fieldset>
        </template>
        <p v-if="error" class="settings-error" role="alert">{{ error }}</p>
        <button v-if="!loading && !current" type="button" class="text-button" @click="load">
          重新读取<UiIcon name="refresh" :size="14" />
        </button>
      </div>
      <footer class="settings-footer">
        <button
          type="button"
          class="text-button"
          :disabled="loading || saving || !current || (current.source !== 'local' && !current.error)"
          @click="save(true)"
        >
          恢复环境配置</button
        ><button type="submit" class="primary-button" :disabled="loading || saving || !current">
          <UiIcon v-if="saving" name="loader" class="spinning" :size="16" />{{
            saving ? '正在保存…' : '保存设置'
          }}<UiIcon v-if="!saving" name="check" :size="16" />
        </button>
      </footer>
    </form>
  </dialog>
</template>

<style scoped>
.model-settings-dialog {
  width: min(560px, calc(100vw - 32px));
  max-height: calc(100dvh - 32px);
  padding: 0;
  border: 1px solid var(--line);
  border-radius: 12px;
  color: var(--ink);
  background: var(--paper);
  box-shadow: 0 20px 70px #25302426;
}
.model-settings-dialog::backdrop {
  background: #252b2740;
}
.settings-heading {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 28px 32px 22px;
  border-bottom: 1px solid var(--line);
}
.settings-heading h2 {
  font-size: 25px;
  margin-top: 9px;
}
.settings-body {
  padding: 24px 32px 30px;
}
.settings-intro {
  font-size: 13px;
  line-height: 1.8;
  color: var(--muted);
}
.settings-source {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  padding: 15px 0;
  margin: 8px 0 17px;
  border-bottom: 1px solid var(--line);
  font-size: 12px;
}
.settings-source > span {
  display: inline-flex;
  align-items: center;
  gap: 8px;
}
.settings-source small {
  font-size: 11px;
  color: var(--muted);
}
fieldset {
  border: 0;
  padding: 0;
  margin: 0;
  min-width: 0;
  display: grid;
  gap: 22px;
}
label {
  color: var(--ink);
  font-size: 13px;
}
input {
  height: 44px;
}
.settings-hint {
  color: var(--muted);
  font-size: 11px;
  font-weight: 400;
  line-height: 1.7;
}
.settings-secret {
  position: relative;
}
.settings-secret input {
  padding-right: 45px;
}
.settings-secret button {
  position: absolute;
  right: 5px;
  top: 5px;
}
.settings-error {
  font-size: 12px;
  line-height: 1.8;
  color: var(--danger);
  background: #fbf0ee;
  border-left: 2px solid var(--danger);
  padding: 10px 14px;
  margin-top: 20px;
  border-radius: 5px;
  overflow-wrap: anywhere;
}
.settings-footer {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 20px;
  padding: 20px 32px;
  background: var(--canvas);
  border-top: 1px solid var(--line);
}
.settings-footer > .text-button {
  color: var(--muted);
}
.settings-loading {
  min-height: 200px;
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 12px;
  color: var(--muted);
  font-size: 13px;
}
@media (max-width: 700px) {
  .settings-heading {
    padding: 23px 22px 18px;
  }
  .settings-body {
    padding: 20px 22px 24px;
  }
  .settings-footer {
    padding: 18px 22px;
  }
}
</style>
