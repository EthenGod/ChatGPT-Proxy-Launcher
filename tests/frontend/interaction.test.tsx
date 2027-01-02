// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { act, cleanup, fireEvent, render, renderHook, screen, waitFor, within } from '@testing-library/react'
import userEvent from '@testing-library/user-event'
import '@testing-library/jest-dom/vitest'
import { SetupPage } from '../../frontend/src/features/setup/SetupPage'
import { useSetupValidation } from '../../frontend/src/features/setup/useSetupValidation'
import { MockSetupService } from '../../frontend/src/platform/mock'
import type { ProgramList, Validation, WindowHost } from '../../frontend/src/features/setup/contract'
import type { SetupOptions } from '../../frontend/src/platform/types'
import { translator } from '../../frontend/src/i18n'
import { NoticeToasts, createNoticeManager } from '../../frontend/src/components/NoticeToasts'

beforeEach(() => {
  Object.defineProperty(navigator, 'language', { configurable: true, value: 'zh-CN' })
  window.matchMedia = vi.fn().mockImplementation(query => ({ matches: false, media: query, addEventListener() {}, removeEventListener() {} }))
  HTMLElement.prototype.scrollIntoView = vi.fn()
  // jsdom has no layout timeline; real scrollbar motion is checked in the browser and desktop shell.
  HTMLElement.prototype.getAnimations = vi.fn().mockReturnValue([])
  vi.stubGlobal('ResizeObserver', class { observe() {}; unobserve() {}; disconnect() {} })
})
afterEach(() => { cleanup(); vi.restoreAllMocks(); vi.unstubAllGlobals() })
function mount(service = new MockSetupService('normal', 0), showPrograms = false) {
  let requestClose = () => {}
  const host: WindowHost = { connect: vi.fn(async callback => { requestClose = callback; return () => {} }), ready: vi.fn(async () => {}), close: vi.fn(async () => {}), setTheme: vi.fn(async () => {}) }
  render(<SetupPage service={service} host={host} showPrograms={showPrograms} />)
  return { service, host, requestClose: () => act(() => requestClose()), user: userEvent.setup() }
}
async function loaded() { await screen.findByRole('textbox', { name: '端口' }) }

