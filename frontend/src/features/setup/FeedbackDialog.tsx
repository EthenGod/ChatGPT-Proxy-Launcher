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
  const [recording, setRecording] = useState(false)
  const [history, setHistory] = useState('')
  const [message, setMessage] = useState<MessageKey>()
  const [pending, setPending] = useState(false)
  const sequence = useRef(0)
  const cancel = useRef<HTMLButtonElement>(null)
  useLayoutEffect(() => {
    if (!open) { setHistory(''); setSummary(''); return }
    // Freeze the preview until dismissal. Background validation must not change what gets copied.
    setSummary(currentSummary(current))
    setHistory(''); setMessage(undefined); setRecording(false)
    void read('status')
    return () => { sequence.current++ }
  }, [open, service])

  async function read(operation: FeedbackOperation) {
    const token = ++sequence.current
    setHistory(''); setMessage(undefined); setPending(true)
    try {
      const data: FeedbackState = await service.feedback(operation)
      if (token !== sequence.current) return
      setRecording(data.recording)
      if (operation !== 'history') return
      if (data.recording && (data.status === 'ok' || data.status === 'partial')) setHistory(data.history)
      if (data.status !== 'ok') setMessage(`feedback.${data.status}`)
    } catch {
      if (token === sequence.current) setMessage(operation === 'enable' || operation === 'disable' ? 'feedback.savefailed' : 'feedback.unavailable')
    } finally {
      if (token === sequence.current) setPending(false)
    }
  }
  const preview = history ? summary + '\n\n' + t('feedback.logs') + '\n' + history : summary
  async function send(copy: boolean) {
    if (!open || pending || (copy && !summary)) return
    if (!service.native) { setMessage('feedback.sample'); return }
    const token = ++sequence.current
    setPending(true); setMessage(undefined)
    try {
      if (copy) {
        try { await navigator.clipboard.writeText(preview) }
        catch { if (token === sequence.current) setMessage('feedback.copyfailed'); return }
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
  return <Modal open={open} title={t('feedback.title')} description={t('feedback.intro')} focusReturn={focusReturn}
    initialFocus={cancel} onClose={onClose} actions={<>
      <Button ref={cancel} className="button secondary-button" onClick={onClose}>{t('common.close')}</Button>
      <Button className="button secondary-button" disabled={pending} onClick={() => void send(false)}>{t('feedback.open')}</Button>
      <Button className="button primary-button" disabled={pending || !summary} onClick={() => void send(true)}>{t('feedback.copy')}</Button>
    </>}>
    <div className="feedback-options">
      <Toggle label={t('feedback.record')} checked={recording} disabled={pending} onChange={value => void read(value ? 'enable' : 'disable')} />
      {recording && <Toggle label={t('feedback.include')} checked={!!history} disabled={pending} onChange={value => {
        if (value) void read('history')
        else { setHistory(''); setMessage(undefined) }
      }} />}
    </div>
    <pre className="feedback-preview" aria-label={t('feedback.preview')} tabIndex={0}>{preview}</pre>
    {message && <p className="feedback-status" role="status">{t(message)}{message === 'feedback.openfailed' && <><br />{form}</>}</p>}
  </Modal>
}
