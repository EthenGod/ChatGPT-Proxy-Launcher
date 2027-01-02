import { afterEach, describe, expect, it, vi } from 'vitest'
import { invoke, isTauri } from '@tauri-apps/api/core'
import { createSetupService, parseProgramList, parseSaveResult } from '../../frontend/src/platform/setup-service'
import { desktopWindow, invokeSetup } from '../../frontend/src/platform/desktop'
import fixture from '../fixtures/setup-snapshot.json'
import { parseOptions, parseSnapshot } from '../../frontend/src/platform/types'

vi.mock('@tauri-apps/api/core', () => ({ invoke: vi.fn(), isTauri: vi.fn() }))
afterEach(() => vi.resetAllMocks())
describe('desktop window', () => {
  it('sends one appearance command per theme and waits for the previous paint even after a failure', async () => {
    vi.mocked(isTauri).mockReturnValue(true)
    const failure = new Error('Title bar unavailable')
    let rejectPaint!: (error: Error) => void
    vi.mocked(invoke).mockImplementationOnce(() => new Promise((_, reject) => { rejectPaint = reject }))
      .mockResolvedValue(undefined)
    const dark = desktopWindow.setTheme(true).catch(error => error)
    const light = desktopWindow.setTheme(false)
    await vi.waitFor(() => expect(invoke).toHaveBeenCalled())
    try {
      expect(vi.mocked(invoke).mock.calls).toEqual([['set_setup_appearance', { dark: true }]])
    } finally { rejectPaint(failure) }
    expect(await dark).toBe(failure)
    await light
    expect(invoke).toHaveBeenCalledTimes(2)
    expect(invoke).toHaveBeenLastCalledWith('set_setup_appearance', { dark: false })
  })
  it('skips the desktop appearance command in a browser preview', async () => {
    vi.mocked(isTauri).mockReturnValue(false)
    await desktopWindow.setTheme(false)
    expect(invoke).not.toHaveBeenCalled()
  })
})
describe('desktop command boundary', () => {
  it('reuses the command adapter without the desktop runtime', async () => {
    const request = vi.fn().mockResolvedValue(fixture)
    const snapshot = await createSetupService(request).load()
    expect(snapshot.options).toMatchObject(fixture.options)
    expect(request).toHaveBeenCalledWith('read_setup_state', undefined)
    expect(invoke).not.toHaveBeenCalled()
  })
  it('loads program settings and permits closing while the network check is still pending', async () => {
    let finish!: () => void
    const form = { fields: [{ key: 'hours' }] }
    vi.mocked(invoke).mockImplementationOnce(() => new Promise(resolve => {
      finish = () => resolve({ status: 'ok', preview: false })
    })).mockResolvedValueOnce(form)
    const service = createSetupService(invokeSetup)
    const check = service.checkUpdate!(false)
    const settings = service.readProgramSettings!('org.example.update', 'rev')
    const closed = vi.fn()
    const idle = service.settled!().then(closed)
    try {
      await vi.waitFor(() => expect(closed).toHaveBeenCalledTimes(1))
      expect(invoke).toHaveBeenLastCalledWith('program_settings', { request: { id: 'org.example.update', revision: 'rev' } })
      await expect(settings).resolves.toEqual(form)
    } finally { finish(); await Promise.all([check, idle]) }
  })
  it('skips obsolete queued previews and runs the current one after the pending native operation', async () => {
    let finish!: () => void
    vi.mocked(invoke).mockImplementationOnce(() => new Promise(resolve => { finish = () => resolve(undefined) }))
      .mockResolvedValue({ valid: true, arguments: '--latest', errors: {} })
    const service = createSetupService(invokeSetup)
    const busy = service.openLocation('startup')
    const obsolete = new AbortController()
    const options = parseOptions(fixture.options)
    const skipped = service.validate(options, obsolete.signal)
    const current = { ...options, extra: '--latest' }
    const latest = service.validate(current)
    obsolete.abort()
    await Promise.resolve()
    expect(invoke).toHaveBeenCalledExactlyOnceWith('open_setup_location', { location: 'startup' })
    finish()
    await expect(skipped).rejects.toMatchObject({ name: 'AbortError' })
    await expect(latest).resolves.toMatchObject({ arguments: '--latest' })
    await Promise.all([busy, service.settled!()])
    expect(invoke).toHaveBeenCalledTimes(2)
    expect(invoke).toHaveBeenLastCalledWith('validate_setup', { options: current })
  })
  it('serializes preferences, detection and save, then continues after an error', async () => {
    const calls: string[] = []
    let release!: () => void
    vi.mocked(invoke).mockImplementation(async command => {
      calls.push(command)
      if (command === 'set_setup_preferences') await new Promise<void>(resolve => { release = resolve })
      if (command === 'detect_setup_port') throw new Error('Detection failed')
      return undefined as never
    })
    const service = createSetupService(invokeSetup)
    const preferences = service.setPreferences!(false, 'ja-JP')
    const detection = service.detectPort('http', '127.0.0.1').catch(() => null)
    const open = service.openLocation('startup')
    await vi.waitFor(() => expect(calls).toEqual(['set_setup_preferences']))
    release(); await Promise.all([preferences, detection, open])
    expect(calls).toEqual(['set_setup_preferences', 'detect_setup_port', 'open_setup_location'])
  })
  it('never sends arbitrary program paths or test roots from the page', async () => {
    vi.mocked(invoke).mockResolvedValue({ path: '', entry: null })
    const service = createSetupService(invokeSetup)
    await service.selectProgram!()
    expect(invoke).toHaveBeenCalledWith('add_setup_program', undefined)
    expect(service.picker).toBeUndefined()
    expect(service).not.toHaveProperty('addProgram')
    expect(invoke).toHaveBeenCalledTimes(1)
  })
  it('keeps a committed result with warnings and rejects malformed outcomes', () => {
    const saved = { commit: 'saved', message: 'ui.save.response', detail: '', nativeError: 8, tasks: [], warnings: ['ui.save.response'], conflictDirectory: '', options: null }
    expect(parseSaveResult(saved).commit).toBe('saved')
    expect(parseSaveResult(saved).nativeError).toBe(8)
    expect(() => parseSaveResult({ ...saved, nativeError: -1 })).toThrow()
    expect(() => parseSaveResult({ ...saved, commit: 'maybe' })).toThrow()
    expect(() => parseSaveResult({ ...saved, commit: ['saved'] })).toThrow()
    expect(() => parseSaveResult({ ...saved, warnings: ['unrecognized'] })).toThrow()
    expect(() => parseSaveResult({ ...saved, options: { ...fixture.options, silent: undefined } })).toThrow()
    expect(parseSaveResult({ ...saved, options: fixture.options }).options?.extra).toBe(fixture.options.extra)
  })
  it('preserves the detection source and native explanation', async () => {
    const response = {port: '7897', source: 'Clash Verge Rev', message: 'Detected locally'}
    vi.mocked(invoke).mockResolvedValue(response)
    expect(await createSetupService(invokeSetup).detectPort('http', '127.0.0.1')).toEqual(response)
  })
  it('uses the scoped ChatRoute command and requires an explicit package capability', async () => {
    const service = createSetupService(invokeSetup)
    const request = { remove: false, port: 1080, rtc: true, quic: false }
    vi.mocked(invoke).mockResolvedValueOnce(null)
    await service.configureChatRoute!(request)
    expect(invoke).toHaveBeenCalledWith('configure_chatroute', request)
    const udpRoute = 'node-' + 'a'.repeat(64)
    await service.chatRouteNodes!()
    expect(invoke).toHaveBeenCalledWith('chatroute_nodes', undefined)
    await service.testChatRouteUdp!(1080, udpRoute)
    expect(invoke).toHaveBeenCalledWith('test_chatroute_udp', { port: 1080, udpRoute })
    await service.configureChatRoute!({ ...request, udpRoute })
    expect(invoke).toHaveBeenCalledWith('configure_chatroute', { ...request, udpRoute })
    expect(parseSnapshot({ ...fixture, chatRoute: false }).chatRoute).toBe(false)
    expect(() => parseSnapshot({ ...fixture, chatRoute: 'false' })).toThrow()
  })
  it('keeps program display fields optional and refuses unsafe artwork and schemes', async () => {
    const row = { id: 'org.example.tool', name: 'Tool', path: 'tool.exe', arguments: '', status: 'adapted' }
    const read = (display: unknown) => parseProgramList({ entries: [{ ...row, display }], incomplete: false }).entries[0]?.display
    expect(read([])).toBeUndefined()
    const display = { version: '1.0.0', developer: 'Test', projectUrl: 'https://example.org/tool', icon: 'builtin:network' }
    expect(read(display)).toMatchObject(display)
    expect(read({ ...display, icon: 'https://example.org/a.ico' })?.icon).toBeUndefined()
    for (const url of ['file:///app.exe', 'https://x@evil.example/', 'http://example.org/', 'javascript:alert(1)']) {
      expect(read({ ...display, projectUrl: url })?.projectUrl).toBeUndefined()
    }
    vi.mocked(invoke).mockResolvedValueOnce(null)
    await createSetupService(invokeSetup).openProgramLink!(row.id, 'projectUrl', display.projectUrl)
    expect(invoke).toHaveBeenCalledWith('open_program_link', { id: row.id, field: 'projectUrl', url: display.projectUrl, requireVerified: false })
  })
  it('binds batch proofs to exact candidates and rejects invalid scope, expiry or duplicate results', async () => {
    const service = createSetupService(invokeSetup)
    const input = { id: 'org.example.demo', candidate: 'b'.repeat(64) }
    const proof = { ...input, verification: 'https://github.com/example/demo/releases/tag/suite-v5',
      sourceProof: 'c'.repeat(64), verificationKind: 'project', remainingMs: 10000 }
    vi.mocked(invoke).mockResolvedValueOnce({ proofs: [proof] })
    expect(await service.verifySources!([input], true)).toEqual([proof])
    expect(invoke).toHaveBeenCalledWith('verify_program_source', { candidates: [input], fresh: true })
    const signed = { ...proof, verificationKind: 'directory', directory: 'Example/Directory', review: 'e'.repeat(64) }
    vi.mocked(invoke).mockResolvedValueOnce({ proofs: [signed] })
    expect(await service.verifySources!([input], false)).toEqual([signed])
    vi.mocked(invoke).mockResolvedValueOnce({ proofs: [{ ...signed, review: '1' }] })
    expect(await service.verifySources!([input], false)).toEqual([])
    for (const change of [{ verificationKind: 'directory' }, { directory: 'Example/Directory' },
      { verificationKind: 'directory', directory: 'https://example.org' }, { review: '1' }, { id: 'unknown' }, { candidate: '3'.repeat(64) }, { remainingMs: 0 },
      { verificationKind: 'program' }, { verificationKind: undefined }, { verification: 'https://example.org/demo' }]) {
      vi.mocked(invoke).mockResolvedValueOnce({ proofs: [{ ...proof, ...change }] })
      expect(await service.verifySources!([input], false)).toEqual([])
    }
    vi.mocked(invoke).mockResolvedValueOnce({ proofs: [proof, proof] })
    expect(await service.verifySources!([input, { ...input, id: 'other' }], false)).toEqual([])
  })
  it('accepts only pinned native verification links for valid registrations', () => {
    const url = 'https://github.com/EthenGod/ChatGPT-Launcher-Verified-Programs/blob/' + 'a'.repeat(40) + '/catalog.json'
    const read = (status: string, verification?: string) => parseProgramList({ incomplete: false, entries: [{
      id: 'org.example.tool', name: 'ChatRoute', path: 'tool.exe', arguments: '', status, verification,
      display: { version: '1.0.0', verification: url, verified: true },
    }] }).entries[0]?.verification
    expect(read('adapted')).toBeUndefined()
    for (const status of ['adapted', 'adapted-disabled', 'dependency-blocked']) expect(read(status, url)).toBe(url)
    for (const status of ['ordinary', 'disabled', 'unavailable', 'invalid']) expect(read(status, url)).toBeUndefined()
    for (const link of [url.replace('github.com', 'example.org'), url.replace('a'.repeat(40), 'main'), url + '?other']) {
      expect(read('adapted', link)).toBeUndefined()
    }
  })
  it('reads the fixed companion roots and rejects ambiguous identities or badge values', async () => {
    const row = { id: 'org.example.tool', name: 'Example', path: 'tool.exe', arguments: '', status: 'adapted' }
    const value = { entries: [row], incomplete: false }
    vi.mocked(invoke).mockResolvedValue(value)
    const service = createSetupService(invokeSetup)
    expect(await service.listPrograms()).toEqual(value)
    await expect(service.settled!()).resolves.toBeUndefined()
    expect(invoke).toHaveBeenCalledWith('list_setup_programs', undefined)
    const revision = 'reg:' + 'f'.repeat(64)
    expect(parseProgramList({ ...value, entries: [{ ...row, revision }] }).entries[0]?.revision).toBe(revision)
    expect(parseProgramList({ ...value, entries: [{ ...row, revision: 'reg:invalid' }] }).entries[0]).toEqual(row)
    await service.setProgramEnabled(row.id, revision, false)
    expect(invoke).toHaveBeenCalledWith('set_program_enabled', { key: row.id, revision, enabled: false })
    expect(() => parseProgramList({ ...value, entries: [row, row] })).toThrow()
    expect(parseProgramList({ ...value, entries: [{ ...row, status: 'dependency-blocked' }] }).entries[0]?.status).toBe('dependency-blocked')
    expect(() => parseProgramList({ ...value, entries: [{ ...row, status: 'unknown' }] })).toThrow()
    expect(() => parseProgramList({ ...value, incomplete: 'false' })).toThrow()
    const png = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aFlgAAAAASUVORK5CYII='
    const withIcon = (icons: string[], icon: unknown) => parseProgramList({ ...value, icons, entries: [{ ...row, icon }] }).entries[0]
    expect(withIcon([png], 0)?.icon).toBe('data:image/png;base64,' + png)
    expect(withIcon([png], 9)).toEqual(row)
    expect(withIcon(['file:///example.ico'], 0)).toEqual(row)
    expect(withIcon([png], '0')).toEqual(row)
  })
})