describe('settings prototype behavior', () => {
  it('pauses the project accent offscreen and while unfocused, then detaches its observers', async () => {
    let focused = true
    vi.spyOn(document, 'hasFocus').mockImplementation(() => focused)
    const watchers = new Map<Element, (visible: boolean) => void>()
    vi.stubGlobal('IntersectionObserver', class {
      constructor(private callback: IntersectionObserverCallback) {}
      targets: Element[] = []
      observe(element: Element) {
        this.targets.push(element)
        watchers.set(element, visible => this.callback([{ isIntersecting: visible, target: element } as IntersectionObserverEntry], this as unknown as IntersectionObserver))
      }
      unobserve(element: Element) { watchers.delete(element) }
      disconnect() { this.targets.forEach(element => watchers.delete(element)) }
    })
    mount()
    await loaded()
    const heart = document.querySelector('.project-button')!
    const paused = 'data-motion-paused'
    expect(heart).not.toHaveAttribute(paused)
    watchers.get(heart)!(false)
    expect(heart).toHaveAttribute(paused)
    focused = false
    window.dispatchEvent(new Event('blur'))
    watchers.get(heart)!(true)
    expect(heart).toHaveAttribute(paused)
    focused = true
    window.dispatchEvent(new Event('focus'))
    expect(heart).not.toHaveAttribute(paused)
    cleanup()
    expect(watchers.has(heart)).toBe(false)
    focused = false
    window.dispatchEvent(new Event('blur'))
    expect(heart).not.toHaveAttribute(paused)
  })
  it.each(['zh-CN', 'en-US', 'ja-JP'])('opens the fixed project destination only on request and keeps the Star reminder local (%s)', async language => {
    Object.defineProperty(navigator, 'language', { configurable: true, value: language })
    const t = translator(language)
    const service = new MockSetupService('normal', 0)
    const open = vi.spyOn(service, 'openLocation')
    const { user } = mount(service)
    const heart = await screen.findByRole('button', { name: t('setup.project.hint') })
    await waitFor(() => expect(heart).toBeEnabled())
    expect(open).not.toHaveBeenCalled()
    expect(screen.queryByRole('dialog')).toBeNull()
    heart.focus()
    await user.keyboard('{Enter}')
    const reminder = await screen.findByRole('dialog', { name: t('setup.project.title') })
    expect(reminder).toHaveAccessibleDescription(t('setup.project.star'))
    expect(open).toHaveBeenCalledExactlyOnceWith('project')
    await user.keyboard('{Escape}')
    await waitFor(() => expect(heart).toHaveFocus())
    expect(service.calls.save).toBe(0)
  })
  it.each(['zh-CN', 'en-US', 'ja-JP'])('previews only public diagnostics and resets history on each report (%s)', async language => {
    Object.defineProperty(navigator, 'language', { configurable: true, value: language })
    const t = translator(language)
    const service = Object.assign(new MockSetupService('normal', 0), { native: true })
    const snapshot = await service.load()
    snapshot.preferences.resolvedLanguage = language
    vi.spyOn(service, 'load').mockResolvedValue(snapshot)
    const open = vi.spyOn(service, 'openLocation')
    const read = vi.spyOn(service, 'feedback')
    const { user } = mount(service)
    const copy = vi.spyOn(navigator.clipboard, 'writeText').mockResolvedValue()
    const bug = await screen.findByRole('button', { name: t('feedback.title') })
    await waitFor(() => expect(bug).toBeEnabled())
    expect(read).not.toHaveBeenCalled()
    expect(document.querySelector('.project-button')!.compareDocumentPosition(bug) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy()
    bug.focus()
    await user.keyboard('{Enter}')
    const modal = await screen.findByRole('dialog', { name: t('feedback.title') })
    const record = await within(modal).findByRole('switch', { name: t('feedback.record') })
    await waitFor(() => expect(record).toBeEnabled())
    expect(record).toBeChecked()
    const include = await within(modal).findByRole('switch', { name: t('feedback.include') })
    expect(include).not.toBeChecked()
    expect(read.mock.calls).toEqual([['status']])
    await user.click(include)
    const preview = within(modal).getByLabelText(t('feedback.preview'))
    await waitFor(() => expect(preview).toHaveTextContent('toast-accepted'))
    expect(preview.textContent).not.toContain(snapshot.defaultDirectory)
    expect(open).not.toHaveBeenCalled()
    expect(copy).not.toHaveBeenCalled()
    await user.click(within(modal).getByRole('button', { name: t('feedback.copy') }))
    expect(read.mock.calls).toEqual([['status'], ['history'], ['status']])
    expect(copy).toHaveBeenCalledExactlyOnceWith(preview.textContent)
    expect(open).toHaveBeenCalledExactlyOnceWith('report')
    await user.keyboard('{Escape}')
    await waitFor(() => expect(bug).toHaveFocus())
    await user.click(bug)
    expect(await screen.findByRole('switch', { name: t('feedback.include') })).not.toBeChecked()
    expect(screen.getByLabelText(t('feedback.preview'))).not.toHaveTextContent('toast-accepted')
    await user.click(screen.getByRole('button', { name: t('feedback.open') }))
    expect(copy).toHaveBeenCalledTimes(1)
    expect(open).toHaveBeenCalledTimes(2)
    expect(service.calls.save).toBe(0)
  })
  it('rechecks the preference when copying selected history without opening GitHub', async () => {
    const t = translator('zh-CN')
    const service = Object.assign(new MockSetupService('normal', 0), { native: true })
    const open = vi.spyOn(service, 'openLocation')
    const { user } = mount(service)
    const copy = vi.spyOn(navigator.clipboard, 'writeText').mockResolvedValue()
    await loaded()
    await user.click(screen.getByRole('button', { name: t('feedback.title') }))
    const include = await screen.findByRole('switch', { name: t('feedback.include') })
    await waitFor(() => expect(include).toBeEnabled())
    await user.click(include)
    const preview = screen.getByLabelText(t('feedback.preview'))
    const part = 'toast-accepted'
    await waitFor(() => expect(preview).toHaveTextContent(part))
    const start = preview.textContent!.indexOf(part)
    const selection = window.getSelection()!
    selection.setBaseAndExtent(preview.firstChild!, start, preview.firstChild!, start + part.length)
    expect(selection.toString()).toBe(part)
    expect(fireEvent.copy(document)).toBe(false)
    await waitFor(() => expect(copy).toHaveBeenCalledExactlyOnceWith(part))
    await waitFor(() => expect(include).toBeEnabled())
    await service.feedback('disable')
    expect(fireEvent.copy(preview)).toBe(false)
    expect(await screen.findByText(t('feedback.changed'))).toBeVisible()
    expect(preview).not.toHaveTextContent(part)
    expect(copy).toHaveBeenCalledTimes(1)
    expect(open).not.toHaveBeenCalled()
    selection.removeAllRanges()
  })
  it('reports setup errors without copying private text and never opens GitHub after a failed copy', async () => {
    const t = translator('zh-CN')
    const service = Object.assign(new MockSetupService('normal', 0), { native: true })
    vi.spyOn(service, 'load').mockRejectedValue({ nativeError: 5, message: 'SENSITIVE', conflictDirectory: 'SECRET' })
    const open = vi.spyOn(service, 'openLocation').mockRejectedValue(new Error('PRIVATE'))
    const { user } = mount(service)
    const copy = vi.spyOn(navigator.clipboard, 'writeText').mockRejectedValue(new Error('clipboard'))
    const button = await screen.findByRole('button', { name: t('feedback.title') })
    await waitFor(() => expect(button).toBeEnabled())
    await user.click(button)
    const preview = await screen.findByLabelText(t('feedback.preview'))
    await waitFor(() => expect(preview).toHaveTextContent('load error=5'))
    expect(preview.textContent).not.toMatch(/SENSITIVE|SECRET/)
    await user.click(screen.getByRole('button', { name: t('feedback.copy') }))
    expect(await screen.findByText(t('feedback.copyfailed'))).toBeVisible()
    expect(open).not.toHaveBeenCalled()
    await user.click(screen.getByRole('button', { name: t('feedback.open') }))
    expect(await screen.findByText(/issues\/new\?template=bug.yml/)).toHaveTextContent(t('feedback.openfailed'))
    expect(copy).toHaveBeenCalledTimes(1)
  })
  it('allows retry when the preference is unreadable and drops records disabled elsewhere before copy', async () => {
    const t = translator('zh-CN')
    const service = Object.assign(new MockSetupService('normal', 0), { native: true })
    const read = vi.spyOn(service, 'feedback').mockResolvedValueOnce({ recording: false, status: 'unknown', history: '' })
    const open = vi.spyOn(service, 'openLocation')
    const { user } = mount(service)
    const copy = vi.spyOn(navigator.clipboard, 'writeText').mockResolvedValue()
    await loaded()
    await user.click(screen.getByRole('button', { name: t('feedback.title') }))
    const modal = within(await screen.findByRole('dialog', { name: t('feedback.title') }))
    expect(await modal.findByText(t('feedback.unknown'))).toBeVisible()
    expect(modal.queryByRole('switch')).toBeNull()
    await user.click(modal.getByRole('button', { name: t('ui.retry') }))
    await user.click(await modal.findByRole('switch', { name: t('feedback.include') }))
    const preview = modal.getByLabelText(t('feedback.preview'))
    await waitFor(() => expect(preview).toHaveTextContent('toast-accepted'))
    await service.feedback('disable')
    await user.click(modal.getByRole('button', { name: t('feedback.copy') }))
    expect(await modal.findByText(t('feedback.changed'))).toBeVisible()
    expect(preview).not.toHaveTextContent('toast-accepted')
    expect(modal.getByRole('switch', { name: t('feedback.record') })).not.toBeChecked()
    expect(read.mock.calls).toEqual([['status'], ['status'], ['history'], ['disable'], ['status']])
    expect(copy).not.toHaveBeenCalled()
    expect(open).not.toHaveBeenCalled()
  })
  it('cancels a pending copy permission check when the report closes', async () => {
    const t = translator('zh-CN')
    const service = Object.assign(new MockSetupService('normal', 0), { native: true })
    const { user } = mount(service)
    const copy = vi.spyOn(navigator.clipboard, 'writeText').mockResolvedValue()
    await loaded()
    const bug = screen.getByRole('button', { name: t('feedback.title') })
    await user.click(bug)
    await user.click(await screen.findByRole('switch', { name: t('feedback.include') }))
    await waitFor(() => expect(screen.getByLabelText(t('feedback.preview'))).toHaveTextContent('toast-accepted'))
    let release!: () => void
    const delayed = new Promise<void>(resolve => { release = resolve })
    const read = vi.spyOn(service, 'feedback').mockImplementationOnce(async () => {
      await delayed
      return { recording: true, status: 'empty', history: '' }
    })
    await user.click(screen.getByRole('button', { name: t('feedback.copy') }))
    expect(read).toHaveBeenCalledWith('status')
    await user.keyboard('{Escape}')
    await waitFor(() => expect(bug).toHaveFocus())
    await act(async () => { release(); await delayed })
    expect(copy).not.toHaveBeenCalled()
    expect(service.calls.open).toBe(0)
  })
  it('drops a late history response after dismissal and does not send stale records on reopen', async () => {
    const t = translator('zh-CN')
    const service = Object.assign(new MockSetupService('normal', 0), { native: true })
    await service.feedback('enable')
    const { user } = mount(service)
    await loaded()
    const bug = screen.getByRole('button', { name: t('feedback.title') })
    await user.click(bug)
    const include = await screen.findByRole('switch', { name: t('feedback.include') })
    let finish!: () => void
    const delayed = new Promise<void>(resolve => { finish = resolve })
    const read = vi.spyOn(service, 'feedback').mockImplementationOnce(async () => {
      await delayed
      return { recording: true, status: 'ok', history: 'outdated' }
    })
    await user.click(include)
    expect(read).toHaveBeenCalledWith('history')
    await user.keyboard('{Escape}')
    await waitFor(() => expect(bug).toHaveFocus())
    await user.click(bug)
    const current = await screen.findByRole('switch', { name: t('feedback.include') })
    await act(async () => { finish(); await delayed })
    expect(current).not.toBeChecked()
    expect(screen.getByLabelText(t('feedback.preview'))).not.toHaveTextContent('outdated')
    await user.click(current)
    await waitFor(() => expect(current).toBeChecked())
    await user.click(screen.getByRole('switch', { name: t('feedback.record') }))
    await waitFor(() => expect(screen.queryByRole('switch', { name: t('feedback.include') })).toBeNull())
    expect(screen.getByLabelText(t('feedback.preview'))).not.toHaveTextContent('toast-accepted')
    expect(service.calls.open).toBe(0)
  })
  it('offers a selectable project address if opening the browser fails and clears the error on retry', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), { native: true })
    const open = vi.spyOn(service, 'openLocation').mockRejectedValueOnce(new Error('private detail'))
    const { user } = mount(service)
    await loaded()
    const t = translator('zh-CN')
    const heart = screen.getByRole('button', { name: t('setup.project.hint') })
    await user.click(heart)
    expect(await screen.findByText(t('setup.project.failed'))).toBeVisible()
    expect(screen.getByText('https://github.com/EthenGod/ChatGPT-Proxy-Launcher')).toBeVisible()
    expect(screen.queryByText(/private detail/)).toBeNull()
    await user.click(screen.getByRole('button', { name: t('ui.understood') }))
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull())
    await user.click(heart)
    expect(await screen.findByRole('dialog')).toHaveAccessibleDescription(t('setup.project.star'))
    expect(screen.queryByText(t('setup.project.failed'))).toBeNull()
    expect(open).toHaveBeenCalledTimes(2)
  })

  it('saves local MCP and Meetings independently without changing the launcher arguments', async () => {
    const { user, service } = mount(); await loaded()
    const local = screen.getByRole('switch', { name: '为本地 MCP 使用代理' })
    const meetings = screen.getByRole('switch', { name: 'Meetings 代理（仅 Python）' })
    expect(meetings).toHaveAccessibleDescription('实验性')
    const preview = document.querySelector('.argument-preview')?.textContent
    for (const [button, expected] of [[meetings, [false, true]], [local, [true, true]], [meetings, [true, false]], [local, [false, false]]] as const) {
      await user.click(button)
      expect(document.querySelector('.argument-preview')?.textContent).toEqual(preview)
      await user.click(screen.getByRole('button', { name: '保存更改' }))
      await screen.findByRole('button', { name: '完成' })
      expect((await service.load()).mcp).toMatchObject({ local: expected[0], meetings: expected[1] })
      expect(local).toHaveAttribute('aria-checked', String(expected[0]))
      expect(meetings).toHaveAttribute('aria-checked', String(expected[1]))
    }
  })
  it('documents the Meetings limitation and only allows HTTP proxies', async () => {
    const { user } = mount(); await loaded()
    const meetings = screen.getByRole('switch', { name: 'Meetings 代理（仅 Python）' })
    const help = screen.getByRole('button', { name: 'Meetings 的代理范围' })
    await user.hover(help)
    await waitFor(() => expect(document.querySelector('.tooltip-popup[data-open]')).toHaveTextContent('主程序不受影响'))
    await user.click(help)
    const dialog = await screen.findByRole('dialog')
    expect(dialog).toHaveTextContent('只控制 Python 辅助程序的代理')
    expect(dialog).toHaveTextContent('主程序和录音的联网方式不变')
    await user.keyboard('{Escape}')
    await user.click(screen.getByRole('radio', { name: 'SOCKS5' }))
    expect(meetings).toHaveAttribute('data-disabled')
    expect(screen.getByRole('switch', { name: '为本地 MCP 使用代理' })).not.toHaveAttribute('data-disabled')
  })
  it('leaves MCP out of unrelated saves and clears just Meetings on an incompatible protocol', async () => {
    const { user, service } = mount(); await loaded()
    const save = vi.spyOn(service, 'save')
    const submit = async () => {
      await user.click(screen.getByRole('button', { name: '保存更改' }))
      await screen.findByRole('button', { name: '完成' })
    }
    await user.click(screen.getByRole('switch', { name: '为本地 MCP 使用代理' }))
    await user.click(screen.getByRole('switch', { name: 'Meetings 代理（仅 Python）' }))
    await submit()
    await user.click(screen.getByRole('switch', { name: '桌面快捷方式' }))
    await submit()
    expect(save).toHaveBeenNthCalledWith(2, expect.objectContaining({ desktop: false }))
    await user.click(screen.getByRole('radio', { name: 'HTTPS' }))
    await submit()
    expect(save).toHaveBeenNthCalledWith(3, expect.anything(), expect.objectContaining({ local: true, meetings: false }))
    await user.click(screen.getByRole('switch', { name: '使用指定代理' }))
    await submit()
    expect(save).toHaveBeenNthCalledWith(4, expect.anything(), expect.objectContaining({ local: false, meetings: false }))
  })
  it('validates initial settings and switches immediately and coalesces consecutive keystrokes', async () => {
    const base = new MockSetupService('normal', 0)
    const { options } = await base.load()
    const validate = vi.fn(async (input: SetupOptions) => ({ valid: true, arguments: input.extra, errors: {} }))
    const service = Object.assign(base, { validate })
    vi.useFakeTimers()
    try {
      const advance = (milliseconds: number) => act(async () => { await vi.advanceTimersByTimeAsync(milliseconds) })
      const { result, rerender, unmount } = renderHook((value: SetupOptions) =>
        useSetupValidation(service, value, 'en-US', false), { initialProps: options })
      await advance(0)
      expect(validate).toHaveBeenCalledExactlyOnceWith(options, expect.any(AbortSignal))
      const switched = { ...options, desktop: !options.desktop }
      rerender(switched)
      await advance(0)
      expect(validate).toHaveBeenLastCalledWith(switched, expect.any(AbortSignal))
      for (const extra of ['a', 'ab', 'abc']) {
        rerender({ ...switched, extra })
        await advance(15)
      }
      expect(validate).toHaveBeenCalledTimes(2)
      expect(result.current.validation).toBeNull()
      await advance(65)
      expect(validate).toHaveBeenCalledTimes(3)
      expect(result.current.validation?.arguments).toBe('abc')
      rerender({ ...switched, extra: 'pending' })
      unmount()
      await advance(180)
      expect(validate).toHaveBeenCalledTimes(3)
    } finally { vi.useRealTimers() }
  })
  it('finishes quick settings, validation and program reads before showing any placeholder', async () => {
    vi.useFakeTimers()
    try {
      const service = Object.assign(new MockSetupService('normal', 0), {
        native: true, validate: async () => ({ valid: true, arguments: 'ready', errors: {} }),
      })
      mount(service, true)
      const painted = '.setup-skeleton:not([data-skeleton-wait]), .program-placeholder:not([data-skeleton-wait]), .argument-preview .argument-current .skeleton-argument, .preview-checking'
      for (const elapsed of [0, 10, 10, 10, 180]) {
        await act(async () => { await vi.advanceTimersByTimeAsync(elapsed) })
        expect(document.querySelector(painted)).toBeNull()
      }
      expect(screen.getByRole('region', { name: '启动参数预览' })).toHaveTextContent('ready')
      expect(screen.getByText('Session Tools')).toBeVisible()
      expect(screen.getByRole('button', { name: '保存更改' })).toBeEnabled()
    } finally { vi.useRealTimers() }
  })
  it('gives the preview its own delay after a slow settings read', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      native: true, validate: () => new Promise<Validation>(resolve => {
        window.setTimeout(() => resolve({ valid: true, arguments: 'ready', errors: {} }), 35)
      }),
    })
    const snapshot = await service.load()
    let finishRead!: (value: typeof snapshot) => void
    vi.spyOn(service, 'load').mockImplementationOnce(() => new Promise(resolve => { finishRead = resolve }))
    vi.useFakeTimers()
    try {
      mount(service)
      const advance = (ms: number) => act(async () => { await vi.advanceTimersByTimeAsync(ms) })
      await advance(580)
      expect(document.querySelector('.setup-skeleton:not([data-skeleton-wait])')).toBeInTheDocument()
      await act(async () => finishRead(snapshot))
      const preview = screen.getByRole('region', { name: '启动参数预览' })
      expect(preview).toHaveAttribute('aria-busy', 'true')
      expect(preview.querySelector('.skeleton-argument, .preview-checking')).toBeNull()
      await advance(36)
      expect(preview).toHaveTextContent('ready')
      expect(preview).toHaveAttribute('aria-busy', 'false')
    } finally { vi.useRealTimers() }
  })
  it('delays the initial skeleton and keeps the error visible until a retry succeeds', async () => {
    const service = new MockSetupService('normal', 0)
    const snapshot = await service.load()
    let fail!: (reason: unknown) => void
    let finish!: (value: typeof snapshot) => void
    const read = vi.spyOn(service, 'load')
      .mockImplementationOnce(() => new Promise((_, reject) => { fail = reject }))
      .mockImplementationOnce(() => new Promise(resolve => { finish = resolve }))
    const { user } = mount(service)
    const main = screen.getByRole('main')
    const t = translator('zh-CN')
    expect(main).toHaveAttribute('aria-busy', 'true')
    expect(screen.getByRole('status')).toHaveTextContent(t('setup.preview.loading'))
    const skeleton = main.querySelector('.setup-skeleton')
    expect(skeleton).toHaveAttribute('aria-hidden', 'true')
    expect(skeleton).toHaveAttribute('data-skeleton-wait')
    await waitFor(() => expect(skeleton).not.toHaveAttribute('data-skeleton-wait'))
    expect(skeleton?.querySelector('button, input, [tabindex]')).toBeNull()
    expect(main.querySelector('.version-badge')).toBeNull()
    expect(screen.getByRole('button', { name: '关闭' })).toBeEnabled()
    await waitFor(() => expect(read).toHaveBeenCalledOnce())
    await act(async () => fail({ nativeError: 5 }))
    expect(screen.getByRole('alert')).toHaveTextContent(t('ui.load.failed'))
    expect(main.querySelector('.setup-skeleton')).toBeNull()
    await user.click(screen.getByRole('button', { name: t('ui.retry') }))
    expect(main.querySelector('.setup-skeleton')).toBeNull()
    expect(screen.getByRole('alert')).toHaveTextContent(t('ui.load.failed'))
    expect(screen.getByRole('button', { name: t('ui.retry') })).toBeDisabled()
    await act(async () => finish({ ...snapshot, setupVersion: '2.3.4' }))
    expect(main).toHaveAttribute('aria-busy', 'false')
    expect(main.querySelector('.setup-skeleton')).toBeNull()
    expect(main.querySelector('.version-badge')).toHaveTextContent('v2.3.4')
    expect(screen.getByRole('button', { name: '保存更改' })).toBeEnabled()
    expect(read).toHaveBeenCalledTimes(2)
  })
  it('preserves saved appearance preferences across a failed first read and retry', async () => {
    const persist = vi.fn(async (dark: boolean, language: string) => ({
      preferences: { dark, language, resolvedLanguage: language }, warnings: [],
    }))
    const service = Object.assign(new MockSetupService('normal', 0), { setPreferences: persist })
    const snapshot = await service.load()
    vi.spyOn(service, 'load').mockRejectedValueOnce({ nativeError: 5 }).mockResolvedValueOnce({
      ...snapshot, preferences: { dark: false, language: 'en-US', resolvedLanguage: 'en-US' },
    })
    const { user } = mount(service)
    await screen.findByRole('alert')
    await user.click(screen.getByRole('button', { name: '语言' }))
    expect(screen.queryByRole('menu')).toBeNull()
    await user.click(screen.getByRole('button', { name: '切换为浅色' }))
    expect(persist).not.toHaveBeenCalled()
    await user.click(screen.getByRole('button', { name: '重试' }))
    const theme = await screen.findByRole('button', { name: translator('en-US')('setup.theme.dark') })
    await user.click(theme)
    expect(persist).toHaveBeenCalledExactlyOnceWith(true, 'en-US')
  })
  it('shows the native conflict directory in save failure details', async () => {
    const service = new MockSetupService('normal', 0)
    const folder = 'C:\\Example\\保存冲突'
    vi.spyOn(service, 'save').mockResolvedValueOnce({
      commit: 'not-started', message: 'ui.save.failed', nativeError: 183, detail: 'Conflict', conflictDirectory: folder, tasks: [],
    })
    const { user } = mount(service); await loaded()
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await user.click(await screen.findByRole('button', { name: translator('zh-CN')('ui.details') }))
    expect(within(await screen.findByRole('dialog')).getByText(folder)).toBeVisible()
  })
  it('shows the conflicting folder and opens the native conflict location before retrying', async () => {
    const service = new MockSetupService('normal', 0)
    const folder = 'C:\\Example\\冲突目录'
    vi.spyOn(service, 'load').mockRejectedValueOnce({ nativeError: 183, message: 'Conflict', conflictDirectory: folder })
    const open = vi.spyOn(service, 'openLocation')
    const { user } = mount(service)
    expect(await screen.findByText(folder)).toBeVisible()
    await user.click(screen.getByRole('button', { name: translator('zh-CN')('ui.openconflictfolder') }))
    expect(open).toHaveBeenCalledExactlyOnceWith('conflict')
    await user.click(screen.getByRole('button', { name: translator('zh-CN')('ui.retry') }))
    await loaded()
    expect(screen.queryByText(folder)).toBeNull()
  })
  it('opens the fixed companion folder from same-name program conflict details', async () => {
    const folder = 'C:\\Example\\StartupApps'
    const service = Object.assign(new MockSetupService('first', 0), {
      selectProgram: vi.fn().mockRejectedValue({ nativeError: 183, conflictDirectory: folder }),
    })
    const open = vi.spyOn(service, 'openLocation')
    const { user } = mount(service); await loaded()
    const t = translator('zh-CN')
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    await user.click(await screen.findByRole('button', { name: '添加程序…' }))
    await user.click(await screen.findByRole('button', { name: t('ui.details'), description: t('setup.error.add') }))
    const dialog = within(await screen.findByRole('dialog', { name: t('ui.error.title') }))
    expect(dialog.getByText(folder)).toBeVisible()
    await user.click(dialog.getByRole('button', { name: t('ui.openconflictfolder') }))
    expect(open).toHaveBeenCalledExactlyOnceWith('program-conflict')
  })
  it.each([['zh-CN', '绕过'], ['en-US', 'bypass'], ['ja-JP', '除外']])('renders the shared native Codex help in %s', async (language, bypassTerm) => {
    Object.defineProperty(navigator, 'language', { configurable: true, value: language })
    const t = translator(language)
    const { user } = mount()
    await screen.findByRole('textbox', { name: t('setup.label.port') })
    const envRow = screen.getByRole('switch', { name: t('setup.option.codex') }).closest('.setting-row')
    const cloud = screen.getByRole('switch', { name: t('setup.option.cloudcodex') })
    expect(envRow?.nextElementSibling).toBe(cloud.closest('.setting-row'))
    expect(cloud).toHaveAttribute('aria-checked', 'true')
    await user.click(screen.getByRole('button', { name: t('setup.help.codex') }))
    const dialog = await screen.findByRole('dialog')
    const paragraphs = [...dialog.querySelectorAll('.help-paragraphs > p')].map(p => p.textContent)
    expect(paragraphs).toEqual(t('help.codex').split('\n'))
    expect(paragraphs).not.toContain('')
    expect(dialog).toHaveAccessibleDescription(paragraphs.join(' '))
    await user.keyboard('{Escape}')
    const cloudHelp = await screen.findByRole('button', { name: t('setup.help.cloudcodex') })
    expect(cloudHelp.closest('.setting-row')).toBe(cloud.closest('.setting-row'))
    fireEvent.change(screen.getByRole('textbox', { name: t('setup.label.host') }), { target: { value: '例え.test' } })
    expect(cloud).toHaveAttribute('aria-disabled', 'true')
    const cloudDescription = t('help.cloudcodex').split('\n').join(' ')
    expect(cloudDescription).toContain(bypassTerm)
    expect(cloudDescription).toContain('Punycode')
    await user.click(cloudHelp)
    expect(await screen.findByRole('dialog')).toHaveAccessibleDescription(cloudDescription)
    await user.keyboard('{Escape}')
    await waitFor(() => expect(cloudHelp).toHaveFocus())
    await user.keyboard('{Enter}')
    expect(await screen.findByRole('dialog')).toHaveAccessibleDescription(cloudDescription)
  })
  it('retains values and disabled silent mode across language and theme changes', async () => {
    const { user, host } = mount(new MockSetupService('silent', 0)); await loaded()
    expect(host.setTheme).toHaveBeenLastCalledWith(true)
    expect(screen.getByRole('switch', { name: '静默启动' })).toHaveAttribute('aria-disabled', 'true')
    expect(screen.getByRole('switch', { name: '静默启动' })).toHaveAttribute('aria-checked', 'true')
    expect(screen.getByRole('switch', { name: '静默启动' })).toHaveAccessibleDescription('暂不可用')
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '12345' } })
    await user.click(screen.getByRole('button', { name: '切换为浅色' }))
    expect(document.documentElement).toHaveClass('light')
    expect(host.setTheme).toHaveBeenLastCalledWith(false)
    await user.click(screen.getByRole('button', { name: '语言' }))
    await user.click(await screen.findByRole('menuitemradio', { name: 'English' }))
    expect(await screen.findByRole('textbox', { name: 'Port' })).toHaveValue('12345')
    expect(screen.getByRole('region', { name: 'Launch argument preview' })).toHaveTextContent('--no-startup-window')
    expect(host.setTheme).toHaveBeenCalledTimes(2)
  })
  it('keeps option text passive while switches retain their names and keyboard behavior', async () => {
    const { user, service } = mount(); await loaded()
    for (const name of ['登录时启动', '桌面快捷方式', '应用于 Codex 环境变量', '修复云端 Codex 对话无法连接']) {
      const toggle = screen.getByRole('switch', { name })
      const checked = toggle.getAttribute('aria-checked')
      await user.click(screen.getByText(name, { selector: '.setting-label > span' }))
      expect(toggle).toHaveAttribute('aria-checked', checked)
      await user.click(toggle)
      expect(toggle).toHaveAttribute('aria-checked', checked === 'true' ? 'false' : 'true')
      await user.keyboard(' ')
      expect(toggle).toHaveAttribute('aria-checked', checked)
      await user.keyboard('{Enter}')
      expect(toggle).toHaveAttribute('aria-checked', checked === 'true' ? 'false' : 'true')
      await user.keyboard('{Enter}')
      expect(toggle).toHaveAttribute('aria-checked', checked)
    }
    await user.click(screen.getByRole('heading', { name: '代理' }))
    expect(screen.getByRole('switch', { name: '使用指定代理' })).toHaveAttribute('aria-checked', 'true')
    expect(service.calls.detect).toBe(0)
  })
  it('shows edits on the save action and clears the marker when the edit is undone', async () => {
    const { user } = mount(); await loaded()
    const save = screen.getByRole('button', { name: '保存更改' })
    const codex = screen.getByRole('switch', { name: '应用于 Codex 环境变量' })
    expect(save).not.toHaveAttribute('data-edited')
    await user.click(codex)
    expect(save).toHaveAttribute('data-edited')
    expect(save).toHaveAccessibleDescription('有更改待保存')
    expect(screen.getByRole('status')).toBeEmptyDOMElement()
    await user.click(codex)
    expect(save).not.toHaveAttribute('data-edited')
    expect(save).not.toHaveAttribute('aria-describedby')
    expect(screen.getByRole('status')).toHaveTextContent('请先保存工作')
  })
  it('retires a footer action immediately and reuses its row when an exit reverses', async () => {
    mount(); await loaded()
    const port = screen.getByRole<HTMLInputElement>('textbox', { name: '端口' })
    const valid = port.value
    port.focus()
    fireEvent.change(port, { target: { value: '0' } })
    const review = screen.getByRole('button', { name: '查看输入问题' })
    const row = review.closest('.status-presence')!
    let finish!: () => void
    const finished = new Promise<void>(resolve => { finish = resolve })
    Object.defineProperty(row, 'getAnimations', { value: () => [{ finished }] })

    fireEvent.change(port, { target: { value: valid } })
    expect(row).toHaveAttribute('inert')
    expect(row).toHaveAttribute('aria-hidden', 'true')
    expect(screen.queryByRole('button', { name: '查看输入问题' })).toBeNull()
    fireEvent.click(review)
    expect(port).toHaveFocus()

    fireEvent.change(port, { target: { value: '0' } })
    await act(async () => { finish() })
    expect(screen.getByRole('button', { name: '查看输入问题' })).toBe(review)
    expect(row).not.toHaveAttribute('inert')
    fireEvent.change(port, { target: { value: valid } })
    await waitFor(() => expect(row).not.toBeInTheDocument())
  })
  it('keeps the quit reminder alongside a single warning when both preferences fail', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      setPreferences: vi.fn().mockRejectedValue(new Error('Preferences unavailable')),
    })
    const { user } = mount(service); await loaded()
    await user.click(screen.getByRole('button', { name: '切换为浅色' }))
    const status = screen.getByRole('status')
    expect(await within(status).findByText('未能保存语言和外观偏好。')).toBeInTheDocument()
    expect(status.querySelectorAll('[data-tone=warning]')).toHaveLength(1)
    expect(status).toHaveTextContent('请先保存工作')
  })
  it.each([[false, false], [true, false], [false, true], [true, true]])(
    'saves and restores the two independent Codex options (env %s, cloud %s)', async (codexEnv, cloudCodex) => {
      const { user, service } = mount(); await loaded()
      const env = screen.getByRole('switch', { name: '应用于 Codex 环境变量' })
      const cloud = screen.getByRole('switch', { name: '修复云端 Codex 对话无法连接' })
      if (!codexEnv) await user.click(env)
      if (!cloudCodex) await user.click(cloud)
      const args = document.querySelector('.argument-preview')?.textContent
      expect(args?.startsWith(cloudCodex ? '--proxy-server=' : '--launcher-no-cloud-proxy --proxy-server=')).toBe(true)
      expect(screen.getByRole('status').textContent?.includes('请先保存工作')).toBe(codexEnv)
      await user.click(screen.getByRole('button', { name: '保存更改' }))
      await screen.findByRole('button', { name: '完成' })
      expect((await service.load()).options).toMatchObject({ codexEnv, cloudCodex })
      expect(env).toHaveAttribute('aria-checked', String(codexEnv))
      expect(cloud).toHaveAttribute('aria-checked', String(cloudCodex))
    })
  it('explains, previews and saves the alias fallback without changing the cloud switch', async () => {
    const { user, service } = mount(); await loaded()
    const t = translator('zh-CN')
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    const trigger = await screen.findByRole('button', { name: t('setup.label.fallback') })
    expect(trigger).toHaveTextContent('停止启动（默认）')
    expect(screen.getByText(t('setup.fallback.stophint'))).toBeInTheDocument()
    const appIdHint = t('setup.fallback.appidhint')
    expect(document.querySelector('.argument-preview')).not.toHaveTextContent('--launcher-fallback=')
    await user.click(screen.getByRole('button', { name: t('setup.help.fallback') }))
    const help = await screen.findByRole('dialog')
    expect(help).toHaveTextContent(appIdHint)
    expect(help).toHaveTextContent('Skydive')
    await user.keyboard('{Escape}')
    await waitFor(() => expect(screen.queryByRole('dialog')).not.toBeInTheDocument())
    await user.click(trigger)
    const choices = await screen.findAllByRole('menuitemradio')
    expect(choices.map(item => item.textContent)).toEqual([
      t('setup.fallback.stop'), t('setup.fallback.appid'), t('setup.fallback.direct'),
    ])
    expect(choices[0]).toHaveAttribute('aria-checked', 'true')
    await user.click(screen.getByRole('menuitemradio', { name: t('setup.fallback.appid') }))
    expect(screen.getByText(appIdHint)).toHaveTextContent(/TUN 模式.*无法加载云端 Codex 对话/)
    expect(document.querySelector('.argument-preview')).toHaveTextContent('--launcher-fallback=app-id --proxy-server=')
    await user.click(trigger)
    await user.click(await screen.findByRole('menuitemradio', { name: t('setup.fallback.direct') }))
    expect(screen.queryByText(appIdHint)).not.toBeInTheDocument()
    expect(document.querySelector('.argument-preview')).toHaveTextContent('--launcher-fallback=direct --proxy-server=')
    expect(screen.getByText(t('setup.fallback.directhint'))).toBeInTheDocument()
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await screen.findByRole('button', { name: '完成' })
    expect((await service.load()).options).toMatchObject({ fallback: 'direct', cloudCodex: true })
  })
  it('keeps the cloud preference when SOCKS5 makes it unavailable', async () => {
    const { user, service } = mount(); await loaded()
    const cloud = screen.getByRole('switch', { name: '修复云端 Codex 对话无法连接' })
    await user.click(screen.getByRole('radio', { name: 'HTTPS' }))
    expect(document.querySelector('.argument-preview')).toHaveTextContent('--proxy-server=https://')
    await user.click(screen.getByRole('radio', { name: 'SOCKS5' }))
    expect(cloud).toHaveAttribute('aria-checked', 'true')
    expect(cloud).toHaveAttribute('aria-disabled', 'true')
    expect(document.querySelector('.argument-preview')).toHaveTextContent('--proxy-server=socks5://')
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await screen.findByRole('button', { name: '完成' })
    expect((await service.load()).options).toMatchObject({ protocol: 'socks5', codexEnv: true, cloudCodex: true })
    await user.click(screen.getByRole('radio', { name: 'HTTP' }))
    expect(cloud).toHaveAttribute('aria-checked', 'true')
    expect(cloud).not.toHaveAttribute('aria-disabled', 'true')
  })
  it('fades from one decorative snapshot to the latest selectable arguments across a burst of changes', async () => {
    const started: string[] = []
    let finish!: () => void
    const finished = new Promise<void>(resolve => { finish = resolve })
    vi.spyOn(HTMLElement.prototype, 'getAnimations').mockImplementation(function (this: HTMLElement) {
      if (!this.matches('.argument-preview[data-swapping] > .argument-current')) return []
      started.push(this.textContent ?? '')
      return [{ animationName: 'argument-enter', finished } as unknown as CSSAnimation]
    })
    mount(); await loaded()
    const region = screen.getByRole('region', { name: '启动参数预览' })
    const preview = region.querySelector('pre')!
    const current = within(region).getByText(/--proxy-server=/)
    const previous = preview.closest('.argument-scroll')!.querySelector('.argument-previous')!
    expect(preview.closest('.scroll-viewport')).not.toContainElement(previous as HTMLElement)
    const port = screen.getByRole('textbox', { name: '端口' })
    const original = current.textContent
    fireEvent.click(screen.getByRole('switch', { name: '应用于 Codex 环境变量' }))
    expect(started).toEqual([])
    const textNode = current.firstChild
    fireEvent.change(port, { target: { value: '12345' } })
    expect(previous).toHaveAttribute('data-text', original)
    expect(previous).toHaveAttribute('aria-hidden', 'true')
    expect(previous).toHaveAttribute('inert')
    expect(previous).toBeEmptyDOMElement()
    fireEvent.change(port, { target: { value: '23456' } })
    expect(started).toEqual([expect.stringContaining(':12345')])
    expect(previous).toHaveAttribute('data-text', original)
    expect(preview).toHaveTextContent(':23456')
    expect(preview.textContent).toBe(current.textContent)
    expect(current.firstChild).toBe(textNode)
    await act(async () => finish())
    expect(preview).not.toHaveAttribute('data-swapping')
    expect(previous).not.toHaveAttribute('data-text')
    fireEvent.change(port, { target: { value: '70000' } })
    fireEvent.change(port, { target: { value: '23456' } })
    expect(preview).toHaveTextContent(':23456')
    expect(started).toHaveLength(1)
  })
  it('reveals the current preview on focus and preserves a backward selection through a pending update', async () => {
    let finish!: () => void
    const finished = new Promise<void>(resolve => { finish = resolve })
    vi.spyOn(HTMLElement.prototype, 'getAnimations').mockImplementation(function (this: HTMLElement) {
      return this.matches('.argument-preview[data-swapping] > .argument-current')
        ? [{ animationName: 'argument-enter', finished } as unknown as CSSAnimation] : []
    })
    mount(); await loaded()
    const preview = document.getElementById('validation-message')!
    const current = preview.querySelector('.argument-current')!
    const port = screen.getByRole('textbox', { name: '端口' })
    fireEvent.change(port, { target: { value: '12345' } })
    expect(preview).toHaveAttribute('data-swapping')
    preview.focus()
    expect(preview).not.toHaveAttribute('data-swapping')
    const selection = window.getSelection()!
    const text = current.firstChild!
    selection.setBaseAndExtent(text, current.textContent!.length, text, 0)
    fireEvent.change(port, { target: { value: '80' } })
    expect(current).toHaveTextContent(':80')
    expect(preview).toHaveFocus()
    expect(preview).not.toHaveAttribute('data-swapping')
    expect(selection.toString()).toBe(current.textContent)
    expect(selection.anchorOffset).toBe(current.textContent!.length)
    expect(selection.focusOffset).toBe(0)
    await act(async () => finish())
    expect(preview.closest('.argument-scroll')!.querySelector('.argument-previous')).not.toHaveAttribute('data-text')
  })
  it.each([true, false])('retains cloud preference %s across bypass rules and internationalized proxy hosts', async checked => {
    const { user } = mount(); await loaded()
    const t = translator('zh-CN')
    const cloud = screen.getByRole('switch', { name: t('setup.option.cloudcodex') })
    const env = screen.getByRole('switch', { name: t('setup.option.codex') })
    if (!checked) await user.click(cloud)
    await user.click(screen.getByRole('button', { name: t('setup.section.advanced') }))
    const bypass = await screen.findByRole('textbox', { name: t('ui.bypass') })
    const host = screen.getByRole('textbox', { name: t('setup.label.host') })
    fireEvent.change(bypass, { target: { value: '*.example.test' } })
    expect(cloud).toHaveAttribute('aria-disabled', 'true')
    expect(cloud).toHaveAttribute('aria-checked', String(checked))
    expect(env).not.toHaveAttribute('aria-disabled', 'true')
    fireEvent.change(bypass, { target: { value: ' \t\u3000' } })
    expect(cloud).not.toHaveAttribute('aria-disabled', 'true')
    fireEvent.change(host, { target: { value: '例え.test' } })
    expect(cloud).toHaveAttribute('aria-disabled', 'true')
    fireEvent.change(host, { target: { value: 'xn--r8jz45g.test' } })
    expect(cloud).not.toHaveAttribute('aria-disabled', 'true')
    expect(cloud).toHaveAttribute('aria-checked', String(checked))
  })
  it('starts the language snapshot after the menu has closed', async () => {
    const popupAtSnapshot: boolean[] = []
    Object.defineProperty(document, 'startViewTransition', { configurable: true, value: (commit: () => void) => {
      popupAtSnapshot.push(!!document.querySelector('.menu-popup'))
      const ready = Promise.resolve().then(commit)
      return { ready, finished: ready, skipTransition() {} }
    } })
    try {
      const { user } = mount(); await loaded()
      await user.click(screen.getByRole('button', { name: '语言' }))
      await user.click(await screen.findByRole('menuitemradio', { name: 'English' }))
      await screen.findByRole('textbox', { name: 'Port' })
      expect(popupAtSnapshot).toEqual([false])
    } finally { Reflect.deleteProperty(document, 'startViewTransition') }
  })
  it('preserves hidden fields and detects once when the proxy is reopened from the keyboard', async () => {
    const { user, service } = mount(); await loaded()
    expect(service.calls.detect).toBe(0)
    let finish!: (value: Awaited<ReturnType<typeof service.detectPort>>) => void
    const detect = vi.spyOn(service, 'detectPort').mockImplementation(() => new Promise(resolve => { finish = resolve }))
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '24680' } })
    const proxy = screen.getByRole('switch', { name: '使用指定代理' })
    await user.click(screen.getByRole('switch', { name: '修复云端 Codex 对话无法连接' }))
    await user.click(proxy)
    await waitFor(() => expect(screen.queryByRole('textbox', { name: '端口' })).not.toBeInTheDocument())
    expect(document.querySelector('.argument-preview')).toHaveTextContent('--launcher-no-cloud-proxy')
    expect(document.querySelector('.argument-preview')).not.toHaveTextContent('--proxy-server=')
    expect(proxy).toHaveFocus()
    await user.keyboard(' ')
    expect(await screen.findByRole('textbox', { name: '端口' })).toHaveValue('24680')
    expect(detect).toHaveBeenCalledExactlyOnceWith('http', '127.0.0.1')
    await act(async () => finish({port:'7897', source:'Clash Verge Rev', message:''}))
    expect(screen.getByRole('textbox', { name: '端口' })).toHaveValue('7897')
    expect(await screen.findByText('来源：Clash Verge Rev')).toBeInTheDocument()
    expect(proxy).toHaveFocus()
    expect(screen.getByRole('switch', { name: '应用于 Codex 环境变量' })).toHaveAttribute('aria-checked', 'true')
    expect(screen.getByRole('switch', { name: '修复云端 Codex 对话无法连接' })).toHaveAttribute('aria-checked', 'false')
  })
  it('keeps newer manual input when an older port detection resolves', async () => {
    const { service, user } = mount(); await loaded()
    let resolve!: (result: Awaited<ReturnType<typeof service.detectPort>>) => void
    vi.spyOn(service, 'detectPort').mockImplementation(() => new Promise(done => { resolve = done }))
    await user.click(screen.getByRole('button', { name: '检测端口' }))
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '24680' } })
    await act(async () => resolve({port: '7897', source: 'Demo', message: ''}))
    expect(screen.getByRole('textbox', { name: '端口' })).toHaveValue('24680')
    expect(screen.queryByText(/已填入检测/)).not.toBeInTheDocument()
    expect(document.querySelector('.detect-glyph')).toHaveAttribute('data-phase', 'idle')
  })
  it('shows a fast detection immediately and only shows progress for a longer request', async () => {
    const validate = vi.fn(async () => ({ valid: true, arguments: '--args', errors: {} }))
    const service = Object.assign(new MockSetupService('normal', 0), { native: true, validate })
    let finish!: (value: Awaited<ReturnType<typeof service.detectPort>>) => void
    const detect = vi.spyOn(service, 'detectPort').mockImplementation(() => new Promise(resolve => { finish = resolve }))
    mount(service); await loaded()
    const save = screen.getByRole('button', { name: '保存更改' })
    await waitFor(() => expect(save).toBeEnabled())
    const button = screen.getByRole('button', { name: '检测端口' })
    const glyph = button.querySelector('.detect-glyph')
    act(() => button.focus())
    vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] })
    try {
      fireEvent.click(button)
      fireEvent.click(button)
      expect(detect).toHaveBeenCalledOnce()
      expect(button).toHaveFocus()
      expect(button).toHaveAttribute('aria-busy', 'true')
      await act(async () => { await vi.advanceTimersByTimeAsync(80) })
      expect(glyph).toHaveAttribute('data-phase', 'pending')
      await act(async () => finish({ port: '7890', source: 'Demo', message: '' }))
      expect(glyph).toHaveAttribute('data-phase', 'found')
      expect(button).toHaveAttribute('aria-busy', 'false')
      expect(save).toBeEnabled()
      await act(async () => { await vi.advanceTimersByTimeAsync(600) })
      fireEvent.click(button)
      await act(async () => finish({ port: '7890', source: 'Demo', message: '' }))
      await act(async () => { await vi.advanceTimersByTimeAsync(200) })
      expect(glyph).toHaveAttribute('data-phase', 'found')
      await act(async () => { await vi.advanceTimersByTimeAsync(600) })
      expect(glyph).toHaveAttribute('data-phase', 'idle')
      expect(validate).toHaveBeenCalledOnce()

      fireEvent.click(button)
      await act(async () => { await vi.advanceTimersByTimeAsync(180) })
      expect(glyph).toHaveAttribute('data-phase', 'scanning')
      await act(async () => finish({ port: null, source: '', message: '' }))
      expect(glyph).toHaveAttribute('data-phase', 'idle')
      expect(button).toHaveFocus()
      expect(screen.getByRole('textbox', { name: '端口' })).toHaveValue('7890')
    } finally { vi.useRealTimers() }
  })
  it('dismisses a notice separately and opens full detection details with the keyboard', async () => {
    const { user } = mount(); await loaded()
    await user.click(screen.getByRole('button', { name: '检测端口' }))
    await user.hover(await screen.findByRole('button', { name: /查看详情: 已填入端口/ }))
    await user.click(await screen.findByRole('button', { name: '关闭提示' }))
    expect(screen.queryByRole('dialog', { name: '临时提示' })).not.toBeInTheDocument()
    await user.click(screen.getByRole('button', { name: '检测端口' }))
    const open = await screen.findByRole('button', { name: /查看详情: 已填入端口/ })
    act(() => open.focus())
    await user.keyboard('{Enter}')
    const dialog = await screen.findByRole('dialog', { name: '临时提示' })
    expect(dialog).toHaveTextContent('已填入端口 7897')
    expect(dialog).toHaveTextContent('演示数据')
    expect(dialog).toHaveTextContent('检测不代表联网已成功')
    expect(screen.queryByRole('button', { name: '关闭提示' })).not.toBeInTheDocument()
    await user.keyboard('{Escape}')
    await waitFor(() => expect(screen.getByRole('button', { name: '关闭' })).toHaveFocus())
  })
  it('opens structured error details from the whole notice without losing the persistent error', async () => {
    const { service, user } = mount(); await loaded()
    vi.spyOn(service, 'detectPort').mockRejectedValue({ nativeError: 5, message: 'Read access denied' })
    await user.click(screen.getByRole('button', { name: '检测端口' }))
    await user.click(await screen.findByRole('button', { name: /查看详情: 检测失败/ }))
    const dialog = await screen.findByRole('dialog', { name: '临时提示' })
    const t = translator('zh-CN')
    expect(dialog.querySelector('code')).toHaveTextContent('5')
    expect(dialog).toHaveTextContent(t('ui.error.access.meaning'))
    expect(dialog).toHaveTextContent(t('ui.error.access.explanation'))
    expect(dialog).toHaveTextContent(t('ui.error.access.action'))
    await user.keyboard('{Escape}')
    await waitFor(() => expect(screen.getByRole('button', { name: '关闭' })).toHaveFocus())
    expect(screen.getByRole('alert')).toHaveTextContent('检测失败，请手动填写端口')
    await user.click(screen.getByRole('button', { name: '查看详情' }))
    expect(await screen.findByRole('dialog', { name: t('ui.error.title') })).toHaveTextContent('5')
  })
  it('confirms dirty close and returns focus on Escape', async () => {
    const { user, host } = mount(); await loaded()
    await user.click(screen.getByRole('switch', { name: '桌面快捷方式' }))
    const close = screen.getByRole('button', { name: '关闭' })
    await user.click(close)
    const dialog = await screen.findByRole('dialog')
    await waitFor(() => expect(within(dialog).getByRole('button', { name: '继续编辑' })).toHaveFocus())
    await user.keyboard('{Escape}')
    await waitFor(() => expect(close).toHaveFocus())
    expect(host.close).not.toHaveBeenCalled()
    await user.click(close)
    await user.click(await screen.findByRole('button', { name: '放弃并关闭' }))
    expect(host.close).toHaveBeenCalledOnce()
  })
  it('locks the form while closing, merges repeated requests and unlocks after a close failure', async () => {
    let drained!: () => void
    const settled = vi.fn().mockImplementationOnce(() => new Promise<void>(resolve => { drained = resolve }))
    const { user, host, requestClose, service } = mount(Object.assign(new MockSetupService('normal', 0), { settled }))
    await loaded()
    vi.mocked(host.close).mockRejectedValueOnce(new Error('Window unavailable'))
    const port = screen.getByRole('textbox', { name: '端口' })
    const save = screen.getByRole('button', { name: '保存更改' })
    requestClose()
    requestClose()
    expect(settled).toHaveBeenCalledOnce()
    expect(host.close).not.toHaveBeenCalled()
    expect(port).toBeDisabled()
    expect(save).toBeDisabled()
    await user.click(save)
    expect(service.calls.save).toBe(0)
    await act(async () => drained())
    await waitFor(() => expect(port).toBeEnabled())
    expect(host.close).toHaveBeenCalledOnce()
    expect(screen.getByRole('alert')).toHaveTextContent(translator('zh-CN')('ui.close.failed'))
    requestClose()
    await waitFor(() => expect(host.close).toHaveBeenCalledTimes(2))
  })
  it('asks about unsaved work once and allows an explicitly confirmed unload', async () => {
    let drained!: () => void
    const settled = () => new Promise<void>(resolve => { drained = resolve })
    const { user, host, requestClose } = mount(Object.assign(new MockSetupService('normal', 0), { settled }))
    await loaded()
    await user.click(screen.getByRole('switch', { name: '桌面快捷方式' }))
    expect(window.dispatchEvent(new Event('beforeunload', { cancelable: true }))).toBe(false)
    requestClose()
    await user.click(await screen.findByRole('button', { name: '放弃并关闭' }))
    expect(window.dispatchEvent(new Event('beforeunload', { cancelable: true }))).toBe(true)
    expect(screen.getByRole('button', { name: '继续编辑' })).toBeDisabled()
    await act(async () => drained())
    expect(host.close).toHaveBeenCalledOnce()
  })
  it('marks a new detected port as unsaved after a successful save', async () => {
    const { user } = mount(); await loaded()
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await screen.findByRole('button', { name: '完成' })
    await user.click(screen.getByRole('button', { name: '检测端口' }))
    await waitFor(() => expect(screen.getByRole('textbox', { name: '端口' })).toHaveValue('7897'))
    expect(screen.getByRole('button', { name: '保存更改' })).toBeEnabled()
    expect(screen.getByRole('button', { name: '保存更改' })).toHaveAccessibleDescription('有更改待保存')
    expect(screen.getByRole('button', { name: '保存更改' })).toHaveAttribute('data-edited')
    expect(screen.getByRole('status')).toHaveTextContent('请先保存工作')
    await user.click(screen.getByRole('button', { name: '关闭' }))
    expect(await screen.findByRole('dialog', {name:'关闭配置工具'})).toHaveTextContent('放弃并关闭')
  })
  it('dismisses an open help dialog on native close and restores its trigger', async () => {
    const { user, host, requestClose } = mount(); await loaded()
    const help = screen.getByRole('button', { name: '代理设置说明' })
    await user.click(help)
    await screen.findByRole('dialog')
    requestClose()
    await waitFor(() => expect(help).toHaveFocus())
    expect(host.close).not.toHaveBeenCalled()
  })
  it('blocks repeated saving and native close while a save is pending', async () => {
    const { service, user, host, requestClose } = mount(); await loaded()
    let resolve!: (value: Awaited<ReturnType<typeof service.save>>) => void
    const save = vi.spyOn(service, 'save').mockImplementation(() => new Promise(done => { resolve = done }))
    const button = screen.getByRole('button', { name: '保存更改' })
    await user.dblClick(button)
    requestClose()
    expect(save).toHaveBeenCalledOnce(); expect(host.close).not.toHaveBeenCalled()
    expect(screen.getByRole('textbox', { name: '端口' })).toBeDisabled()
    const state = await service.load()
    let finishRead!: (value: typeof state) => void
    vi.spyOn(service, 'load').mockImplementationOnce(() => new Promise(done => { finishRead = done }))
    await act(async () => resolve({ commit: 'saved', message: 'setup.status.saved', tasks: [] }))
    expect(button).toHaveTextContent(translator('zh-CN')('setup.status.saving'))
    expect(document.querySelector('.skeleton-bar')).toBeNull()
    await act(async () => finishRead(state))
    await waitFor(() => expect(screen.getByRole('button', { name: '完成' })).toHaveFocus())
    expect(screen.queryByRole('button', { name: '保存更改' })).not.toBeInTheDocument()
    expect(screen.getByRole('status')).toHaveTextContent(/^已保存$/)
    requestClose(); await waitFor(() => expect(host.close).toHaveBeenCalledOnce())
  })
  it('returns focus to help after saving and accepts Enter on dialog actions', async () => {
    const { user } = mount(); await loaded()
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await screen.findByRole('button', { name: '完成' })
    const help = screen.getByRole('button', { name: '代理设置说明' })
    await user.click(help)
    const dialog = await screen.findByRole('dialog', { name: '代理设置说明' })
    await waitFor(() => expect(within(dialog).getByRole('button', { name: '知道了' })).toHaveFocus())
    await user.keyboard('{Enter}')
    await waitFor(() => expect(help).toHaveFocus())
    expect(screen.getByRole('button', { name: '完成' })).toBeEnabled()
  })
  it.each(['save-error', 'rollback', 'incomplete'] as const)('keeps inputs and distinguishes %s', async scenario => {
    const { user } = mount(new MockSetupService(scenario, 0)); await loaded()
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '12345' } })
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    const expected = scenario === 'save-error' ? /尚未写入/ : scenario === 'rollback' ? /已恢复原配置/ : /回滚未完成/
    expect(await screen.findByRole('alert')).toHaveTextContent(expected)
    expect(screen.getByRole('textbox', { name: '端口' })).toHaveValue('12345')
    if (scenario === 'incomplete') expect(screen.getByRole('button', { name: '保存更改' })).toBeDisabled()
  })
  it('does not report an unavailable save response as not written', async () => {
    const { user, service } = mount(); await loaded()
    vi.spyOn(service, 'save').mockRejectedValue(new Error('disconnected'))
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    expect(await screen.findByRole('alert')).toHaveTextContent('保存结果无法确认')
    expect(screen.getByRole('button', { name: '保存更改' })).toBeDisabled()
  })
  it('replaces stale warnings, version and form values with the saved snapshot', async () => {
    const service = new MockSetupService('normal', 0)
    const clean = await service.load()
    const notice = 'Invalid shortcut arguments'
    vi.spyOn(service, 'load')
      .mockResolvedValueOnce({ ...clean, validArguments: false, notice })
      .mockResolvedValueOnce({ ...clean, deployedVersion: '9.8.7', options: { ...clean.options, port: '8123' } })
    const { user } = mount(service)
    await loaded()
    expect(screen.getByText(notice)).toBeInTheDocument()
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await screen.findByText('已部署 v9.8.7')
    expect(screen.queryByText(notice)).toBeNull()
    expect(screen.getByRole('textbox', { name: '端口' })).toHaveValue('8123')
    expect(screen.getByRole('button', { name: '完成' })).toBeEnabled()
  })
  it('keeps the submitted Codex choice when the preference could not be written', async () => {
    const service = new MockSetupService('normal', 0)
    const save = vi.spyOn(service, 'save').mockImplementation(async options => ({
      commit: 'saved', message: 'setup.status.saved', tasks: [], warnings: ['setup.status.envunsaved'], options,
    }))
    const { user } = mount(service); await loaded()
    await user.click(screen.getByRole('switch', { name: '应用于 Codex 环境变量' }))
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await user.click(within(await screen.findByRole('dialog')).getByRole('button', { name: '知道了' }))
    expect(screen.getByRole('switch', { name: '应用于 Codex 环境变量' })).toHaveAttribute('aria-checked', 'false')
    expect(screen.getByRole('button', { name: '完成' })).toBeEnabled()
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '8124' } })
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await waitFor(() => expect(save).toHaveBeenCalledTimes(2))
    expect(save.mock.calls[1]?.[0]).toMatchObject({ codexEnv: false, port: '8124' })
  })
  it('refreshes a native warning in the chosen language while keeping edited fields', async () => {
    const service = new MockSetupService('normal', 0)
    const clean = await service.load()
    vi.spyOn(service, 'load').mockResolvedValueOnce({ ...clean, notice: '原警告' })
      .mockResolvedValueOnce({ ...clean, notice: 'Startup conflict' })
    Object.assign(service, { setPreferences: async (dark: boolean, language: string) => ({
      preferences: { dark, language, resolvedLanguage: language }, warnings: [],
    }) })
    const { user } = mount(service); await loaded()
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '8125' } })
    await user.click(screen.getByRole('button', { name: '语言' }))
    await user.click(await screen.findByRole('menuitemradio', { name: 'English' }))
    expect(await screen.findByText('Startup conflict')).toBeInTheDocument()
    expect(screen.getByRole('textbox', { name: 'Port' })).toHaveValue('8125')
  })
  it.each([['1.0.3', false], ['', false], ['1.0.4', true], ['1.2.0-beta.3', true]] as const)(
    'uses the installed version %s when explaining when a new program will run', async (version, ready) => {
      const service = new MockSetupService('normal', 0)
      const state = await service.load()
      vi.spyOn(service, 'load').mockResolvedValue({ ...state, deployed: true, deployedVersion: version })
      const { user } = mount(service, true); await loaded()
      await user.click(await screen.findByRole('button', { name: '添加程序…' }))
      await user.click(within(await screen.findByRole('dialog')).getByRole('button', { name: '选择' }))
      expect(await screen.findByText(translator('zh-CN')(ready ? 'setup.status.added' : 'setup.status.addeddeploy'))).toBeInTheDocument()
    })
  it('preserves a confirmed save and its follow-ups when the readback fails', async () => {
    const service = new MockSetupService('warnings', 0)
    const state = await service.load()
    vi.spyOn(service, 'load').mockResolvedValueOnce({ ...state, pendingUpdate: true, repairFailed: true })
      .mockRejectedValueOnce({ nativeError: 5 })
    const { user } = mount(service)
    await loaded()
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    const dialog = await screen.findByRole('dialog', { name: '已保存，请完成以下操作' })
    expect(dialog.querySelectorAll('.followup')).toHaveLength(2)
    await user.click(within(dialog).getByRole('button', { name: '知道了' }))
    expect(await screen.findByText('已部署，版本无法识别')).toBeInTheDocument()
    expect(screen.getByRole('alert')).toHaveTextContent(translator('zh-CN')('ui.save.refreshfailed'))
    expect(screen.queryByText(translator('zh-CN')('ui.update.pending'))).toBeNull()
    expect(screen.queryByText(translator('zh-CN')('ui.update.repairfailed'))).toBeNull()
    expect(screen.getByRole('button', { name: '完成' })).toBeEnabled()
    expect(service.calls.save).toBe(1)
  })
  it('keeps committed settings when follow-up tasks are still needed', async () => {
    const { user, host } = mount(new MockSetupService('warnings', 0)); await loaded()
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    const dialog = await screen.findByRole('dialog')
    expect(dialog).toHaveTextContent('已保存')
    await user.click(within(dialog).getByRole('button', { name: '知道了' }))
    await user.click(screen.getByRole('button', { name: '完成' }))
    expect(host.close).toHaveBeenCalledOnce()
    expect(screen.queryByText('放弃并关闭')).not.toBeInTheDocument()
  })
  it('only reads nodes and tests the selected strategy on demand, then saves the opaque ID', async () => {
    const { user, service } = mount(new MockSetupService('first', 0))
    const read = vi.spyOn(service, 'chatRouteNodes')
    const test = vi.spyOn(service, 'testChatRouteUdp')
    const configure = vi.spyOn(service, 'configureChatRoute')
    await loaded()
    await user.click(await screen.findByRole('button', { name: '添加 ChatRoute' }))
    const prompt = within(await screen.findByRole('dialog'))
    expect(prompt.queryByText('原生 UDP 不通时')).toBeNull()
    await user.click(prompt.getByRole('switch', { name: 'WebRTC' }))
    expect(read).not.toHaveBeenCalled()
    expect(test).not.toHaveBeenCalled()
    await user.click(prompt.getByRole('button', { name: '测试当前代理' }))
    expect(await prompt.findByText('48 ms')).toBeInTheDocument()
    expect(prompt.getByText('收到回包，握手未完成')).toBeInTheDocument()
    expect(test).toHaveBeenCalledWith(7890, '')
    await user.click(prompt.getByRole('button', { name: '原生 UDP 不通时' }))
    await user.click(await screen.findByRole('menuitemradio', { name: '尝试 UDP over TCP v1' }))
    const confirm = prompt.getByRole('button', { name: '加入链式启动' })
    expect(confirm).toBeDisabled()
    expect(prompt.queryByText('48 ms')).toBeNull()
    await user.click(prompt.getByRole('button', { name: '读取本机节点' }))
    expect(read).toHaveBeenCalledOnce()
    await user.click(await prompt.findByRole('button', { name: '备用节点' }))
    await user.click(await screen.findByRole('menuitemradio', { name: /Sample/ }))
    await user.click(prompt.getByRole('button', { name: '测试所选节点' }))
    const udpRoute = 'uot1-' + 'a'.repeat(64)
    expect(await prompt.findByText('62 ms')).toBeInTheDocument()
    expect(test).toHaveBeenLastCalledWith(7890, udpRoute)
    await user.click(confirm)
    expect(configure).toHaveBeenCalledWith({ remove: false, port: 7890, rtc: true, quic: false, udpRoute })
  })

  it('shows the saved UDP strategy in ChatRoute settings and clears it with the last UDP switch', async () => {
    const source = new MockSetupService('normal', 0)
    await source.configureChatRoute({ remove: false, port: 1080, rtc: true, quic: false })
    const item = source.programs.find(p => p.name === 'ChatRoute')!
    const service = Object.assign(source, {
      readProgramSettings: vi.fn().mockResolvedValue({
        fields: [{ key: 'socksPort', type: 'number', label: 'SOCKS5', min: 1, max: 65535, apply: 'restart' },
          { key: 'rtc', type: 'switch', label: 'WebRTC', apply: 'restart' },
          { key: 'quic', type: 'switch', label: 'QUIC', apply: 'restart' },
          { key: 'udpRoute', type: 'text', label: 'UDP fallback', apply: 'restart' }],
        values: { socksPort: 1080, rtc: true, quic: false, udpRoute: 'node-' + 'a'.repeat(64) }, manifest: 'before',
      }),
      writeProgramSettings: vi.fn().mockResolvedValue({ state: 'pending', revision: item.revision }),
    })
    const { user } = mount(service, true)
    const row = (await screen.findByText('ChatRoute')).closest('li')!
    await user.click(within(row).getByRole('button'))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    expect(await dialog.findByText('改用指定节点')).toBeVisible()
    expect(dialog.queryByLabelText('UDP fallback')).toBeNull()
    await user.click(dialog.getByRole('button', { name: '读取本机节点' }))
    expect(await dialog.findByText(/Sample/)).toBeInTheDocument()
    await user.click(dialog.getByRole('switch', { name: 'WebRTC' }))
    expect(dialog.queryByText('改用指定节点')).toBeNull()
    await user.click(dialog.getByRole('button', { name: '保存更改' }))
    expect(service.writeProgramSettings).toHaveBeenCalledWith(item.id, expect.any(String), 'before',
      { socksPort: 1080, rtc: false, quic: false, udpRoute: '' }, false)
  })

  it('confirms ChatRoute separately, validates the port and refreshes after registering or removing', async () => {
    const { user, service } = mount(new MockSetupService('first', 0))
    const configure = vi.spyOn(service, 'configureChatRoute')
    await loaded()
    const trigger = await screen.findByRole('button', { name: '添加 ChatRoute' })
    expect(trigger.closest('#proxy-details')).not.toBeNull()
    expect(service.calls.list).toBe(0)
    await user.click(trigger)
    let prompt = within(await screen.findByRole('dialog'))
    expect(prompt.getByText(/WinDivert 2.2/)).toBeInTheDocument()
    expect(prompt.getByText(/管理员权限/)).toBeInTheDocument()
    await user.click(prompt.getByRole('button', { name: '取消' }))
    expect(configure).not.toHaveBeenCalled()
    await user.click(trigger)
    prompt = within(await screen.findByRole('dialog'))
    const port = prompt.getByLabelText('本机 SOCKS5 或混合端口')
    expect(port).toHaveValue('7890')
    await user.clear(port)
    await user.type(port, '65536')
    const confirm = prompt.getByRole('button', { name: '加入链式启动' })
    expect(confirm).toBeDisabled()
    await user.clear(port)
    await user.type(port, '1080')
    const rtc = prompt.getByRole('switch', { name: 'WebRTC' })
    expect(rtc).toHaveAttribute('aria-checked', 'false')
    await user.click(rtc)
    configure.mockRejectedValueOnce({ nativeError: 10045 })
    await user.click(confirm)
    expect(await prompt.findByRole('alert')).toHaveTextContent('UDP')
    expect(service.programs).toHaveLength(0)
    await user.click(confirm)
    expect(configure).toHaveBeenLastCalledWith({ remove: false, port: 1080, rtc: true, quic: false })
    expect(service.calls.list).toBe(0)
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    expect((await screen.findByText('ChatRoute')).closest('li')).toHaveTextContent('已验证')
    await user.click(await screen.findByRole('button', { name: '移除 ChatRoute' }))
    prompt = within(await screen.findByRole('dialog', { name: '移除 ChatRoute' }))
    await user.click(prompt.getByRole('button', { name: '移除' }))
    expect(await screen.findByRole('button', { name: '添加 ChatRoute' })).toBeInTheDocument()
    expect(configure).toHaveBeenLastCalledWith({ remove: true, port: 0, rtc: false, quic: false })
    expect(service.calls.save).toBe(0)
  })
  it('adds the original shortcut with arguments immediately without dirtying settings', async () => {
    const { user, service, host } = mount(new MockSetupService('first', 0)); await loaded()
    expect(service.calls.list).toBe(0)
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    expect(await screen.findByText('暂无附加程序')).toBeInTheDocument()
    await user.click(await screen.findByRole('button', { name: '添加程序…' }))
    await user.click(within(await screen.findByRole('dialog')).getByRole('button', { name: '选择' }))
    await waitFor(() => expect(service.programs).toHaveLength(1))
    expect(service.programs[0]).toMatchObject({ name: 'Notes.lnk', path: 'C:\\Apps\\ChatGPT Launcher\\StartupApps\\Notes.lnk', arguments: '--profile "Work notes"', status: 'ordinary' })
    expect(await screen.findByText(translator('zh-CN')('setup.status.addeddeploy'))).toBeInTheDocument()
    expect(await within(screen.getByRole('region', { name: '附加程序' })).findByText('Notes.lnk')).toBeInTheDocument()
    expect(service.calls.save).toBe(0)
    await user.click(screen.getByRole('button', { name: '关闭' }))
    expect(host.close).toHaveBeenCalledOnce()
  })
  it('toggles registered and ordinary companion programs without opening details or saving drafts', async () => {
    const { user, service } = mount(new MockSetupService('normal', 0), true)
    await loaded()
    const update = vi.spyOn(service, 'setProgramEnabled')
    const host = screen.getByRole('textbox', { name: '地址' })
    fireEvent.change(host, { target: { value: 'localhost' } })
    for (const [name, key] of [['Session Tools', 'example.session-tools'], ['Quick Notes.lnk', 'Quick Notes.lnk']] as const) {
      const control = await screen.findByRole('switch', { name: '启用 ' + name, checked: true })
      await user.click(control)
      await waitFor(() => expect(control).not.toBeChecked())
      expect(update).toHaveBeenLastCalledWith(key, expect.any(String), false)
      expect(screen.queryByRole('dialog')).toBeNull()
      expect(control.closest('li')).toHaveTextContent('已停用')
      control.focus()
      await user.keyboard(' ')
      await waitFor(() => expect(control).toBeChecked())
      expect(update).toHaveBeenLastCalledWith(key, expect.any(String), true)
    }
    expect(host).toHaveValue('localhost')
    expect(service.calls.save).toBe(0)
    expect(update).toHaveBeenCalledTimes(4)
  })
  it('rechecks companion programs on a stale toggle and keeps the actual state', async () => {
    const { user, service } = mount(new MockSetupService('normal', 0), true)
    await loaded()
    const control = await screen.findByRole('switch', { name: '启用 Session Tools' })
    vi.spyOn(service, 'setProgramEnabled').mockRejectedValueOnce({ nativeError: 1237 })
    await user.click(control)
    await screen.findAllByText('程序信息已变更。请核对列表后重试。')
    await waitFor(() => expect(service.calls.list).toBeGreaterThan(1))
    expect(control).toBeChecked()
    expect(service.calls.save).toBe(0)
  })
  it('refreshes only the companion list and badges validated registrations', async () => {
    const { user, service } = mount(); await loaded()
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    const area = within(screen.getByRole('region', { name: '附加程序' }))
    expect((await area.findByText('Session Tools')).closest('li')).toHaveTextContent('已适配')
    expect(area.getByText('Quick Notes.lnk').closest('li')).toHaveTextContent('未适配')
    const hostInput = screen.getByRole('textbox', { name: '地址' })
    fireEvent.change(hostInput, { target: { value: 'localhost' } })
    const adapted = service.programs[1]!
    service.programs = [{ ...adapted, status: 'adapted-disabled' }, { ...adapted, id: 'broken', name: 'Missing', status: 'invalid' }]
    fireEvent.focus(window)
    await area.findByText('已停用')
    expect(area.getByText('Session Tools').closest('li')).toHaveTextContent('已适配')
    expect(area.getByText('Missing').closest('li')).toHaveTextContent('注册异常')
    expect(area.getByText('Missing').closest('li')).not.toHaveTextContent('已适配')
    expect(area.queryByText('Quick Notes.lnk')).toBeNull()
    const read = vi.spyOn(service, 'listPrograms').mockRejectedValueOnce({ nativeError: 5 })
    await user.click(area.getByRole('button', { name: '刷新附加程序列表' }))
    await area.findByText('未能刷新程序列表')
    expect(area.getByText('Session Tools')).toBeInTheDocument()
    await user.click(area.getByRole('button', { name: '查看详情' }))
    expect(await screen.findByRole('dialog')).toHaveTextContent('错误码 5')
    await user.keyboard('{Escape}')
    read.mockResolvedValueOnce({ entries: [], incomplete: true })
    await user.click(area.getByRole('button', { name: '刷新附加程序列表' }))
    await area.findByText('部分程序未能列出')
    expect(area.queryByText('暂无附加程序')).toBeNull()
    expect(hostInput).toHaveValue('localhost')
    expect(service.calls.load).toBe(1)
    expect(service.calls.save).toBe(0)
  })
  it.each([
    ['zh-CN', '依赖未满足', '已适配'],
    ['en-US', 'Unmet dependency', 'Adapted'],
    ['ja-JP', '依存条件を満たせません', '規格対応'],
  ])(
    'shows adaptation and an unmet dependency in the %s program list and details', async (language, label, badge) => {
      const service = new MockSetupService('normal', 0)
      const snapshot = await service.load()
      snapshot.preferences = { ...snapshot.preferences, language, resolvedLanguage: language }
      vi.spyOn(service, 'load').mockResolvedValue(snapshot)
      const program = service.programs[1]!
      service.programs = [{ ...program, status: 'dependency-blocked' }]
      const { user } = mount(service, true)
      const row = await screen.findByRole('button', { name: new RegExp(program.name) })
      expect(row).toHaveTextContent(label)
      expect(row).toHaveTextContent(badge)
      await user.click(row)
      const dialog = await screen.findByRole('dialog')
      expect(dialog).toHaveTextContent(label)
      expect(dialog).toHaveTextContent(badge)
    })
  it('skips unrelated program rows during edits but reads a replacement on focus', async () => {
    const service = new MockSetupService('normal', 0)
    const draw = vi.fn()
    const entry = { id: 'sample', status: 'ordinary' as const, name: 'sample.cmd', path: 'D:\\sample.cmd', arguments: '',
      get icon() { draw(); return undefined } }
    const list = vi.spyOn(service, 'listPrograms').mockResolvedValue({ entries: [entry], incomplete: false })
    mount(service, true)
    await screen.findByText('sample.cmd')
    const directory = screen.getByRole('textbox', { name: '部署目录' })
    expect(draw).toHaveBeenCalled()
    draw.mockClear()
    for (const value of ['D:\\a', 'D:\\ab', 'D:\\abc']) fireEvent.change(directory, { target: { value } })
    expect(directory).toHaveValue('D:\\abc')
    expect(draw).not.toHaveBeenCalled()
    expect(list).toHaveBeenCalledOnce()
    list.mockResolvedValueOnce({ entries: [{ ...entry, name: 'changed.cmd' }], incomplete: false })
    fireEvent.focus(window)
    await screen.findByText('changed.cmd')
    expect(screen.queryByText('sample.cmd')).toBeNull()
  })
  it('updates hidden launch details on an otherwise identical row after refresh', async () => {
    const service = new MockSetupService('normal', 0)
    const row = { id: 'sample', status: 'ordinary' as const, name: 'sample.cmd', path: 'D:\\sample.cmd',
      arguments: '--before', revision: 'on:1:2:3' }
    let finish!: (result: ProgramList) => void
    vi.spyOn(service, 'listPrograms').mockResolvedValueOnce({ entries: [row], incomplete: false })
      .mockImplementationOnce(() => new Promise(resolve => { finish = resolve }))
    const { user } = mount(service, true)
    const item = (await screen.findByText(row.name)).closest('li')!
    const toggle = within(item).getByRole('switch')
    const change = vi.spyOn(service, 'setProgramEnabled')
    await waitFor(() => expect(toggle).not.toHaveAttribute('aria-disabled', 'true'))
    fireEvent.focus(window)
    const results = item.closest('.program-results')!
    expect(results).toHaveAttribute('data-refreshing')
    expect(toggle).toBeDisabled()
    expect(toggle).toHaveAttribute('aria-disabled', 'true')
    fireEvent.click(toggle)
    await waitFor(() => expect(results).not.toHaveAttribute('data-refreshing'))
    expect(toggle).toBeDisabled()
    fireEvent.click(toggle)
    expect(change).not.toHaveBeenCalled()
    await act(async () => finish({ entries: [{ ...row, arguments: '--after' }], incomplete: false }))
    expect(toggle).not.toHaveAttribute('aria-disabled', 'true')
    expect(results).not.toHaveAttribute('data-refreshing')
    expect(toggle).toBeEnabled()
    await user.click(within(item).getByRole('button'))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    expect(dialog.getByText('--after')).toBeVisible()
    expect(dialog.queryByText('--before')).toBeNull()
  })
  it('keeps program results, empty states and errors visible while refreshing', async () => {
    const service = new MockSetupService('first', 0)
    let finish!: (result: ProgramList) => void
    let fail!: (reason: unknown) => void
    vi.spyOn(service, 'listPrograms').mockImplementation(() => new Promise((resolve, reject) => {
      finish = resolve; fail = reject
    }))
    const { user } = mount(service, true)
    const group = await screen.findByRole('region', { name: '附加程序' })
    const refresh = within(group).getByRole('button', { name: '刷新附加程序列表' })
    const result = group.querySelector('.program-results')!
    const placeholder = group.querySelector('.program-placeholder')!
    expect(placeholder).toHaveAttribute('data-skeleton-wait')
    await waitFor(() => expect(placeholder).not.toHaveAttribute('data-skeleton-wait'))
    expect(placeholder).toHaveAttribute('aria-hidden', 'true')
    expect(group.querySelector('[aria-live]')).toHaveTextContent('正在读取附加程序')
    expect(result).not.toContainElement(group.querySelector('[aria-live]'))
    await act(async () => finish({ entries: [], incomplete: false }))
    await user.click(refresh)
    expect(result).toHaveAttribute('aria-busy', 'true')
    expect(result).toHaveTextContent('暂无附加程序')
    expect(result.querySelector('.skeleton-bar')).toBeNull()
    await act(async () => fail({ nativeError: 5 }))
    await user.click(refresh)
    expect(result).toHaveTextContent('未能刷新程序列表')
    expect(result.querySelector('.skeleton-bar')).toBeNull()
    await act(async () => finish({ entries: [], incomplete: true }))
    expect(result).toHaveTextContent('部分程序未能列出')
    expect(result).not.toHaveTextContent('暂无附加程序')
  })
  it('does not let an old directory read replace the list after an import', async () => {
    const service = new MockSetupService('first', 0)
    let finish!: (result: ProgramList) => void
    vi.spyOn(service, 'listPrograms').mockImplementationOnce(() => new Promise(resolve => { finish = resolve }))
    const { user } = mount(service); await loaded()
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    await user.click(screen.getByRole('button', { name: '添加程序…' }))
    await user.click(within(await screen.findByRole('dialog')).getByRole('button', { name: '选择' }))
    const area = within(screen.getByRole('region', { name: '附加程序' }))
    await area.findByText('Notes.lnk')
    await act(async () => finish({ entries: [], incomplete: false }))
    expect(area.getByText('Notes.lnk')).toBeInTheDocument()
  })
  it('shows the current program path and arguments as hover moves between rows', async () => {
    const { user, service } = mount(new MockSetupService('programs', 0), true)
    const label = (name: string) => screen.findByRole('button', { name: new RegExp(name) })
    for (const name of ['Quick Notes', 'Meeting Notes and Transcription Archive']) {
      const row = await label(name)
      const program = service.programs.find(entry => entry.name.startsWith(name))!
      await user.hover(row)
      await waitFor(() => {
        const popups = document.querySelectorAll('.tooltip-popup[data-open]')
        expect(popups).toHaveLength(1)
        expect(popups[0]?.textContent).toBe(program.path + '\n' + program.arguments)
      })
    }
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    await waitFor(() => expect(document.querySelector('.tooltip-popup')).toBeNull())
  })
  it('coalesces overlapping source checks and ignores the stale response', async () => {
    const proof = { sourceProof: 'a'.repeat(64), verification: 'https://github.com/example/demo/releases/tag/v1.0.0' }
    let finish!: (result: typeof proof) => void
    const first = new Promise<typeof proof>(resolve => { finish = resolve })
    const service = Object.assign(new MockSetupService('normal', 0), {
      verifySources: vi.fn().mockReturnValueOnce(first).mockResolvedValue([]),
    })
    await service.configureChatRoute({ remove: false, port: 1080, rtc: false, quic: false })
    const program = service.programs.find(p => p.name === 'ChatRoute')!
    delete program.verification
    program.candidate = 'b'.repeat(64)
    mount(service, true)
    const row = (await screen.findByText('ChatRoute')).closest('li')!
    await waitFor(() => expect(service.verifySources).toHaveBeenCalledTimes(1))
    for (const count of [2, 3]) {
      program.candidate = String(count).repeat(64)
      fireEvent.focus(window)
      await waitFor(() => expect(service.calls.list).toBe(count))
      await waitFor(() => expect(row.closest('.program-results')).toHaveAttribute('aria-busy', 'false'))
    }
    expect(service.verifySources).toHaveBeenCalledTimes(1)
    await act(async () => { finish(proof); await first })
    expect(service.verifySources).toHaveBeenCalledTimes(2)
    expect(service.verifySources).toHaveBeenLastCalledWith([{ id: program.id, candidate: '3'.repeat(64) }], false)
    expect(row).not.toHaveTextContent('发布来源匹配')
    expect(row).toHaveTextContent('已适配')
  })
  it('updates the existing installation without deploying a changed directory or closing the form', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      checkUpdate: vi.fn().mockResolvedValue({ status: 'ok', preview: false }),
      updateInstalled: vi.fn().mockResolvedValue({ version: '1.5.0' }),
    })
    const initial = await service.load()
    vi.spyOn(service, 'load').mockResolvedValue({ ...initial, versionOrder: -1, setupVersion: '1.5.0' })
    const { user } = mount(service, true)
    const directory = await screen.findByRole('textbox', { name: '部署目录' })
    await waitFor(() => expect(service.checkUpdate).toHaveBeenCalledOnce())
    for (const value of ['D:', 'D:\\D', 'D:\\Draft']) fireEvent.change(directory, { target: { value } })
    await user.click(await screen.findByRole('button', { name: '立即更新' }))
    expect(service.updateInstalled).toHaveBeenCalledWith(initial.options.directory, initial.deployedVersion)
    expect(directory).toHaveValue('D:\\Draft')
    expect(service.checkUpdate).toHaveBeenCalledOnce()
    expect(service.calls.save).toBe(0)
    expect(screen.queryByRole('button', { name: '立即更新' })).toBeNull()
  })
  it('shows only current repair warnings even if a network check finishes after saving', async () => {
    let finish!: (value: unknown) => void
    const service = Object.assign(new MockSetupService('normal', 0), {
      checkUpdate: vi.fn().mockReturnValue(new Promise(resolve => { finish = resolve })),
    })
    const state = await service.load()
    vi.spyOn(service, 'load').mockResolvedValueOnce({ ...state, repairFailed: true }).mockResolvedValue(state)
    const { user } = mount(service)
    const warning = translator('zh-CN')('ui.update.repairfailed')
    await screen.findByText(warning)
    await waitFor(() => expect(service.checkUpdate).toHaveBeenCalledOnce())
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    await waitFor(() => expect(screen.queryByText(warning)).toBeNull())
    await act(async () => finish({ status: 'ok', preview: false, repairFailed: true }))
    expect(screen.queryByText(warning)).toBeNull()
  })
  it('keeps the installed version but offers no unusable retry without a pending record', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      updateInstalled: vi.fn().mockResolvedValue({ version: '1.5.1', checkerFailed: true, pendingUpdate: false }),
      retryUpdate: vi.fn(),
    })
    const initial = await service.load()
    vi.spyOn(service, 'load').mockResolvedValue({ ...initial, versionOrder: -1, setupVersion: '1.5.1' })
    const { user } = mount(service)
    await user.click(await screen.findByRole('button', { name: '立即更新' }))
    await screen.findByText(translator('zh-CN')('ui.update.pending'))
    expect(screen.getByText('本机启动器 v1.5.1')).toBeVisible()
    expect(screen.queryByRole('button', { name: '重试添加更新检查' })).toBeNull()
  })
  it('retries a failed checker registration without touching other changes', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      checkUpdate: vi.fn().mockResolvedValue({ status: 'failed', preview: false }),
      retryUpdate: vi.fn().mockResolvedValue({}),
    })
    const initial = await service.load()
    vi.spyOn(service, 'load').mockResolvedValue({ ...initial, pendingUpdate: true })
    const { user } = mount(service, true)
    const directory = await screen.findByRole('textbox', { name: '部署目录' })
    fireEvent.change(directory, { target: { value: 'D:\\Draft' } })
    await user.click(await screen.findByRole('button', { name: '重试添加更新检查' }))
    expect(service.retryUpdate).toHaveBeenCalledOnce()
    expect(screen.queryByRole('button', { name: '重试添加更新检查' })).toBeNull()
    expect(directory).toHaveValue('D:\\Draft')
    expect(service.calls.save).toBe(0)
  })
  it('retires only the resolved checker warning after retrying registration', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), { retryUpdate: vi.fn().mockResolvedValue({}) })
    const initial = await service.load()
    vi.spyOn(service, 'load').mockResolvedValueOnce(initial).mockResolvedValue({ ...initial, pendingUpdate: true })
    vi.spyOn(service, 'save').mockResolvedValue({ commit: 'saved', message: 'setup.status.saved',
      warnings: ['ui.update.pending', 'setup.status.envunsaved'], tasks: [] })
    const { user } = mount(service)
    await loaded()
    await user.click(screen.getByRole('button', { name: '保存更改' }))
    const first = within(await screen.findByRole('dialog'))
    expect(first.getByText(translator('zh-CN')('ui.update.pending'))).toBeVisible()
    await user.click(first.getByRole('button', { name: '知道了' }))
    await user.click(await screen.findByRole('button', { name: '重试添加更新检查' }))
    await user.click(await screen.findByRole('button', { name: '查看详情' }))
    expect(screen.queryByText(translator('zh-CN')('ui.update.pending'))).toBeNull()
    expect(await screen.findByText(translator('zh-CN')('setup.status.envunsaved'))).toBeVisible()
  })
  it('checks on opening, copies the literal PowerShell command and can switch back to GitHub', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      checkUpdate: vi.fn().mockResolvedValueOnce({ status: 'important', preview: false, tag: 'v1.6.2', command: 'test command' })
        .mockResolvedValueOnce({ status: 'available', preview: true, tag: 'v1.7.0-beta.2' }),
      openRelease: vi.fn().mockResolvedValue(undefined),
    })
    const { user } = mount(service, true)
    const copy = vi.spyOn(navigator.clipboard, 'writeText').mockResolvedValue()
    await user.click(await screen.findByRole('button', { name: '复制指令' }))
    expect(copy).toHaveBeenCalledWith('test command')
    expect(service.checkUpdate).toHaveBeenCalledWith(false, undefined)
    await user.click(screen.getByText('仅正式版'))
    await user.click(await screen.findByText('包含测试版'))
    await user.click(await screen.findByRole('button', { name: '前往 GitHub 下载' }))
    expect(service.checkUpdate).toHaveBeenLastCalledWith(true, true)
    expect(service.openRelease).toHaveBeenCalledWith('v1.7.0-beta.2')
    expect(service.calls.save).toBe(0)
  })
  it('keeps the update scope visible while checking and never reopens a collapsed panel on a late reply', async () => {
    let resolve!: (value: unknown) => void
    const service = Object.assign(new MockSetupService('normal', 0), {
      checkUpdate: vi.fn().mockResolvedValueOnce({ status: 'ok', preview: false })
        .mockReturnValueOnce(new Promise(done => { resolve = done })),
    })
    const { user } = mount(service)
    const toggle = await screen.findByRole('button', { name: '配置器更新' })
    expect(toggle).toHaveAttribute('aria-expanded', 'false')
    await user.click(toggle)
    await screen.findByText('配置器已是最新版')
    expect(screen.getAllByRole('button', { name: '检查更新' })).toHaveLength(1)
    await user.click(screen.getByRole('button', { name: '更新范围' }))
    await user.click(await screen.findByRole('menuitemradio', { name: '包含测试版' }))
    const channel = screen.getByRole('button', { name: '更新范围' })
    expect(channel).toHaveTextContent('包含测试版')
    expect(channel).toBeDisabled()
    expect(screen.getByRole('button', { name: '检查更新' })).toBeDisabled()
    expect(screen.queryByText('配置器已是最新版')).toBeNull()
    await user.click(toggle)
    await act(async () => resolve({ status: 'available', preview: true, tag: 'v2.0.0-beta.1' }))
    expect(toggle).toHaveAttribute('aria-expanded', 'false')
    expect(toggle).toHaveTextContent('v2.0.0-beta.1')
    expect(service.checkUpdate).toHaveBeenCalledTimes(2)
  })
  it('drops stale download actions on a failed refresh and reports clipboard errors separately', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      checkUpdate: vi.fn().mockResolvedValueOnce({ status: 'important', tag: 'v2.0.0', command: 'test command', preview: true })
        .mockResolvedValueOnce({ status: 'limit', preview: true, tag: 'v2.0.0' })
        .mockRejectedValueOnce(new Error()),
      openRelease: vi.fn(),
    })
    const { user } = mount(service)
    vi.spyOn(navigator.clipboard, 'writeText').mockRejectedValue(new Error())
    await user.click(await screen.findByRole('button', { name: '复制指令' }))
    await screen.findByText(/复制失败/)
    expect(screen.getByText('test command')).toBeVisible()
    await user.click(screen.getByRole('button', { name: '检查更新' }))
    await screen.findByText(/GitHub 请求次数/)
    expect(screen.queryByText('test command')).toBeNull()
    expect(screen.queryByText(/复制失败/)).toBeNull()
    expect(screen.queryByText('前往 GitHub 下载')).toBeNull()
    await user.click(screen.getByRole('button', { name: '检查更新' }))
    await screen.findByText(/未能检查更新/)
    expect(screen.getByRole('button', { name: '更新范围' })).toHaveTextContent('包含测试版')
    expect(service.checkUpdate).toHaveBeenLastCalledWith(true, undefined)
  })
  it('can repair missing files but refuses an unknown, invalid, newer or unconfigured target', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      checkUpdate: vi.fn().mockResolvedValue({ status: 'failed', preview: false }),
      updateInstalled: vi.fn().mockResolvedValue({ version: '1.5.1' }),
    })
    const initial = await service.load()
    const load = vi.spyOn(service, 'load')
    for (const bad of [{ versionOrder: 1 }, { versionOrder: -1, deployedVersion: '' },
      { versionOrder: -1, validArguments: false }, { deployed: false, hasSettings: false, deployedVersion: '' }]) {
      load.mockResolvedValueOnce({ ...initial, ...bad } as typeof initial)
      mount(service)
      await screen.findByRole('button', { name: '配置器更新' })
      expect(screen.queryByRole('button', { name: /立即更新|修复启动器/ })).toBeNull()
      cleanup()
    }
    load.mockResolvedValueOnce({ ...initial, deployed: false, deployedVersion: '' })
    const { user } = mount(service)
    await user.click(await screen.findByRole('button', { name: '修复启动器' }))
    expect(service.updateInstalled).toHaveBeenCalledWith(initial.options.directory, '')
    await screen.findByText('本机启动器 v1.5.1')
    expect(service.calls.save).toBe(0)
  })
  it('requires a new downgrade confirmation for this version and location and keeps unsaved edits on cancel', async () => {
    const service = new MockSetupService('normal', 0)
    const initial = await service.load()
    vi.spyOn(service, 'load').mockResolvedValue({ ...initial, versionOrder: 1, deployedVersion: '9.0.0' })
    const save = vi.spyOn(service, 'save')
    const { user } = mount(service, true)
    const directory = await screen.findByRole('textbox', { name: '部署目录' })
    fireEvent.change(directory, { target: { value: 'D:\\Pending' } })
    const apply = screen.getByRole('button', { name: '保存更改' })
    await waitFor(() => expect(apply).toBeEnabled())
    await user.click(apply)
    await user.click(await screen.findByRole('button', { name: '取消' }))
    expect(save).not.toHaveBeenCalled()
    expect(directory).toHaveValue('D:\\Pending')
    await user.click(apply)
    await user.click(await screen.findByRole('button', { name: '确认回退' }))
    expect(save).toHaveBeenCalledWith(expect.objectContaining({ downgradeFrom: '9.0.0', downgradeTarget: initial.options.directory }))
  })
  it('edits only declared program settings and preserves hidden choices across a restart request', async () => {
    const fields = [
      { key: 'port', label: '本地端口', group: '转发选项', type: 'number', min: 1, max: 65535, apply: 'restart' },
      { key: 'enable', label: '记录运行状态', type: 'switch', apply: 'immediate' },
      { key: 'file', label: '输出文件', type: 'file', when: { key: 'enable', equals: true } },
      { key: 'label', label: '名称', type: 'text' },
      { key: 'method', label: '连接方式', type: 'select', choices: [{ label: '自动选择', value: 'auto' }] },
      { key: 'services', label: '服务', type: 'multi', choices: [{ label: '会议转发', value: 'meetings' }] },
    ]
    const values = { port: 1080, enable: false, file: 'C:\\old.log', label: 'test', method: 'auto', services: [] }
    const service = Object.assign(new MockSetupService('normal', 0), {
      readProgramSettings: vi.fn().mockResolvedValue({ fields, values, manifest: 'revision' }),
      chooseSettingFile: vi.fn().mockResolvedValue('C:\\new.log'),
      writeProgramSettings: vi.fn(),
    })
    const item = service.programs.find(p => p.id === 'example.session-tools')!
    service.writeProgramSettings.mockImplementation(async () => {
      item.revision = 'reg:' + '1'.repeat(64)
      return { state: 'unconfirmed', revision: item.revision }
    })
    const { user } = mount(service, true)
    const row = (await screen.findByText('Session Tools')).closest('li')!
    await user.click(within(row).getByRole('button'))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    const port = await dialog.findByLabelText('本地端口')
    expect(dialog.getByText('转发选项')).toBeVisible()
    expect(dialog.getByText('自动选择')).toBeVisible()
    const save = dialog.getByRole('button', { name: '保存并重启此程序' })
    fireEvent.change(port, { target: { value: '65536' } })
    expect(save).toBeDisabled()
    fireEvent.change(port, { target: { value: '1080' } })
    const normalSave = dialog.getByRole('button', { name: '保存更改' })
    expect(normalSave).toBeDisabled()
    expect(dialog.queryByLabelText('输出文件')).toBeNull()
    const enable = dialog.getByRole('switch', { name: '记录运行状态' })
    await user.click(enable)
    await user.click(dialog.getByRole('button', { name: '浏览…' }))
    expect(dialog.getByLabelText('输出文件')).toHaveValue('C:\\new.log')
    await user.click(enable)
    expect(normalSave).toBeDisabled()
    fireEvent.change(port, { target: { value: '8090' } })
    await user.click(dialog.getByRole('switch', { name: '会议转发' }))
    await user.click(save)
    expect(service.writeProgramSettings).toHaveBeenCalledWith('example.session-tools', expect.any(String), 'revision',
      { ...values, port: 8090, services: ['meetings'] }, true)
    await user.click(await dialog.findByRole('button', { name: '恢复上次设置' }))
    expect(service.writeProgramSettings).toHaveBeenLastCalledWith('example.session-tools', 'reg:' + '1'.repeat(64),
      'revision', values, false)
    expect(service.calls.save).toBe(0)
  })
  it('rechecks the saved revision in details and rejects changes from another writer', async () => {
    const source = new MockSetupService('normal', 0)
    await source.configureChatRoute({ remove: false, port: 1080, rtc: false, quic: false })
    const item = source.programs.find(p => p.name === 'ChatRoute')!
    const service = Object.assign(source, {
      readProgramSettings: vi.fn().mockResolvedValue({
        fields: [{ key: 'rtc', type: 'switch', label: 'WebRTC', apply: 'restart' }],
        values: { rtc: false }, manifest: 'original',
      }),
      writeProgramSettings: vi.fn(async () => {
        item.revision = 'reg:' + '2'.repeat(64)
        item.arguments = '--saved'
        return { state: 'pending' as const, revision: item.revision }
      }),
    })
    const { user } = mount(service, true)
    const row = (await screen.findByText('ChatRoute')).closest('li')!
    await user.click(within(row).getByRole('button'))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    await user.click(await dialog.findByRole('switch', { name: 'WebRTC' }))
    await user.click(dialog.getByRole('button', { name: '保存更改' }))
    await dialog.findByText('--saved')
    expect(dialog.getByText('已验证')).toBeVisible()
    expect(service.readProgramSettings).toHaveBeenCalledTimes(1)
    item.revision = 'reg:' + '3'.repeat(64)
    fireEvent.focus(window)
    await dialog.findByText('程序信息已变更。请核对列表后重试。')
    expect(dialog.queryByRole('button', { name: '保存并重启此程序' })).toBeNull()
  })
  it('expires mixed proofs independently while the next local list is pending', async () => {
    let ready!: () => void
    const checking = new Promise<void>(resolve => { ready = resolve })
    const service = Object.assign(new MockSetupService('normal', 0), {
      verifySources: vi.fn(async (items: { id: string; candidate: string }[]) => {
        await checking
        return items.map(item => ({ ...item, verificationKind: 'source' as const,
          verification: 'https://github.com/example/demo/releases/tag/v1.0.0',
          sourceProof: 'a'.repeat(64), remainingMs: item.id === 'example.fast' ? 100 : 500 }))
      }),
    })
    for (const name of ['fast', 'slow']) service.programs.push({ id: 'example.' + name, name, status: 'adapted',
      path: name + '.exe', arguments: '', candidate: (name === 'fast' ? 'b' : 'c').repeat(64) })
    mount(service, true)
    await waitFor(() => expect(service.verifySources).toHaveBeenCalledOnce())
    const fast = screen.getByText('fast').closest('li')!
    const slow = screen.getByText('slow').closest('li')!
    const blocked = vi.spyOn(service, 'listPrograms').mockReturnValue(new Promise<ProgramList>(() => {}))
    vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout', 'performance'] })
    try {
      await act(async () => { ready(); await checking })
      expect(fast).toHaveTextContent('发布来源匹配')
      expect(slow).toHaveTextContent('发布来源匹配')
      fireEvent.focus(window)
      expect(blocked).toHaveBeenCalledOnce()
      await act(async () => { await vi.advanceTimersByTimeAsync(101) })
      expect(fast).toHaveTextContent('已适配')
      expect(slow).toHaveTextContent('发布来源匹配')
      await act(async () => { await vi.advanceTimersByTimeAsync(400) })
      expect(slow).toHaveTextContent('已适配')
      expect(service.verifySources).toHaveBeenCalledOnce()
    } finally { vi.useRealTimers() }
  })
  it('requires explicit GitHub access for current official mirror status and never sends third-party keys', async () => {
    const service = new MockSetupService('normal', 0)
    const settings = vi.spyOn(service, 'verificationSettings').mockResolvedValue({ status: 'ok', programs: [], officialIndex: true })
    const { user } = mount(service, true)
    await user.click(await screen.findByRole('button', { name: '验证来源' }))
    await user.click(await screen.findByRole('button', { name: /可信名单/ }))
    await user.click(await screen.findByRole('menuitemradio', { name: '官方签名目录（镜像）' }))
    expect(screen.queryByLabelText(/维护者公钥/)).toBeNull()
    const save = screen.getByRole('button', { name: '保存验证设置' })
    expect(save).toBeDisabled()
    fireEvent.change(screen.getByLabelText(/镜像目录 HTTPS/), { target: { value: 'https://example.org/verified' } })
    await user.click(save)
    await waitFor(() => expect(settings).toHaveBeenCalledWith('save', expect.objectContaining({
      mode: 'mirror', catalog: '', key: '', later: false, url: 'https://example.org/verified',
    })))
    expect(screen.getByText(/镜像不能单独/)).toBeInTheDocument()
    await user.click(screen.getByRole('switch', { name: /核对最新状态/ }))
    await user.click(save)
    await waitFor(() => expect(settings).toHaveBeenCalledWith('save', expect.objectContaining({
      mode: 'mirror', later: true,
    })))
  })
  it('keeps catalogue trust separate from the mirror and requires key confirmation', async () => {
    const { user, service } = mount(undefined, true)
    const settings = vi.spyOn(service, 'verificationSettings')
    await user.click(await screen.findByRole('button', { name: '验证来源' }))
    await user.click(await screen.findByRole('button', { name: /可信名单/ }))
    await user.click(await screen.findByRole('menuitemradio', { name: '其他签名目录' }))
    fireEvent.change(screen.getByLabelText(/维护仓库/), { target: { value: 'Example/Directory' } })
    fireEvent.change(screen.getByLabelText(/维护者公钥/), { target: { value: '1'.repeat(128) } })
    await user.click(screen.getByRole('button', { name: /验证服务器/ }))
    await user.click(await screen.findByRole('menuitemradio', { name: '自定义 HTTPS' }))
    fireEvent.change(screen.getByLabelText(/公网 HTTPS/), { target: { value: 'https://example.com/index.json' } })
    const save = screen.getByRole('button', { name: '保存验证设置' })
    expect(save).toBeDisabled()
    const trust = screen.getByRole('switch', { name: /独立渠道/ })
    await user.click(trust)
    const later = screen.getByRole('switch', { name: /稍后尝试/ })
    expect(later).toHaveAttribute('aria-checked', 'false')
    await user.click(later)
    await user.click(save)
    await waitFor(() => expect(settings).toHaveBeenCalledWith('save', expect.objectContaining({
      mode: 'custom', catalog: 'Example/Directory', later: true, url: 'https://example.com/index.json',
    })))
    fireEvent.change(screen.getByLabelText(/维护者公钥/), { target: { value: '2'.repeat(128) } })
    expect(trust).toHaveAttribute('aria-checked', 'false')
    expect(save).toBeDisabled()
    await user.click(screen.getByRole('button', { name: '清除验证缓存' }))
    await screen.findByText(/保留撤销和版本记录/)
    await user.click(within(document.getElementById('verification-settings')!).getByRole('button', { name: '恢复默认' }))
    expect(screen.queryByLabelText(/维护者公钥/)).toBeNull()
  })
  it.each([false, true])('only schedules an authorized GitHub review, enabled=%s', async enabled => {
    const proof = { verification: 'https://github.com/example/demo/releases/tag/v1.0.0',
      verificationKind: 'directory', directory: 'Example/Directory', remainingMs: 50_000, sourceProof: 'f'.repeat(64) }
    let ready!: () => void
    const pending = new Promise<void>(resolve => { ready = resolve })
    const service = Object.assign(new MockSetupService('normal', 0), {
      verifySources: vi.fn(async ([item]) => { await pending; return [{ ...proof, ...item, review: enabled ? '1'.repeat(64) : undefined }] }),
      reviewSources: vi.fn().mockResolvedValue('conflict'),
    })
    service.programs.push({ name: 'External', id: 'example.demo', candidate: 'd'.repeat(64), status: 'adapted', path: 'demo.exe', arguments: '' })
    mount(service, true)
    await waitFor(() => expect(service.verifySources).toHaveBeenCalledOnce())
    const row = screen.getByText('External').closest('li')!
    vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout', 'performance'] })
    try {
      await act(async () => { ready(); await pending })
      expect(row).toHaveTextContent('第三方目录匹配')
      expect(row).not.toHaveTextContent('已验证')
      expect(service.reviewSources).not.toHaveBeenCalled()
      await act(async () => { await vi.advanceTimersByTimeAsync(4000) })
      expect(service.reviewSources).toHaveBeenCalledTimes(enabled ? 1 : 0)
      expect(row).toHaveTextContent(enabled ? '已适配' : '第三方目录匹配')
    } finally { vi.useRealTimers() }
  })
  it('applies a pending withdrawal after focus refreshes the same directory proof', async () => {
    let withdraw!: (status: 'conflict') => void
    const result = new Promise<'conflict'>(resolve => { withdraw = resolve })
    const service = Object.assign(new MockSetupService('normal', 0), {
      verifySources: vi.fn(async ([item]) => [{ ...item, verificationKind: 'directory', directory: 'Example/Directory',
        remainingMs: 50_000, sourceProof: 'e'.repeat(64), review: '4'.repeat(64), verification: 'https://github.com/example/demo/releases/tag/v1' }]),
      reviewSources: vi.fn(() => result),
    })
    service.programs.push({ name: 'External', id: 'example.demo', candidate: 'd'.repeat(64), status: 'adapted', path: 'demo.exe', arguments: '' })
    mount(service, true)
    const row = (await screen.findByText('External')).closest('li')!
    await waitFor(() => expect(service.reviewSources).toHaveBeenCalledOnce(), { timeout: 4000 })
    fireEvent.focus(window)
    await waitFor(() => expect(service.verifySources).toHaveBeenCalledTimes(2))
    expect(row).toHaveTextContent('第三方目录匹配')
    await act(async () => { withdraw('conflict'); await result })
    expect(row).toHaveTextContent('已适配')
    expect(service.reviewSources).toHaveBeenCalledOnce()
  })
  it('requests new proof on explicit refresh even within the reuse period', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), {
      verifySources: vi.fn().mockResolvedValue([]),
    })
    await service.configureChatRoute({ remove: false, port: 1080, rtc: false, quic: false })
    const item = service.programs.find(p => p.name === 'ChatRoute')!
    delete item.verification
    item.candidate = 'b'.repeat(64)
    const { user } = mount(service, true)
    await waitFor(() => expect(service.verifySources).toHaveBeenCalledTimes(1))
    await user.click(screen.getByRole('button', { name: '刷新附加程序列表' }))
    await waitFor(() => expect(service.verifySources).toHaveBeenLastCalledWith(
      [{ id: item.id, candidate: item.candidate }], true))
  })
  it.each(['source', 'project'] as const)('shows the %s basis and withdraws it on refresh', async verificationKind => {
    const proof = { sourceProof: 'a'.repeat(64), verification: 'https://github.com/example/demo/releases/tag/v1.0.0', verificationKind, signedIndex: true, remainingMs: 60_000 }
    const service = Object.assign(new MockSetupService('normal', 0), {
      openProgramLink: vi.fn(), verifySources: vi.fn().mockImplementationOnce(async ([candidate]) => [{ ...candidate, ...proof }]).mockRejectedValue(new Error('offline')),
    })
    await service.configureChatRoute({ remove: false, port: 1080, rtc: false, quic: false })
    const program = service.programs.find(p => p.name === 'ChatRoute')!
    delete program.verification
    program.candidate = 'b'.repeat(64)
    const { user } = mount(service, true)
    const row = (await screen.findByText('ChatRoute')).closest('li')!
    const label = verificationKind === 'source' ? '发布来源匹配' : '已验证'
    await within(row).findByText(label)
    expect(row).not.toHaveTextContent(verificationKind === 'source' ? '已验证' : '发布来源匹配')
    expect(service.verifySources).toHaveBeenCalledWith([{ id: program.id, candidate: program.candidate }], false)
    await user.click(within(row).getByRole('button'))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    expect(dialog.getByText(/已核对官方目录签名/)).toBeVisible()
    expect(dialog.getByText(verificationKind === 'source' ? /仅核对发布来源/ : /可信项目/)).toBeVisible()
    await user.click(dialog.getByRole('button', { name: '查看发布' }))
    expect(service.openProgramLink).toHaveBeenCalledWith(program.id, 'verification', proof.verification, true,
      { candidate: program.candidate, sourceProof: proof.sourceProof })
    fireEvent.focus(window)
    await waitFor(() => expect(service.verifySources).toHaveBeenCalledTimes(2))
    expect(dialog.queryByText(label)).toBeNull()
    expect(row).toHaveTextContent('已适配')
  })
  it('keeps verification separate from enabled state and drops stale proof on a failed refresh', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), { openProgramLink: vi.fn() })
    await service.configureChatRoute({ remove: false, port: 1080, rtc: false, quic: false })
    const program = service.programs.find(p => p.name === 'ChatRoute')!
    program.status = 'adapted-disabled'
    const { user } = mount(service, true)
    const row = (await screen.findByText('ChatRoute')).closest('li')!
    expect(row).toHaveTextContent('已验证')
    expect(row).toHaveTextContent('已停用')
    await user.click(within(row).getByRole('button'))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    expect(dialog.getByText('已验证')).toBeVisible()
    expect(service.openProgramLink).not.toHaveBeenCalled()
    fireEvent.focus(window)
    await waitFor(() => expect(service.calls.list).toBe(2))
    await waitFor(() => expect(row.closest('.program-results')).toHaveAttribute('aria-busy', 'false'))
    expect(dialog.getByText('已验证')).toBeVisible()
    await user.click(dialog.getByRole('button', { name: '验证记录' }))
    expect(service.openProgramLink).toHaveBeenCalledWith(program.id, 'verification', program.verification, true)
    service.openProgramLink.mockRejectedValueOnce({ nativeError: 1237 })
    await user.click(dialog.getByRole('button', { name: '项目地址' }))
    expect(service.openProgramLink).toHaveBeenLastCalledWith(program.id, 'projectUrl', program.display?.projectUrl, true)
    await dialog.findByText('程序信息已变更。请核对列表后重试。')
    expect(dialog.queryByText('已验证')).toBeNull()
    expect(dialog.queryByRole('button', { name: '验证记录' })).toBeNull()
    await user.keyboard('{Escape}')
    vi.spyOn(service, 'listPrograms').mockRejectedValueOnce({ nativeError: 5 })
    await user.click(screen.getByRole('button', { name: '刷新附加程序列表' }))
    await screen.findByText('未能刷新程序列表')
    expect(row).not.toHaveTextContent('已验证')
  })
  it.each(['changed', 'missing', 'failed'] as const)('withdraws verification in an open dialog after a %s refresh', async scenario => {
    const service = new MockSetupService('normal', 0)
    await service.configureChatRoute({ remove: false, port: 1080, rtc: false, quic: false })
    const program = service.programs.find(p => p.name === 'ChatRoute')!
    const { user } = mount(service, true)
    const row = (await screen.findByText('ChatRoute')).closest('li')!
    await user.click(within(row).getByRole('button'))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    expect(dialog.getByText('已验证')).toBeVisible()
    if (scenario === 'failed') vi.spyOn(service, 'listPrograms').mockRejectedValueOnce({ nativeError: 5 })
    else if (scenario === 'missing') service.programs = []
    else delete program.verification
    fireEvent.focus(window)
    await dialog.findByText('程序信息已变更。请核对列表后重试。')
    expect(dialog.queryByText('已验证')).toBeNull()
    expect(dialog.queryByRole('button', { name: '验证记录' })).toBeNull()
    expect(dialog.queryByRole('button', { name: '项目地址' })).toBeNull()
  })
  it('uses localized program labels and only opens the selected link on request', async () => {
    const source = new MockSetupService('programs', 0)
    const openProgramLink = vi.fn().mockResolvedValueOnce(undefined).mockRejectedValueOnce({ nativeError: 1237 })
    const service = Object.assign(source, { openProgramLink })
    const display = { version: '1.2.0', displayName: 'Default label', developer: 'Example Studio',
      projectUrl: 'https://example.org/tool', issuesUrl: 'https://example.org/issues',
      translations: { 'zh-CN': { displayName: '辅助工具', description: '整理任务' } } }
    source.programs = [{ name: 'Tool', status: 'adapted', id: 'org.example.tool', path: 'tool.exe', arguments: '', display }]
    const { user } = mount(service, true)
    await user.click(await screen.findByRole('button', { name: /辅助工具/ }))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    for (const value of ['辅助工具', '整理任务', 'Example Studio', '1.2.0', 'org.example.tool', display.issuesUrl]) {
      expect(dialog.getByText(value)).toBeInTheDocument()
    }
    expect(openProgramLink).not.toHaveBeenCalled()
    await user.click(dialog.getByRole('button', { name: '项目地址' }))
    expect(openProgramLink).toHaveBeenCalledWith('org.example.tool', 'projectUrl', display.projectUrl, false)
    await user.click(dialog.getByRole('button', { name: '反馈问题' }))
    expect(openProgramLink).toHaveBeenLastCalledWith('org.example.tool', 'issuesUrl', display.issuesUrl, false)
    expect(await dialog.findByText(/无法打开链接/)).toBeInTheDocument()
    expect(service.calls.save).toBe(0)
  })
  it('keeps translated list order and open details in sync across focus and proof updates', async () => {
    Object.defineProperty(navigator, 'language', { configurable: true, value: 'en-US' })
    const source = new MockSetupService('normal', 0)
    const item = { id: 'org.example.tool', name: 'A', status: 'adapted' as const, path: 'tool.exe', arguments: '',
      candidate: 'b'.repeat(64), display: { version: '1.0.0', displayName: 'Default', description: 'Original',
        translations: { 'zh-CN': { displayName: 'Z 工具', description: '整理任务' } } } }
    source.programs = [item, { id: 'org.example.other', name: 'B', status: 'adapted', path: 'other.exe', arguments: '' }]
    let finish!: () => void
    const pending = new Promise<void>(resolve => { finish = resolve })
    const service = Object.assign(source, { verifySources: vi.fn(async (items: { id: string; candidate: string }[]) => {
      await pending
      return items.map(entry => ({ ...entry, sourceProof: 'c'.repeat(64), verificationKind: 'source' as const,
        verification: 'https://github.com/example/tool/releases/tag/v1.0.0', remainingMs: 60_000 }))
    }) })
    const { user } = mount(service, true)
    await screen.findByText('Default')
    await user.click(screen.getByRole('button', { name: 'Language' }))
    await user.click(await screen.findByRole('menuitemradio', { name: '简体中文' }))
    const row = (await screen.findByText('Z 工具')).closest('li')!
    expect(service.verifySources).toHaveBeenCalledOnce()
    expect(service.calls.list).toBe(1)
    expect(row.previousElementSibling).toHaveTextContent('B')
    await user.click(within(row).getByRole('button'))
    const dialog = within(await screen.findByRole('dialog', { name: '程序详情' }))
    expect(dialog.getByText('整理任务')).toBeVisible()
    await act(async () => { finish(); await pending })
    await dialog.findByText('发布来源匹配')
    expect(dialog.getByText('Z 工具')).toBeVisible()
    expect(dialog.getByText('整理任务')).toBeVisible()
    const measure = vi.spyOn(row, 'getBoundingClientRect')
    fireEvent.focus(window)
    await waitFor(() => expect(service.verifySources).toHaveBeenCalledTimes(2))
    expect(measure).not.toHaveBeenCalled()
    expect(dialog.getByText('整理任务')).toBeVisible()
    item.display.translations['zh-CN'] = { displayName: 'A 工具', description: '更新说明' }
    fireEvent.focus(window)
    await dialog.findByText('更新说明')
    expect(dialog.getByText('A 工具')).toBeVisible()
    expect(row.nextElementSibling).toHaveTextContent('B')
    expect(measure).toHaveBeenCalled()
    expect(service.verifySources).toHaveBeenLastCalledWith([{ id: item.id, candidate: item.candidate }], false)
  })
  it('opens the full program path and arguments from the keyboard and returns to the same row', async () => {
    const { user, service } = mount(new MockSetupService('programs', 0), true)
    const row = await screen.findByRole('button', { name: /Meeting Notes and Transcription Archive/ })
    row.focus()
    await user.keyboard('{Enter}')
    const detail = await screen.findByRole('dialog', { name: '程序详情' })
    expect(detail).toHaveTextContent('Meeting Notes and Transcription Archive')
    expect(detail).toHaveTextContent('已适配')
    expect(detail).toHaveTextContent('已停用')
    expect(within(detail).getByText('--folder "会议记录" --mode archive')).toBeInTheDocument()
    expect(within(detail).getByText(/archive\.exe$/)).toBeInTheDocument()
    await user.keyboard('{Escape}')
    await waitFor(() => expect(row).toHaveFocus())
    expect(service.calls.save).toBe(0)
  })
  it('opens the startup folder once per request while the form stays editable', async () => {
    const service = new MockSetupService('normal', 0)
    let finish!: () => void
    const open = vi.spyOn(service, 'openLocation').mockImplementationOnce(() => new Promise<void>(resolve => { finish = resolve }))
    const { user } = mount(service, true)
    const folder = await screen.findByRole('button', { name: '打开启动目录' })
    await user.click(folder)
    expect(open).toHaveBeenCalledWith('startup')
    expect(folder).toHaveFocus()
    expect(screen.getByRole('button', { name: '保存更改' })).toBeEnabled()
    expect(screen.getByRole('switch', { name: '登录时启动' })).toBeEnabled()
    await user.click(folder)
    expect(open).toHaveBeenCalledTimes(1)
    const port = screen.getByRole('textbox', { name: '端口' })
    await user.clear(port)
    await user.type(port, '8088')
    await act(async () => finish())
    expect(port).toHaveFocus()
    expect(port).toHaveValue('8088')
    await user.click(folder)
    expect(open).toHaveBeenCalledTimes(2)
  })
  it('suppresses the browser menu on the page and in portals while keeping keyboard copy and paste', async () => {
    const { user } = mount(new MockSetupService('programs', 0), true)
    const port = await screen.findByRole('textbox', { name: '端口' })
    expect(fireEvent.contextMenu(document.body)).toBe(false)
    expect(fireEvent.contextMenu(port)).toBe(false)
    await user.click(port)
    await user.keyboard('{Control>}a{/Control}')
    await user.copy()
    await user.clear(port)
    await user.paste()
    expect(port).toHaveValue('7890')
    await user.click(screen.getByRole('button', { name: /Meeting Notes and Transcription Archive/ }))
    const dialog = await screen.findByRole('dialog', { name: '程序详情' })
    expect(fireEvent.contextMenu(within(dialog).getByText(/archive\.exe$/))).toBe(false)
    cleanup()
    expect(fireEvent.contextMenu(document.body)).toBe(true)
  })
  it('keeps a program and its badge usable if its image cannot be decoded', async () => {
    const { user } = mount(new MockSetupService('programs', 0), true)
    const row = await screen.findByRole('button', { name: /Audio Monitor/ })
    const image = row.querySelector('.program-icon img')!
    expect(image).toBeInTheDocument()
    fireEvent.error(image)
    expect(row.querySelector('.program-icon svg')).toBeInTheDocument()
    expect(within(row).getByText('已适配')).toBeVisible()
    await user.click(row)
    expect(await screen.findByRole('dialog', { name: '程序详情' })).toBeVisible()
  })
  it.each(['programs-error', 'programs-partial'] as const)('can recover the sample list in %s', async scenario => {
    const { service, user } = mount(new MockSetupService(scenario, 0), true)
    await screen.findByText(scenario === 'programs-error' ? '未能刷新程序列表' : '部分程序未能列出')
    await user.click(screen.getByRole('button', { name: '刷新附加程序列表' }))
    await screen.findByText('Audio Monitor')
    expect(screen.getAllByRole('listitem')).toHaveLength(7)
    expect(service.calls.list).toBe(2)
    expect(service.calls.save).toBe(0)
  })
  it('describes port errors in the preview without inserting a row into the proxy card', async () => {
    const { service } = mount(); await loaded()
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '99999' } })
    expect(screen.getByRole('textbox', { name: '端口' })).toHaveAttribute('aria-invalid', 'true')
    expect(screen.getByRole('textbox', { name: '端口' })).toHaveAccessibleDescription('端口范围为 1–65535')
    expect(within(screen.getByRole('region', {name:'代理'})).queryByText('端口范围为 1–65535')).not.toBeInTheDocument()
    expect(screen.getByRole('region', {name:'启动参数预览'})).toHaveTextContent('端口范围为 1–65535')
    expect(screen.getByRole('button', { name: '保存更改' })).toBeDisabled()
    expect(service.calls.save).toBe(0)
  })
  it('names the invalid field when validation supplies no additional details', async () => {
    const { user } = mount(); await loaded()
    fireEvent.change(screen.getByRole('textbox', { name: '地址' }), { target: { value: 'bad/host' } })
    const review = screen.getByRole('button', { name: '查看输入问题' })
    expect(review).toHaveAccessibleDescription('请输入有效的主机名或 IP 地址')
    await user.click(review)
    expect(screen.getByRole('region', { name: '启动参数预览' }).querySelector('pre')).toHaveFocus()
  })
  it('switches protocols from the keyboard without losing the port or detecting again', async () => {
    const { user, service } = mount(); await loaded()
    await user.click(screen.getByRole('radio', {name:'HTTP'}))
    await user.keyboard('{ArrowRight}')
    expect(screen.getByRole('radio', {name:'HTTPS'})).toHaveAttribute('aria-checked','true')
    await user.keyboard('{ArrowRight}')
    expect(screen.getByRole('radio', {name:'SOCKS5'})).toHaveAttribute('aria-checked','true')
    expect(screen.getByRole('textbox', {name:'端口'})).toHaveValue('7890')
    expect(screen.getByRole('region', {name:'启动参数预览'})).toHaveTextContent('socks5://127.0.0.1:7890')
    expect(service.calls.detect).toBe(0)
  })
})

