<script setup>
import { computed, ref, watch } from 'vue'
import { motion, useReducedMotion } from 'motion-v'

const props = defineProps({
  text: { type: String, required: true },
  as: { type: String, default: 'h2' },
  delay: { type: Number, default: 0.08 },
  replay: [String, Number],
})
const reduced = useReducedMotion()
const letters = computed(() => Array.from(props.text))
// Re-enabling motion leaves the current heading still; the next navigation can animate.
const staticText = ref(reduced.value)
watch(reduced, (value) => {
  if (value) staticText.value = true
})
watch(
  () => [props.text, props.replay],
  () => {
    staticText.value = reduced.value
  },
)
</script>

<template>
  <component :is="as" class="kinetic-text" :aria-label="text">
    <span v-if="staticText" aria-hidden="true">{{ text }}</span>
    <span v-else :key="`${text}-${replay}`" aria-hidden="true" class="kinetic-line">
      <motion.span
        v-for="(letter, index) in letters"
        :key="index"
        class="kinetic-letter"
        :initial="{ opacity: 0, y: '38%', rotate: 3 }"
        :animate="{ opacity: 1, y: '0%', rotate: 0 }"
        :transition="{
          type: 'spring',
          duration: 0.52,
          bounce: 0.16,
          delay: delay + index * Math.min(0.034, 0.32 / letters.length),
        }"
        >{{ letter }}</motion.span
      >
    </span>
  </component>
</template>

<style scoped>
.kinetic-line {
  white-space: pre-wrap;
}
.kinetic-letter {
  display: inline-block;
  white-space: pre;
  transform-origin: 50% 80%;
}
</style>
