import { observeTextReflow, observeWrappedRow } from './textReflow'
import { Children, useEffect, useId, useRef, type ComponentProps, type CSSProperties, type ReactElement, type ReactNode, type InputHTMLAttributes, type RefObject } from 'react'
import { Button as BaseButton } from '@base-ui/react/button'
import { Dialog } from '@base-ui/react/dialog'
import { Menu } from '@base-ui/react/menu'
import { Tooltip } from '@base-ui/react/tooltip'
import { Collapsible } from '@base-ui/react/collapsible'
import { Radio } from '@base-ui/react/radio'
import { RadioGroup } from '@base-ui/react/radio-group'
import { Check, CheckCircle2, ChevronDown } from 'lucide-react'
import { ScrollBox } from './ScrollBox'

export function Button({ children, keepFocus, ...props }: ComponentProps<'button'> & { keepFocus?: boolean }) {
  return <BaseButton {...props} focusableWhenDisabled={keepFocus}>{Children.map(children, child =>
    typeof child === 'string' || typeof child === 'number' ? <span data-motion-text>{child}</span> : child)}</BaseButton>
}

// A repeating accent has no work to do behind another window or outside
// the scrollport. Keep the animation on its current frame when it pauses.
export function observeAccentMotion(button: HTMLButtonElement | null) {
  if (!button) return
  let visible = true
  const refresh = () => button.toggleAttribute('data-motion-paused', !visible || document.hidden || !document.hasFocus())
  const observer = typeof IntersectionObserver === 'undefined' ? null : new IntersectionObserver(entries => {
    visible = entries[entries.length - 1]?.isIntersecting ?? false
    refresh()
  })
  observer?.observe(button)
  window.addEventListener('focus', refresh)
  window.addEventListener('blur', refresh)
  document.addEventListener('visibilitychange', refresh)
  refresh()
  return () => {
    observer?.disconnect()
    window.removeEventListener('focus', refresh)
    window.removeEventListener('blur', refresh)
    document.removeEventListener('visibilitychange', refresh)
    button.removeAttribute('data-motion-paused')
  }
}

function HintPopup({ children }: { children: ReactNode }) {
  return <Tooltip.Portal><Tooltip.Positioner sideOffset={8} className="tooltip-positioner">
    <Tooltip.Popup className="tooltip-popup">{children}</Tooltip.Popup>
  </Tooltip.Positioner></Tooltip.Portal>
}

export function Hint({ label, children }: { label: string; children: ReactElement }) {
  return <Tooltip.Root>
    <Tooltip.Trigger render={children} delay={500} />
    <HintPopup>{label}</HintPopup>
  </Tooltip.Root>
}

// Local control contracts keep widget-specific props and state in this module.
export function Disclosure({ open, onChange, children, className }: {
  open: boolean; onChange?: (open: boolean) => void; children: ReactNode; className?: string
}) {
  return <Collapsible.Root className={className} open={open} onOpenChange={onChange}>{children}</Collapsible.Root>
}

export function DisclosureButton({ children, className, disabled }: {
  children: ReactNode; className: string; disabled?: boolean
}) {
  return <Collapsible.Trigger className={className} disabled={disabled}>{children}</Collapsible.Trigger>
}

export function DisclosurePanel({ children, id, className }: { children: ReactNode; id?: string; className?: string }) {
  return <Collapsible.Panel id={id} className={className ? `disclosure-panel ${className}` : 'disclosure-panel'}>{children}</Collapsible.Panel>
}

