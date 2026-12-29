import { readFileSync, readdirSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { describe, expect, it } from 'vitest'

const root = fileURLToPath(new URL('../../frontend/', import.meta.url))
const source = (file: string) => readFileSync(root + file, 'utf8')

describe('setup host boundaries', () => {
  it('keeps vendor widgets and window APIs out of features and command parsing', () => {
    const files = readdirSync(root + 'src', { recursive: true, encoding: 'utf8' })
    for (const path of files.filter(file => /\.tsx?$/.test(file))) {
      const file = path.replaceAll('\\', '/')
      const code = source('src/' + file)
      if (!file.startsWith('components/')) expect(code, file).not.toMatch(/['"]@(?:base-ui|ethengod|heroui)\//)
      if (file !== 'platform/desktop.ts') expect(code, file).not.toMatch(/['"]@tauri-apps\//)
    }
  })

  it('exposes only named operations on the main window, with the same names in each layer', () => {
    const service = source('src/platform/setup-service.ts')
    const commands = service.split('export type SetupCommand =')[1]!.split('export type SetupTransport')[0]!
    const names = Array.from(commands.matchAll(/'(\w+)'/g), item => item[1]!).sort()
    const operations = Array.from(source('setup-core/src/service.rs').matchAll(/pub async fn (\w+)\(/g), item => item[1]!).sort()
    expect(names).toEqual(operations)
    const windows = ['setup_window_ready', 'close_setup_window', 'set_setup_appearance']
    const allowed = [...names, ...windows].sort()
    const main = source('src-tauri/src/main.rs')
    expect(Array.from(main.matchAll(/#\[tauri::command\]\s+async fn (\w+)\(/g), item => item[1]).sort()).toEqual(allowed)
    const handlers = main.split('tauri::generate_handler![')[1]!.split(']')[0]!
    const build = source('src-tauri/build.rs').split('.commands(&[')[1]!.split(']')[0]!
    expect(handlers.match(/\w+/g)?.sort()).toEqual(allowed)
    expect(build.match(/\w+/g)?.sort()).toEqual(allowed)
    const permissions = JSON.parse(source('src-tauri/capabilities/main-window.json'))
    expect(permissions.windows).toEqual(['main'])
    expect(permissions.permissions.sort()).toEqual([
      ...allowed.map(name => 'allow-' + name.replaceAll('_', '-')),
      'core:event:allow-listen', 'core:event:allow-unlisten',
    ].sort())
  })
})
