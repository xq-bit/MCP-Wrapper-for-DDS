<script setup>
import { onMounted, watch } from 'vue'
import { useAnimate, useReducedMotion } from 'motion-v'

const props = defineProps({ view: String, order: Number })
const [viewport, animate] = useAnimate()
const reduced = useReducedMotion()
let entrance

function reveal(direction = 0) {
  entrance?.complete()
  if (reduced.value) return
  entrance = animate(
    viewport.value,
    {
      opacity: [0.25, 1],
      transform: [
        `translate3d(${direction * 34}px, ${direction ? 0 : 12}px, 0) scale(.992)`,
        'translate3d(0, 0, 0) scale(1)',
      ],
    },
    { duration: 0.46, ease: [0.22, 1, 0.36, 1] },
  )
}

watch(
  () => props.order,
  (next, previous) => {
    viewport.value.scrollTop = 0
    reveal(Math.sign(next - previous))
  },
  { flush: 'post' },
)
watch(reduced, () => entrance?.complete())
onMounted(() => reveal())
</script>

<template>
  <main ref="viewport" :data-view="view"><slot /></main>
</template>
