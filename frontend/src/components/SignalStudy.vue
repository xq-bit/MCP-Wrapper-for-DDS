<script setup>
import { onBeforeUnmount, onMounted, watch } from 'vue'
import { useAnimate, useReducedMotion } from 'motion-v'
import UiIcon from './UiIcon.vue'

// An abstract logical data space. Paths connect peers directly, without a broker node.
const [drawing, animate] = useAnimate()
const reduced = useReducedMotion()
let sequence
const stop = () => sequence?.complete()
function play() {
  stop()
  if (reduced.value || document.hidden) return
  sequence = animate([
    ['.signal-origin', { opacity: [0.55, 1, 0.55] }, { duration: 0.45 }],
    [
      '.signal-trace',
      { strokeDashoffset: [0.12, -1], opacity: [0, 1, 1, 0] },
      {
        at: 0.3,
        duration: 1.15,
        ease: 'linear',
        opacity: { times: [0, 0.08, 0.88, 1] },
      },
    ],
    ['.signal-destination', { opacity: [0.55, 1, 0.55] }, { at: 1.35, duration: 0.45 }],
  ])
}
watch(reduced, stop)
onMounted(() => {
  document.addEventListener('visibilitychange', stop)
  play()
})
onBeforeUnmount(() => {
  stop()
  document.removeEventListener('visibilitychange', stop)
})
</script>

<template>
  <figure ref="drawing" class="signal-study" @pointerenter="play" aria-label="DDS 发布订阅通信示意">
    <div class="signal-domain">
      <div class="signal-data-space" aria-hidden="true"></div>
      <span class="signal-label signal-label-writer">发布</span>
      <span class="signal-label signal-label-reader">订阅</span>
      <span class="signal-topic">主题</span>
      <svg
        class="signal-links"
        viewBox="0 0 400 236"
        preserveAspectRatio="none"
        fill="none"
        aria-hidden="true"
      >
        <g class="signal-routes">
          <path d="M48 88H352M48 172H352" />
          <path d="M48 88C175 88 225 172 352 172M48 172C175 172 225 88 352 88" />
          <path d="M309 84L314 88L309 92M309 168L314 172L309 176" />
        </g>
        <g class="signal-traces">
          <path class="signal-trace" pathLength="1" d="M48 88H352" />
          <path class="signal-trace" pathLength="1" d="M48 88C175 88 225 172 352 172" />
          <path class="signal-trace" pathLength="1" d="M48 172H352" />
          <path class="signal-trace" pathLength="1" d="M48 172C175 172 225 88 352 88" />
        </g>
      </svg>
      <template v-for="row in ['upper', 'lower']" :key="row">
        <span class="signal-node signal-writer" :class="row" aria-hidden="true">
          <span class="signal-origin"><i></i><i></i><i></i></span>
        </span>
        <span class="signal-node signal-reader" :class="row" aria-hidden="true">
          <span class="signal-destination"><i></i><i></i><i></i><i></i></span>
        </span>
      </template>
    </div>
    <button class="signal-replay" aria-label="重播 DDS 通信示意" title="重播" @click="play">
      <UiIcon name="refresh" :size="13" />
    </button>
  </figure>
</template>

<style scoped>
.signal-study {
  position: relative;
  margin: 0;
  width: 100%;
  align-self: center;
}
.signal-domain {
  position: relative;
  height: 236px;
}
.signal-data-space {
  position: absolute;
  top: 54px;
  bottom: 37px;
  left: 26%;
  right: 26%;
  border: 1px dashed #d6ddd4;
  border-radius: 9px;
  background: linear-gradient(90deg, #f8f9f500, #f2f4eea0, #f8f9f500);
}
.signal-label {
  position: absolute;
  top: 45px;
  transform: translateX(-50%);
  font-size: 12px;
  color: #69766e;
}
.signal-label-writer {
  left: 12%;
}
.signal-label-reader {
  left: 88%;
}
.signal-topic {
  position: absolute;
  left: 50%;
  top: 46px;
  transform: translateX(-50%);
  display: flex;
  align-items: baseline;
  gap: 6px;
  padding: 0 9px;
  background: #fff;
  font-size: 11px;
  white-space: nowrap;
  color: #69766e;
}
.signal-links {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
}
.signal-routes {
  stroke: #b7c4be;
  stroke-width: 1;
}
.signal-traces {
  stroke: #8f785b;
  stroke-width: 2.6;
  stroke-linecap: round;
}
.signal-trace {
  stroke-dasharray: 0.025 1;
  opacity: 0;
}
.signal-node {
  position: absolute;
  display: grid;
  place-items: center;
  width: 36px;
  height: 36px;
  transform: translate(-50%, -50%);
  border: 1px solid #cbd5ca;
  border-radius: 50%;
  background: #fff;
}
.signal-writer {
  left: 12%;
}
.signal-reader {
  left: 88%;
}
.signal-node.upper {
  top: 88px;
}
.signal-node.lower {
  top: 172px;
}
.signal-origin,
.signal-destination {
  display: grid;
  gap: 3px;
  opacity: 0.55;
}
.signal-origin i {
  display: block;
  width: 12px;
  height: 2px;
  background: #61785c;
  border-radius: 1px;
}
.signal-origin i:nth-child(2) {
  width: 8px;
}
.signal-destination {
  grid-template-columns: repeat(2, 4px);
}
.signal-destination i {
  width: 4px;
  height: 4px;
  border-radius: 1px;
  background: #61785c;
}
.signal-replay {
  position: absolute;
  bottom: 0;
  right: 0;
  display: grid;
  place-items: center;
  width: 28px;
  height: 28px;
  border: none;
  background: transparent;
  border-radius: 4px;
  color: #919a91;
}
.signal-replay:hover {
  background: #eff2ec;
  color: #52604f;
}
</style>
