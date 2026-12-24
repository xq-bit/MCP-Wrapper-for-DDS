<script setup>
import { onMounted, watch } from 'vue'
import { useAnimate, useReducedMotion } from 'motion-v'

const props = defineProps({ replay: String })
const [mark, animate] = useAnimate()
const reduced = useReducedMotion()
let drawing
function play() {
  drawing?.complete()
  if (reduced.value || document.hidden) return
  drawing = animate([
    [
      '.brand-outline',
      { strokeDashoffset: [1, 0], opacity: [0.5, 1] },
      { duration: 0.7, ease: [0.22, 1, 0.36, 1] },
    ],
    [
      '.brand-heart',
      { opacity: [0.2, 1], transform: ['translateX(-3px) scale(.8)', 'translateX(0) scale(1)'] },
      { duration: 0.5, at: 0.16, type: 'spring', bounce: 0.2 },
    ],
  ])
}
defineExpose({ play })
watch(() => props.replay, play)
watch(reduced, () => drawing?.complete())
onMounted(play)
</script>

<template>
  <svg
    ref="mark"
    class="animated-brand"
    width="34"
    height="34"
    viewBox="0 0 34 34"
    fill="none"
    aria-hidden="true"
  >
    <path
      class="brand-outline"
      pathLength="1"
      stroke-dasharray="1"
      d="M5 5H17C24 5 29 10 29 17S24 29 17 29H5V5Z"
      stroke="currentColor"
      stroke-width="2.2"
    />
    <path class="brand-heart" d="M11 11H17C20.5 11 23 13.5 23 17S20.5 23 17 23H11V11Z" fill="currentColor" />
  </svg>
</template>

<style scoped>
.brand-heart {
  transform-origin: center;
  transform-box: fill-box;
}
</style>