describe('notice reading time', () => {
  it('pauses for hover and gives the full duration after each leave and replacement', async () => {
    vi.useFakeTimers()
    try {
      const manager = createNoticeManager(), onClose = vi.fn()
      render(<NoticeToasts manager={manager} t={translator('zh-CN')} onOpen={vi.fn()} />)
      act(() => manager.add({ id: 'activity', onClose, data: { message: 'ui.detect.port', values: { port: '7897' } } }))
      await act(async () => vi.advanceTimersByTimeAsync(2500))
      const viewport = screen.getByRole('region', { name: '临时提示' })
      fireEvent.mouseEnter(viewport)
      await act(async () => vi.advanceTimersByTimeAsync(10000))
      expect(onClose).not.toHaveBeenCalled()
      fireEvent.mouseLeave(viewport)
      await act(async () => vi.advanceTimersByTimeAsync(2500))
      expect(onClose).not.toHaveBeenCalled()
      fireEvent.mouseEnter(viewport)
      act(() => manager.add({ id: 'activity', onClose, timeout: 5000, data: { message: 'ui.detect.failed' } }))
      await act(async () => vi.advanceTimersByTimeAsync(10000))
      expect(onClose).not.toHaveBeenCalled()
      fireEvent.mouseLeave(viewport)
      await act(async () => vi.advanceTimersByTimeAsync(4500))
      expect(onClose).not.toHaveBeenCalled()
      await act(async () => vi.advanceTimersByTimeAsync(501))
      expect(onClose).toHaveBeenCalledOnce()
    } finally { cleanup(); vi.useRealTimers() }
  })
})

