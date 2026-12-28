import { useLayoutEffect, useRef, useState, type RefObject } from 'react'
import { Button, Modal, Toggle } from '../../components/controls'
import type { MessageKey, translator } from '../../i18n'
import { version } from '../../../package.json'
import type { FeedbackOperation, FeedbackState, SetupService } from './contract'
import { errorPresentation, type ErrorInfo } from './errors'

const form = 'https://github.com/EthenGod/ChatGPT-Proxy-Launcher/issues/new?template=bug.yml'
type Current = {
  deployed?: string
  errors: Record<'load' | 'save' | 'operation' | 'validation' | 'details', ErrorInfo | null | undefined>
}

// Build a new report. Error messages, options and paths are private even if the user opened their details.
function currentSummary({ deployed, errors }: Current) {
  const lines = ['ChatGPT Launcher ' + version + ' | Windows x64\nsetup | diagnostics/1']
  if (deployed && /^\d{1,5}\.\d{1,5}\.\d{1,5}(?:\.\d{1,5}|-(?:alpha|beta|rc)\.\d{1,5})?$/.test(deployed)) lines.push('installed=' + deployed)
  for (const [stage, issue] of Object.entries(errors)) {
    const code = issue && errorPresentation(issue).code
    if (code) lines.push(stage + ' error=' + code)
  }
  return lines.join('\n')
}

export function FeedbackDialog({ open, onClose, focusReturn, service, t, ...current }: Current & {
  open: boolean; onClose: () => void; focusReturn: RefObject<HTMLElement | null>
  service: SetupService; t: ReturnType<typeof translator>
}) {
  const [summary, setSummary] = useState('')
  const [recording, setRecording] = useState<boolean | 'loading'>()
  const [history, setHistory] = useState('')
  const [message, setMessage] = useState<MessageKey>()
  const [pending, setPending] = useState(false)
  const sequence = useRef(0)
  const cancel = useRef<HTMLButtonElement>(null)
  const previewBox = useRef<HTMLPreElement>(null)
  useLayoutEffect(() => {
    if (!open) return
    // Freeze the preview until dismissal. Background validation must not change what gets copied.
    setSummary(currentSummary(current))
    setRecording('loading')
    void read('status')
    // Cancel pending reads now. Keep the approved preview intact until the portal exits.
    return () => { sequence.current++ }
  }, [open, service])

  async function read(operation: FeedbackOperation) {
    if (!open) return
    const token = ++sequence.current
    setHistory(''); setMessage(undefined); setPending(true)
    try {
      const data: FeedbackState = await service.feedback(operation)
      if (token !== sequence.current) return
      if (data.status === 'unknown') { setRecording(undefined); setMessage('feedback.unknown'); return }
      setRecording(data.recording)
      if ((operation === 'enable' && !data.recording) || (operation === 'disable' && data.recording)) {
        setMessage('feedback.savefailed')
      }
      if (operation !== 'history') return
      if (data.recording && (data.status === 'ok' || data.status === 'partial')) setHistory(data.history)
      if (data.status !== 'ok') setMessage(`feedback.${data.status}`)
    } catch {
      if (token !== sequence.current) return
      if (operation === 'status') { setRecording(undefined); setMessage('feedback.unknown') }
      else setMessage(operation === 'history' ? 'feedback.unavailable' : 'feedback.savefailed')
    } finally {
      if (token === sequence.current) setPending(false)
    }
  }
  const preview = history ? summary + '\n\n' + t('feedback.logs') + '\n' + history : summary
  async function send(action: 'open' | 'report' | { selection: string }) {
    const copy = action !== 'open'
    if (!open || pending || (copy && !summary)) return
    if (!service.native) { setMessage('feedback.sample'); return }
    const token = ++sequence.current
    setPending(true); setMessage(undefined)
    try {
      if (copy) {
        // Another window or --log-off may have revoked recording since preview.
        // Only recheck the preference. Never replace the approved text with newer entries.
        if (history) {
          const current = await service.feedback('status').catch(() => undefined)
          if (token !== sequence.current) return
          if (!current?.recording || current.status === 'unknown' || current.status === 'off') {
            const off = current?.status === 'off'
            setHistory(''); setRecording(off ? false : undefined)
            setMessage(off ? 'feedback.changed' : 'feedback.unknown')
            return
          }
        }
        try { await navigator.clipboard.writeText(typeof action === 'object' ? action.selection : preview) }
        catch { if (token === sequence.current) setMessage('feedback.copyfailed'); return }
        if (typeof action === 'object') return
      }
      if (token !== sequence.current) return
      await service.openLocation('report')
      if (token === sequence.current) {
        if (copy) setMessage('feedback.copied')
        else onClose()
      }
    } catch {
      if (token === sequence.current) setMessage('feedback.openfailed')
    } finally {
      if (token === sequence.current) setPending(false)
    }
  }
  // Keyboard and context-menu copy can target the document instead of the
  // preview. Guard only selections touching attached history, including exit.
  useLayoutEffect(() => {
    if (!history) return
    function copySelection(event: ClipboardEvent) {
      const box = previewBox.current
      const selection = window.getSelection()
      if (!box || !selection?.rangeCount || selection.isCollapsed || !selection.getRangeAt(0).intersectsNode(box)) return
      event.preventDefault()
      if (!box.contains(selection.anchorNode) || !box.contains(selection.focusNode)) return
      const text = selection.toString()
      if (text && preview.includes(text)) void send({ selection: text })
    }
    document.addEventListener('copy', copySelection)
    return () => document.removeEventListener('copy', copySelection)
  }, [history, open, pending, preview, service])
  return <Modal open={open} title={t('feedback.title')} description={t('feedback.intro')} focusReturn={focusReturn}
    initialFocus={cancel} onClose={onClose} onClosed={() => { setSummary(''); setHistory(''); setMessage(undefined) }} actions={<>
      <Button ref={cancel} className="button secondary-button" onClick={onClose}>{t('common.close')}</Button>
      <Button className="button secondary-button" disabled={pending} onClick={() => void send('open')}>{t('feedback.open')}</Button>
      <Button className="button primary-button" disabled={pending || !summary} onClick={() => void send('report')}>{t('feedback.copy')}</Button>
    </>}>
    <div className="feedback-options" aria-busy={recording === 'loading'}>
      {recording === undefined
        ? <div className="setting-row"><span>{t('feedback.record')}</span><Button className="control-button" disabled={pending}
          onClick={() => void read('status')}>{t('ui.retry')}</Button></div>
        : <Toggle label={t('feedback.record')} checked={recording === true} disabled={pending} onChange={value => void read(value ? 'enable' : 'disable')} />}
      {recording && <Toggle label={t('feedback.include')} checked={!!history} disabled={pending} onChange={value => {
        if (!open) return
        if (value) void read('history')
        else { setHistory(''); setMessage(undefined) }
      }} />}
    </div>
    <pre ref={previewBox} className="feedback-preview" aria-label={t('feedback.preview')} tabIndex={0}>{preview}</pre>
    {message && <p className="feedback-status" role="status">{t(message)}{message === 'feedback.openfailed' && <><br />{form}</>}</p>}
  </Modal>
}
