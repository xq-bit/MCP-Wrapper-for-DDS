// 前端开发配置：启用 Vue 编译，并把 /api 请求代理到本地 Python Web 桥接层。
import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'

export default defineConfig({
  plugins: [vue()],
  build: {
    // 绘图、编辑器核心和语法包分别缓存，编辑器由页面按需加载。
    rollupOptions: {
      output: {
        manualChunks: {
          graph: ['cytoscape', 'd3-force'],
          motion: ['motion-v'],
          editor: ['codemirror'],
          languages: ['@codemirror/lang-cpp', '@codemirror/lang-json'],
        },
      },
    },
  },
  server: {
    port: 5173,
    proxy: {
      // 浏览器始终请求同源 /api，开发阶段由 Vite 转发，避免额外处理 CORS。
      '/api': 'http://127.0.0.1:5179',
    },
  },
})