describe('native settings behavior', () => {
  it.each(['connect', 'ready'] as const)('keeps the startup error closable if %s fails', async step => {
    const service = new MockSetupService('normal', 0)
    const host = { connect: vi.fn(async () => () => {}), ready: vi.fn(async () => {}),
      close: vi.fn(async () => {}), setTheme: vi.fn(async () => {}) }
    host[step].mockRejectedValueOnce(new Error('Handshake failed'))
    render(<SetupPage service={service} host={host} />)
    expect(await screen.findByRole('alert')).toHaveTextContent(translator('zh-CN')('setup.error.webviewstart'))
    expect(service.calls.load).toBe(0)
    expect(screen.queryByRole('button', { name: '保存更改' })).toBeNull()
    fireEvent.click(screen.getByRole('button', { name: '关闭' }))
    await waitFor(() => expect(host.close).toHaveBeenCalledOnce())
  })
  it('releases a late close listener after the window connection is replaced', async () => {
    const service = new MockSetupService('normal', 0)
    let finishConnect!: (remove: () => void) => void
    let staleClose!: () => void
    const first: WindowHost = {
      connect: callback => { staleClose = callback; return new Promise(resolve => { finishConnect = resolve }) },
      ready: vi.fn(async () => {}), close: vi.fn(async () => {}), setTheme: vi.fn(async () => {}),
    }
    const removeFirst = vi.fn(), removeSecond = vi.fn()
    const second = { ...first, connect: vi.fn(async () => removeSecond), ready: vi.fn(async () => {}) }
    const view = render(<SetupPage service={service} host={first} />)
    view.rerender(<SetupPage service={service} host={second} />)
    await waitFor(() => expect(second.ready).toHaveBeenCalledOnce())
    await act(async () => { staleClose(); finishConnect(removeFirst) })
    expect(first.close).not.toHaveBeenCalled()
    expect(first.ready).not.toHaveBeenCalled()
    expect(removeFirst).toHaveBeenCalledOnce()
    view.unmount()
    expect(removeSecond).toHaveBeenCalledOnce()
  })
  it('leaves the new connection open if the old window was still draining commands', async () => {
    let drained!: () => void
    const service = Object.assign(new MockSetupService('normal', 0), {
      settled: vi.fn().mockImplementationOnce(() => new Promise<void>(resolve => { drained = resolve })),
    })
    const first: WindowHost = { connect: async () => () => {}, ready: async () => {}, close: vi.fn(async () => {}), setTheme: async () => {} }
    const second = { ...first, close: vi.fn(async () => {}) }
    const view = render(<SetupPage service={service} host={first} />)
    await loaded()
    fireEvent.click(screen.getByRole('button', { name: '关闭' }))
    view.rerender(<SetupPage service={service} host={second} />)
    await act(async () => drained())
    // Reconnection keeps the old input mounted while the new snapshot loads.
    await waitFor(() => expect(screen.getByRole('textbox', { name: '端口' })).toBeEnabled())
    expect(service.calls.load).toBe(2)
    expect(first.close).not.toHaveBeenCalled()
    expect(second.close).not.toHaveBeenCalled()
    fireEvent.click(screen.getByRole('button', { name: '关闭' }))
    await waitFor(() => expect(second.close).toHaveBeenCalledOnce())
  })
  it('keeps a plain-text native validation failure in the preview', async () => {
    const service = Object.assign(new MockSetupService('normal', 0), { native: true, validate: vi.fn().mockRejectedValue('原生校验暂时不可用') })
    mount(service)
    const preview = await screen.findByRole('region', { name: '启动参数预览' })
    await waitFor(() => expect(preview).toHaveTextContent('原生校验暂时不可用'))
    expect(screen.getByRole('button', { name: '保存更改' })).toBeDisabled()
  })
  it('waits for current native validation and ignores an obsolete validation response', async () => {
    const base = new MockSetupService('normal', 0)
    const pending: Array<{ options: SetupOptions; resolve: (value: Validation) => void }> = []
    const service = Object.assign(base, { native: true, validate: vi.fn((options: SetupOptions) => new Promise<Validation>(resolve => pending.push({ options, resolve }))) })
    const { user } = mount(service); await loaded()
    await waitFor(() => expect(pending).toHaveLength(1))
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '24680' } })
    await waitFor(() => expect(pending).toHaveLength(2))
    await act(async () => pending[0]!.resolve({ valid: true, arguments: 'obsolete', errors: {} }))
    const preview = screen.getByRole('region', { name: '启动参数预览' })
    expect(preview).toHaveAttribute('aria-busy', 'true')
    await waitFor(() => expect(preview.querySelector('.skeleton-argument')).toBeInTheDocument())
    expect(preview).not.toHaveTextContent('obsolete')
    expect(screen.getByRole('status')).not.toHaveTextContent('请检查输入内容')
    expect(screen.getByRole('button', { name: '保存更改' })).toBeDisabled()
    await act(async () => pending[1]!.resolve({ valid: true, arguments: 'current-native-arguments', errors: {} }))
    expect(preview).toHaveTextContent('current-native-arguments')
    expect(screen.getByRole('button', { name: '保存更改' })).toBeEnabled()
    fireEvent.change(screen.getByRole('textbox', { name: '地址' }), { target: { value: 'bad/host' } })
    await waitFor(() => expect(preview).toHaveTextContent('正在校验…'))
    expect(preview).toHaveTextContent('current-native-arguments')
    expect(preview.querySelector('.skeleton-argument')).toBeNull()
    expect(screen.getByRole('button', { name: '保存更改' })).toBeDisabled()
    await waitFor(() => expect(pending).toHaveLength(3))
    await act(async () => pending[2]!.resolve({ valid: false, arguments: '', errors: {}, nativeError: 87, detail: 'invalid host' }))
    expect(preview).toHaveAttribute('aria-busy', 'false')
    expect(preview).toHaveTextContent('invalid host')
    expect(preview).not.toHaveTextContent('current-native-arguments')
    const review = screen.getByRole('button', { name: '查看输入问题' })
    expect(review).toHaveAccessibleDescription('invalid host')
    await user.click(review)
    expect(preview.querySelector('pre')).toHaveFocus()
    const details = within(preview).getByRole('button', { name: '查看详情' })
    await user.click(details)
    const dialog = await screen.findByRole('dialog')
    expect(dialog.querySelector('code')).toHaveTextContent('87')
    await user.keyboard('{Escape}')
    await waitFor(() => expect(details).toHaveFocus())
    expect(within(screen.getByRole('status')).queryByRole('button', { name: '查看详情' })).toBeNull()
    fireEvent.change(screen.getByRole('textbox', { name: '地址' }), { target: { value: 'localhost' } })
    expect(within(preview).queryByRole('button', { name: '查看详情' })).toBeNull()
    expect(details.parentElement).toHaveAttribute('inert')
    await waitFor(() => expect(pending).toHaveLength(4))
    await act(async () => pending[3]!.resolve({ valid: true, arguments: 'corrected', errors: {} }))
    expect(preview).toHaveTextContent('corrected')
    expect(screen.queryByText('原型预览')).not.toBeInTheDocument()
  })
  it('reuses a valid preview across a cancelled picker and language changes, but refreshes localized errors', async () => {
    let finishPicker!: (path: string | null) => void
    const validate = vi.fn(async (options: SetupOptions) => options.host === 'bad/host'
      ? { valid: false, arguments: '', errors: {}, detail: 'invalid-' + document.documentElement.lang }
      : { valid: true, arguments: '--validated', errors: {} })
    const service = Object.assign(new MockSetupService('normal', 0), {
      native: true, validate,
      chooseDirectory: () => new Promise<string | null>(resolve => { finishPicker = resolve }),
      setPreferences: async (dark: boolean, language: string) => ({ preferences: { dark, language, resolvedLanguage: language }, warnings: [] }),
    })
    const { user } = mount(service)
    await screen.findByText('--validated')
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    await user.click(screen.getByRole('button', { name: '浏览…' }))
    await act(async () => finishPicker(null))
    const directory = screen.getByRole<HTMLInputElement>('textbox', { name: translator('zh-CN')('setup.label.directory') })
    await user.click(screen.getByRole('button', { name: '浏览…' }))
    await act(async () => finishPicker(directory.value))
    await user.click(screen.getByRole('button', { name: '语言' }))
    await user.click(await screen.findByRole('menuitemradio', { name: 'English' }))
    const port = await screen.findByRole('textbox', { name: 'Port' })
    await act(async () => { await new Promise(resolve => setTimeout(resolve, 240)) })
    expect(validate).toHaveBeenCalledOnce()
    expect(port).toHaveValue('7890')
    fireEvent.change(screen.getByRole('textbox', { name: translator('en-US')('setup.label.host') }), { target: { value: 'bad/host' } })
    await screen.findByText('invalid-en-US')
    await user.click(screen.getByRole('button', { name: translator('en-US')('ui.language') }))
    await user.click(await screen.findByRole('menuitemradio', { name: '日本語' }))
    await screen.findByText('invalid-ja-JP')
    expect(validate).toHaveBeenCalledTimes(3)
  })
  it('keeps user inputs when native preferences and a canceled folder picker finish', async () => {
    const base = new MockSetupService('normal', 0)
    const service = Object.assign(base, { native: true,
      chooseDirectory: vi.fn(async () => null),
      setPreferences: vi.fn(async (dark: boolean, language: string) => ({ preferences: {dark, language, resolvedLanguage: language}, warnings: [] })) })
    const { user } = mount(service); await loaded()
    fireEvent.change(screen.getByRole('textbox', { name: '端口' }), { target: { value: '24680' } })
    await user.click(screen.getByRole('button', { name: '高级设置' }))
    await user.click(screen.getByRole('button', { name: '浏览…' }))
    expect(service.chooseDirectory).toHaveBeenCalledTimes(1)
    expect(screen.getByRole('textbox', { name: '端口' })).toHaveValue('24680')
    await user.click(screen.getByRole('button', { name: '语言' }))
    await user.click(await screen.findByRole('menuitemradio', { name: 'English' }))
    await waitFor(() => expect(service.setPreferences).toHaveBeenCalledWith(true, 'en-US'))
    expect(screen.getByRole('textbox', { name: 'Port' })).toHaveValue('24680')
  })
})