type Choice = { value: string; label: string }
export function SingleChoice({ items, value, onChange, disabled, label, labelledBy, segmented }: {
  value: string; items: readonly Choice[]; onChange: (value: string) => void; disabled?: boolean
  label?: string; labelledBy?: string; segmented?: boolean
}) {
  const position = segmented ? {
    '--segment-index': Math.max(0, items.findIndex(item => item.value === value)),
    '--segment-count': Math.max(1, items.length),
  } as CSSProperties : undefined
  return <RadioGroup className={segmented ? 'segmented' : 'picker-list'} style={position}
    aria-label={label} aria-labelledby={labelledBy} value={value} disabled={disabled} onValueChange={next => onChange(String(next))}>
    {items.map(item => <Radio.Root className={segmented ? 'segment' : 'picker-item'} key={item.value} value={item.value}>
      {segmented ? item.label : <><Radio.Indicator keepMounted className="picker-indicator"><CheckCircle2 size={16} /></Radio.Indicator><span>{item.label}</span></>}
    </Radio.Root>)}
  </RadioGroup>
}

// One popup per list. Format the hovered row only, even for large program lists.
export function SharedHint<T>({ children, content }: { children: ReactNode; content: (value: T) => ReactNode }) {
  return <Tooltip.Root<T>>{({ payload }) => <>
    {children}
    <HintPopup>{payload != null && content(payload)}</HintPopup>
  </>}</Tooltip.Root>
}

export function HintTarget<T>({ value, children }: { value: T; children: ReactElement }) {
  return <Tooltip.Trigger payload={value} delay={500} render={children} />
}

