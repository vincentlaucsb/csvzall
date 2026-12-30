import { defineConfig } from '@playwright/test';

const baseURL = 'http://127.0.0.1:4186';

export default defineConfig({
  testDir: './e2e',
  outputDir: '../../../out/playwright',
  workers: 1,
  reporter: 'list',
  use: {
    baseURL,
    viewport: { width: 1120, height: 720 },
    locale: 'en-US',
    trace: 'retain-on-failure',
    screenshot: 'only-on-failure',
  },
  projects: ['light', 'dark'].map(colorScheme => ({
    name: colorScheme,
    use: { colorScheme },
  })),
  webServer: {
    command: 'npm run preview -- --port 4186 --strictPort',
    url: baseURL,
  },
});
