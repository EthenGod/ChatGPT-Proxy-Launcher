import { readFileSync } from 'node:fs'
import { describe, expect, it } from 'vitest'
import { parseSnapshot } from '../../frontend/src/platform/types'
import { languageItems, resolveLanguage, translator } from '../../frontend/src/i18n'
import catalogs from 'virtual:setup-locales'
import registry from '../../locales/languages.json'
import fallback from '../../locales/zh-CN.json'
import fixture from '../fixtures/setup-snapshot.json'

describe('native snapshot contract', () => {
  it('preserves saved values, Unicode and raw arguments', () => {
    const state = parseSnapshot(fixture)
    expect(state.options.extra).toBe('"" "中文 参数" "quote\\"end"')
    expect(state.options.silent).toBe(true)
    expect(state.options.cloudCodex).toBe(false)
    expect(state.options.fallback).toBe('stop')
    const saved = parseSnapshot({ ...fixture, options: { ...fixture.options, fallback: 'app-id' } })
    expect(saved.options.fallback).toBe('app-id')
  })
  it('rejects partial, unsupported and resource-less snapshots', () => {
    expect(() => parseSnapshot({ ...fixture, schemaVersion: 2 })).toThrow()
    expect(() => parseSnapshot({ ...fixture, payloadBytes: 0 })).toThrow()
    expect(() => parseSnapshot({ ...fixture, versionOrder: '-1' })).toThrow()
    expect(() => parseSnapshot({ ...fixture, versionOrder: 2 })).toThrow()
    expect(() => parseSnapshot({ ...fixture, pendingUpdate: 'false' })).toThrow()
    expect(() => parseSnapshot({ ...fixture, repairFailed: 1 })).toThrow()
    expect(() => parseSnapshot({ ...fixture, options: { ...fixture.options, codexEnv: undefined } })).toThrow()
    expect(() => parseSnapshot({ ...fixture, options: { ...fixture.options, cloudCodex: 'false' } })).toThrow()
    expect(() => parseSnapshot({ ...fixture, options: { ...fixture.options, fallback: 'invalid' } })).toThrow()
    expect(() => parseSnapshot({ ...fixture, preferences: {} })).toThrow()
  })
  it('enables the cloud fix for snapshots saved before the field existed', () => {
    const { cloudCodex, ...legacy } = fixture.options
    expect(cloudCodex).toBe(false)
    expect(parseSnapshot({ ...fixture, options: legacy }).options.cloudCodex).toBe(true)
  })
  it('ships all web messages and leaves native reports and downloads to their owners', () => {
    expect(fallback.strings).toEqual(catalogs.find(catalog => catalog.locale === fallback.locale)?.strings)
    for (const { locale, strings } of catalogs) {
      const raw = JSON.parse(readFileSync(new URL(`../../locales/${locale}.json`, import.meta.url), 'utf8'))
      const expected = Object.entries(raw.strings).filter(([key]) =>
        key === 'download.cancel' || !/^(?:notice|error|startup|download)\./.test(key))
      expect(strings).toEqual(Object.fromEntries(expected))
      expect(translator(locale)('download.cancel')).toBeTruthy()
      expect(translator(locale)('setup.notice.startupconflict')).toBeTruthy()
    }
  })
  it('shares translations and substitutes only supplied placeholders', () => {
    expect(translator('en-US')('setup.action.refresh')).toBe('Refresh')
    expect(translator('ja-JP')('setup.action.refresh')).toBe('更新')
    expect(translator('unknown')('setup.action.refresh')).toBe('刷新')
    expect(translator('zh-CN')('setup.version', { version: '1.2.3' })).toBe('配置器 v1.2.3')
    expect(translator('zh-CN')('setup.version')).toBe('配置器 v{version}')
    expect(translator('zh-CN')('setup.version', {})).toBe('配置器 v{version}')
    expect(translator('zh-CN')('setup.version', { version: '$1{tag}' })).toBe('配置器 v$1{tag}')
  })
  it('offers registered languages in order and matches exact tags before language families', () => {
    expect(languageItems.map(item => item.value)).toEqual(registry.languages.map(item => item.tag))
    for (const { tag } of registry.languages) expect(resolveLanguage('auto', tag.toLowerCase())).toBe(tag)
    expect(resolveLanguage('auto', 'en-x-fixture')).toBe(registry.languages.find(item => item.tag.startsWith('en-'))?.tag)
    expect(resolveLanguage('auto', 'javanese')).toBe('zh-CN')
  })
})
