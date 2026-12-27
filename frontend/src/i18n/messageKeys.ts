import type zh from '../../../locales/zh-CN.json'

// Native errors and startup reports arrive as localized text. The notice and
// downloader have their own catalogs. Vite and TypeScript use the same list.
const external = ['error.', 'startup.', 'notice.', 'download.'] as const
const shared = 'download.cancel'
export type MessageKey = Exclude<keyof typeof zh.strings, `${typeof external[number]}${string}`> | typeof shared

export function includeMessage(key: string) {
  return key === shared || !external.some(prefix => key.startsWith(prefix))
}