export function SwitchControl({ id, label, labelledBy, describedBy, controls, checked, disabled, onChange }: {
  id?: string; label?: string; labelledBy?: string; describedBy?: string; controls?: string;
  checked: boolean; disabled?: boolean; onChange: (checked: boolean) => void
}) {
  // Settings are controlled by the snapshot. There is no HTML form to submit,
  // so the button can handle focus and Space/Enter without a hidden input per row.
  return <button type="button" id={id} role="switch" className="switch" data-disabled={disabled ? '' : undefined}
    aria-label={label} aria-labelledby={labelledBy} aria-describedby={describedBy} aria-controls={controls}
    aria-checked={checked} aria-disabled={disabled || undefined} data-checked={checked ? '' : undefined}
    disabled={disabled} onClick={() => onChange(!checked)}>
    <span className="switch-thumb" />
  </button>
}
export function Toggle({ label, checked, disabled, onChange, help, badge, className = '' }: {
  label: string; checked: boolean; disabled?: boolean; onChange: (checked: boolean) => void; help?: ReactNode; badge?: string; className?: string
}) {
  const id = useId()
  return <div className={`setting-row ${className}`}>
    <div ref={observeWrappedRow} className="setting-label"><span ref={observeTextReflow} id={`${id}-label`} data-motion-text>{label}</span>{help}{badge && <span id={`${id}-badge`} className="setting-badge"><span data-motion-text>{badge}</span></span>}</div>
    <SwitchControl id={id} labelledBy={`${id}-label`} describedBy={badge ? `${id}-badge` : undefined} checked={checked} disabled={disabled} onChange={onChange} />
  </div>
}
export function TextField({ label, error, errorDescriptionId, suffix, labelActions, className = '', ...props }: InputHTMLAttributes<HTMLInputElement> & {
  label: string; error?: string; errorDescriptionId?: string; suffix?: ReactNode; labelActions?: ReactNode
}) {
  const generated = useId()
  const id = props.id ?? generated
  return <div className={`field ${className}`}>
    <div className="field-heading"><label ref={observeTextReflow} htmlFor={id}>{label}</label>{labelActions}</div>
    <div className="input-wrap"><input {...props} id={id} aria-invalid={!!error} aria-describedby={error ? errorDescriptionId ?? `${id}-error` : undefined} />{suffix}</div>
    {error && !errorDescriptionId && <span ref={observeTextReflow} id={`${id}-error`} className="field-error">{error}</span>}
  </div>
}
export function ChoiceMenu({ label, value, items, onChange, disabled, icon, variant = 'default', showHint = true, changeAfterClose = false }: {
  label: string; value: string; items: Array<{ value: string; label: string }>;
  onChange: (value: string) => void; disabled?: boolean; icon?: ReactNode; variant?: 'default' | 'icon' | 'quiet'; showHint?: boolean; changeAfterClose?: boolean
}) {
  const pendingChange = useRef<string | null>(null)
  const changeFrame = useRef<number | null>(null)
  useEffect(() => () => { if (changeFrame.current !== null) cancelAnimationFrame(changeFrame.current) }, [])
  const trigger = <Menu.Trigger className={`menu-trigger ${variant === 'icon' ? 'icon-button' : 'control-button'} ${variant === 'quiet' ? 'quiet-button' : ''}`} disabled={disabled} aria-label={label}>
    {icon}{variant !== 'icon' && <><span data-motion-text>{items.find(item => item.value === value)?.label}</span><ChevronDown size={14} /></>}
  </Menu.Trigger>
  return <Menu.Root onOpenChangeComplete={open => {
    // The completion callback precedes React's portal removal. Capture on the
    // next frame, after closing and focus restoration have both committed.
    if (!open && pendingChange.current !== null) {
      const next = pendingChange.current
      pendingChange.current = null
      if (changeFrame.current !== null) cancelAnimationFrame(changeFrame.current)
      changeFrame.current = requestAnimationFrame(() => { changeFrame.current = null; onChange(next) })
    }
  }}>
    {showHint ? <Hint label={label}>{trigger}</Hint> : trigger}
    <Menu.Portal><Menu.Positioner sideOffset={6} align="end" className="menu-positioner">
      <Menu.Popup className="menu-popup">
        <ScrollBox className="menu-scroll" tabIndex={-1} label={label}><Menu.RadioGroup value={value} onValueChange={next => {
          if (changeAfterClose) pendingChange.current = next
          else onChange(next)
        }}>
          {items.map(item => <Menu.RadioItem className="menu-item" key={item.value} value={item.value} closeOnClick>
            <span>{item.label}</span><Menu.RadioItemIndicator><Check size={16} /></Menu.RadioItemIndicator>
          </Menu.RadioItem>)}
        </Menu.RadioGroup></ScrollBox>
      </Menu.Popup>
    </Menu.Positioner></Menu.Portal>
  </Menu.Root>
}
export function Modal({ open, title, description, children, actions, variant, onClose, onClosed, focusReturn, initialFocus }: {
  open: boolean; title: string; description?: string; children?: ReactNode; actions: ReactNode; variant?: 'help' | 'saved';
  onClose: () => void; onClosed?: () => void; focusReturn: RefObject<HTMLElement | null>; initialFocus?: RefObject<HTMLElement | null>
}) {
  const popup = useRef<HTMLDivElement | null>(null)
  return <Dialog.Root open={open} onOpenChange={open => { if (!open) onClose() }}
    onOpenChangeComplete={onClosed && (shown => { if (!shown && !open) onClosed() })}>
    <Dialog.Portal><Dialog.Backdrop className="dialog-backdrop" />
      <Dialog.Popup ref={popup} className="dialog" data-variant={variant} finalFocus={focusReturn} initialFocus={initialFocus ?? (() =>
        popup.current?.querySelector<HTMLElement>('[role="radio"][aria-checked="true"], .dialog-actions button:not([disabled])') ?? false)}>
        <Dialog.Title ref={observeTextReflow} className="dialog-title">{title}</Dialog.Title>
        <ScrollBox className="dialog-scroll" contentClassName="dialog-content" label={title}>
          {description && (variant === 'help'
            ? <Dialog.Description render={<div />} className="dialog-description help-paragraphs">
              {description.split(/\r\n?|\n/).map(line => line.trim()).filter(Boolean).map((line, index) => <p ref={observeTextReflow} key={index}>{line}</p>)}
            </Dialog.Description>
            : <Dialog.Description ref={observeTextReflow} className="dialog-description">{description}</Dialog.Description>)}
          {children && <div className="dialog-body">{children}</div>}
        </ScrollBox>
        <div ref={observeWrappedRow} className="dialog-actions">{actions}</div>
      </Dialog.Popup>
    </Dialog.Portal>
  </Dialog.Root>
}
