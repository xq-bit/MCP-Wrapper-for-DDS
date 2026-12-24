<script setup>
import { onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { basicSetup, EditorView } from 'codemirror'
import { cpp } from '@codemirror/lang-cpp'
import { json } from '@codemirror/lang-json'
import { HighlightStyle, syntaxHighlighting } from '@codemirror/language'
import { tags } from '@lezer/highlight'

const props = defineProps({
  modelValue: { type: String, default: '' },
  language: { type: String, default: 'idl' },
  label: { type: String, default: '代码编辑器' },
})
const emit = defineEmits(['update:modelValue'])
const container = ref(null)
let editor
onMounted(() => {
  editor = new EditorView({
    parent: container.value,
    doc: props.modelValue,
    extensions: [
      basicSetup,
      props.language === 'json' ? json() : cpp(),
      syntaxHighlighting(
        HighlightStyle.define([
          { tag: tags.keyword, color: '#5b65a5' },
          { tag: [tags.typeName, tags.className], color: '#62765b' },
          { tag: [tags.string, tags.propertyName], color: '#8b6c49' },
          { tag: tags.number, color: '#547a7a' },
          { tag: tags.comment, color: '#90988b', fontStyle: 'italic' },
        ]),
      ),
      EditorView.contentAttributes.of({ 'aria-label': props.label }),
      EditorView.lineWrapping,
      EditorView.theme({
        '&': { height: '100%', backgroundColor: '#fff', color: '#263238', fontSize: '14px' },
        '.cm-scroller': { overflow: 'auto', fontFamily: 'Consolas, monospace', lineHeight: '1.9' },
        '.cm-content': { padding: '22px 0', minHeight: '100%' },
        '.cm-line': { padding: '0 22px' },
        '.cm-gutters': {
          backgroundColor: '#fafbf7',
          color: '#9a9da0',
          border: 'none',
          borderRight: '1px solid #eeefeb',
        },
        '.cm-gutterElement': { paddingLeft: '14px', paddingRight: '14px' },
        '.cm-activeLine, .cm-activeLineGutter': { backgroundColor: '#f4f6f0' },
        '&.cm-focused': { outline: 'none' },
        '.cm-cursor': { borderLeftColor: '#3154d5' },
        '&.cm-focused .cm-selectionBackground, .cm-selectionBackground': { backgroundColor: '#dce5ff' },
      }),
      EditorView.updateListener.of((update) => {
        if (update.docChanged) emit('update:modelValue', update.state.doc.toString())
      }),
    ],
  })
})
watch(
  () => props.modelValue,
  (value) => {
    if (editor && value !== editor.state.doc.toString())
      editor.dispatch({ changes: { from: 0, to: editor.state.doc.length, insert: value } })
  },
)
onBeforeUnmount(() => editor?.destroy())
</script>
<template><div ref="container" class="code-surface"></div></template>
