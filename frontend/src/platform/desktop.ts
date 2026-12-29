import { invoke, isTauri } from '@tauri-apps/api/core'
import { listen } from '@tauri-apps/api/event'
import type { WindowHost } from '../features/setup/contract'
import type { SetupTransport } from './setup-service'

export const invokeSetup: SetupTransport = invoke

let painting = Promise.resolve()

export const desktopWindow: WindowHost = {
  connect: async onClose => isTauri() ? listen('setup-close-requested', onClose) : () => {},
  ready: async () => { if (isTauri()) await invoke<void>('setup_window_ready') },
  close: async () => { if (isTauri()) await invoke<void>('close_setup_window') },
  setTheme: async dark => {
    if (!isTauri()) return
    // A failed paint still has to settle before the next theme runs.
    const job = painting.then(() => invoke<void>('set_setup_appearance', { dark }))
    painting = job.catch(() => {})
    await job
  },
}
