import { useState } from 'react'
import { Button, ChoiceMenu, TextField } from '../../components/controls'
import type { translator } from '../../i18n'
import type { SetupService, UdpNode, UdpReport } from './contract'

type Props = {
  value: string; port: number; disabled: boolean; service: SetupService; t: ReturnType<typeof translator>
  onChange: (value: string) => void; onBusy: (busy: boolean) => void
}

export const validUdpRoute = (value: string) => !value || /^(node|uot1|uot2)-[a-f0-9]{64}$/.test(value)
const probes = [
  ['tls', 'chatgpt.com · TCP 443 (TLS)'], ['quic', 'chatgpt.com · UDP 443 (QUIC)'],
  ['stun', 'Cloudflare STUN · UDP 3478'], ['binding443', 'Cloudflare STUN · UDP 443'],
] as const

export function UdpRoute({ value, port, service, disabled, t, onChange, onBusy }: Props) {
  const [nodes, setNodes] = useState<UdpNode[]>()
  const [filter, setFilter] = useState('')
  const [pending, setPending] = useState<'loading' | 'testing'>()
  const [result, setResult] = useState<{ port: number; policy: string; report: UdpReport }>()
  const [missing, setMissing] = useState(false)
  const mode = value ? value.slice(0, 4) : 'native'
  const id = value.slice(5)
  const fallback = mode !== 'native'
  const uot = mode.startsWith('uot')
  const locked = disabled || !!pending
  const list = nodes?.filter(n => !uot || n.uot) ?? []
  const selected = list.find(n => n.id === id)
  const name = (n: UdpNode) => n.name + ' · ' + n.source + ' / ' + n.protocol.toUpperCase()
  const matched = list.filter(n => name(n).toLowerCase().includes(filter.trim().toLowerCase()))
  const shown = matched.slice(0, 100)
  if (selected && !shown.includes(selected)) shown.unshift(selected)
  const report = result && result.port === port && result.policy === value ? result.report : undefined
  const change = (policy: string) => {
    setMissing(false)
    setResult(undefined)
    onChange(policy)
  }
  const run = async (action: 'loading' | 'testing') => {
    if (locked) return
    setPending(action)
    onBusy(true)
    setResult(undefined)
    try {
      if (action === 'loading') {
        const entries = await service.chatRouteNodes!()
        setNodes(entries)
        setFilter('')
        if (id && !entries.some(n => n.id === id && (!uot || n.uot))) {
          onChange(mode + '-')
          setMissing(true)
        }
      } else {
        const report = await service.testChatRouteUdp!(port, value)
        setResult({ port, policy: value, report })
      }
    } catch {
      setResult({ port, policy: value, report: { error: 'core' } })
    } finally {
      setPending(undefined)
      onBusy(false)
    }
  }

  return <div className="udp-route">
    <div className="setting-row choice-row">
      <span>{t('ui.udp.strategy')}</span>
      <ChoiceMenu label={t('ui.udp.strategy')} showHint={false} disabled={locked} value={mode}
        items={(['native', 'node', 'uot1', 'uot2'] as const).map(key => ({ value: key, label: t(`ui.udp.${key}`) }))}
        onChange={next => {
          setFilter('')
          change(next === 'native' ? '' : next + '-' + (selected && (next === 'node' || selected.uot) ? id : ''))
        }} />
    </div>
    {fallback && <>
      <p className="program-advice">{t('ui.udp.hint')}</p>
      {uot && <p className="program-advice">{t('ui.udp.ss')}</p>}
      {!nodes && id && <p className="program-advice">{t('ui.udp.saved')}</p>}
      {missing && <p className="field-error" role="alert">{t('ui.udp.missing')}</p>}
      {nodes && !list.length && <p className="program-advice">{t('ui.udp.empty')}</p>}
      {list.length > 10 && <TextField label={t('ui.udp.search')} value={filter} maxLength={100}
        disabled={locked} onChange={e => setFilter(e.currentTarget.value)} />}
      {!!list.length && <div className="setting-row choice-row">
        <span>{t('ui.udp.target')}</span>
        <ChoiceMenu label={t('ui.udp.target')} showHint={false} disabled={locked} value={id}
          items={[{ value: '', label: t('ui.udp.choose') }, ...shown.map(n => ({ value: n.id, label: name(n) }))]}
          onChange={next => change(mode + '-' + next)} />
      </div>}
      {!!list.length && !matched.length && <p className="program-advice">{t('ui.udp.nomatch')}</p>}
      {matched.length > 100 && <p className="program-advice">{t('ui.udp.search')} (100 / {matched.length})</p>}
    </>}
    <div className="program-settings-actions">
      {fallback && <Button className="control-button" disabled={locked || !service.chatRouteNodes}
        onClick={() => void run('loading')}>{t(nodes ? 'ui.udp.refresh' : 'ui.udp.read')}</Button>}
      <Button className="control-button" disabled={locked || !service.testChatRouteUdp || !Number.isInteger(port) ||
        port < 1 || port > 65535 || (fallback && !selected)}
        onClick={() => void run('testing')}>{t(fallback ? 'ui.udp.test' : 'ui.udp.current')}</Button>
    </div>
    <p className="program-advice">{t('ui.udp.note')}</p>
    <div role="status" aria-live="polite">
      {pending && t(`ui.udp.${pending}`)}
      {report && ('error' in report ? <p className="field-error">{t(
        report.error === 'engine' ? 'ui.udp.engine' : report.error === 'missing' ? 'ui.udp.missing'
          : report.error === 'elevated' ? 'ui.udp.elevated' : 'ui.udp.error')}</p> : <>
        {report.sample && <strong>{t('ui.udp.sample')}</strong>}
        <dl>{probes.map(([key, title]) => <div key={key}>
          <dt>{title}</dt><dd>{report[key] === null
            ? t(key === 'quic' && report.quicReply ? 'ui.udp.reply' : 'ui.udp.fail') : report[key] + ' ms'}</dd>
        </div>)}</dl>
      </>)}
    </div>
  </div>
}
