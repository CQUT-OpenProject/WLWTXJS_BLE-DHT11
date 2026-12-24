import { defineConfig } from 'vite-plus'

export default defineConfig({
  fmt: {
    singleQuote: true,
    semi: false,
    trailingComma: 'none',
    ignorePatterns: [
      'docs/**',
      'backend/**',
      'firmware/**',
      'build/**',
      'web/dist/**',
      'pnpm-lock.yaml'
    ]
  },
  lint: {
    jsPlugins: [{ name: 'vite-plus', specifier: 'vite-plus/oxlint-plugin' }],
    rules: { 'vite-plus/prefer-vite-plus-imports': 'error' }
  }
})
