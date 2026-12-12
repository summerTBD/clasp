window.__ModuleLoader__.load({
  id: 'dsh-file-input',
  factory(require) {
    const React = require('react')
    const h = React.createElement
    const { useState, useEffect, useRef } = React
    let createPortal = null
    try {
      createPortal = require('react-dom').createPortal
    } catch {
      createPortal = null
    }

    /** Host route registered by index.js. */
    const ROUTE = (() => {
      try {
        return new URL('plugins/dsh-file-input/file', document.baseURI).pathname
      } catch {
        return '/plugins/dsh-file-input/file'
      }
    })()

    const COPY = {
      zh: {
        button: '文件输入',
        tip: '打开文件编辑器。保存后把「读取该文件」的信号放进输入框，按回车照常发送。',
        title: '文件输入',
        hint: 'Ctrl+Enter 保存并放入输入框 · Esc 关闭',
        placeholder: '在这里写你要对我说的话，可以写很长……',
        saveInsert: '保存并放入输入框',
        saveOnly: '仅保存',
        saving: '保存中…',
        pathLabel: '文件',
        loadFail: '读取文件失败：',
        saveFail: '保存失败：',
        noActions: '输入框接口不可用，信号已复制到剪贴板，粘贴后发送即可。',
        copied: '已复制信号到剪贴板。',
        closed: '已保存。文件没有变化时，重复点这个按钮不会发送任何东西。',
        discard: '有未保存的内容，确定关闭吗？',
        signal: path => '[文件输入] 请读 ' + path + '，那是我这一轮要对你说的话。',
      },
      en: {
        button: 'File input',
        tip: 'Open the file editor. Saving places a read-this-file signal in the composer, and the ordinary send key sends it.',
        title: 'File input',
        hint: 'Ctrl+Enter saves and inserts · Esc closes',
        placeholder: 'Write what you want to say here; it can be long…',
        saveInsert: 'Save and insert',
        saveOnly: 'Save only',
        saving: 'Saving…',
        pathLabel: 'File',
        loadFail: 'Could not read the file: ',
        saveFail: 'Could not save: ',
        noActions: 'The composer API is unavailable; the signal was copied to the clipboard.',
        copied: 'Signal copied to the clipboard.',
        closed: 'Saved. Pressing the button again without editing sends nothing.',
        discard: 'You have unsaved changes. Close anyway?',
        signal: path => '[file input] Please read ' + path + '; that is what I have to say this turn.',
      },
    }
    const COPY_OF = () => ((navigator.language || '').toLowerCase().startsWith('zh') ? COPY.zh : COPY.en)

    /** Call the Host route once. */
    async function call(op, payload) {
      const response = await fetch(ROUTE, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'content-type': 'application/json', 'x-dsh-file-input': '1' },
        body: JSON.stringify(Object.assign({ op }, payload)),
      })
      const data = await response.json().catch(() => null)
      if (data !== null && data.ok === true) return data
      throw new Error((data && data.error) || 'HTTP ' + response.status)
    }

    const overlayStyle = {
      position: 'fixed',
      inset: 0,
      zIndex: 2147483000,
      display: 'flex',
      alignItems: 'center',
      justifyContent: 'center',
      padding: '24px',
      background: 'color-mix(in srgb, CanvasText 34%, transparent)',
    }
    const panelStyle = {
      display: 'flex',
      flexDirection: 'column',
      gap: '10px',
      width: 'min(920px, 100%)',
      maxHeight: '100%',
      padding: '16px',
      borderRadius: '12px',
      border: '1px solid color-mix(in srgb, CanvasText 18%, transparent)',
      background: 'var(--dsw-alias-bg-elevated, var(--dsw-alias-bg-primary, Canvas))',
      color: 'CanvasText',
      boxShadow: '0 24px 64px color-mix(in srgb, CanvasText 28%, transparent)',
      font: 'inherit',
    }
    const headStyle = { display: 'flex', alignItems: 'center', gap: '12px' }
    const titleStyle = { flex: '1 1 auto', fontSize: '15px', fontWeight: '600' }
    const iconButtonStyle = {
      flex: '0 0 auto',
      width: '28px',
      height: '28px',
      padding: '0',
      border: '1px solid transparent',
      borderRadius: '6px',
      background: 'transparent',
      color: 'inherit',
      cursor: 'pointer',
      fontSize: '18px',
      lineHeight: '1',
    }
    const pathStyle = {
      fontFamily: 'ui-monospace, SFMono-Regular, Menlo, Consolas, monospace',
      fontSize: '12px',
      opacity: '0.72',
      overflow: 'hidden',
      textOverflow: 'ellipsis',
      whiteSpace: 'nowrap',
    }
    const textareaStyle = {
      flex: '1 1 auto',
      minHeight: 'min(58vh, 460px)',
      width: '100%',
      boxSizing: 'border-box',
      resize: 'vertical',
      padding: '12px',
      borderRadius: '8px',
      border: '1px solid color-mix(in srgb, CanvasText 22%, transparent)',
      background: 'transparent',
      color: 'inherit',
      fontFamily: 'ui-monospace, SFMono-Regular, Menlo, Consolas, monospace',
      fontSize: '13px',
      lineHeight: '1.65',
      outline: 'none',
    }
    const footStyle = { display: 'flex', alignItems: 'center', gap: '10px' }
    const statusStyle = { flex: '1 1 auto', fontSize: '12px', opacity: '0.78', minWidth: '0' }
    const buttonStyle = {
      flex: '0 0 auto',
      padding: '7px 14px',
      borderRadius: '8px',
      border: '1px solid color-mix(in srgb, CanvasText 24%, transparent)',
      background: 'transparent',
      color: 'inherit',
      cursor: 'pointer',
      font: 'inherit',
      fontSize: '13px',
    }
    const primaryStyle = Object.assign({}, buttonStyle, {
      border: '1px solid transparent',
      background: 'var(--dsw-alias-brand-primary, #2f6feb)',
      color: '#fff',
      fontWeight: '600',
    })
    const dockStyle = { display: 'flex', justifyContent: 'flex-end', padding: '2px 0' }
    const chipStyle = {
      display: 'inline-flex',
      alignItems: 'center',
      gap: '6px',
      padding: '4px 10px',
      borderRadius: '999px',
      border: '1px solid color-mix(in srgb, CanvasText 20%, transparent)',
      background: 'transparent',
      color: 'inherit',
      cursor: 'pointer',
      font: 'inherit',
      fontSize: '12px',
      opacity: '0.86',
    }

    function FileInputDock(props) {
      const copy = COPY_OF()
      const [open, setOpen] = useState(false)
      const [text, setText] = useState('')
      const [path, setPath] = useState('')
      const [busy, setBusy] = useState(false)
      const [error, setError] = useState('')
      const [notice, setNotice] = useState('')
      const areaRef = useRef(null)
      const sessionId =
        props.sessionId ||
        (props.session && (props.session.id || props.session.sessionId)) ||
        undefined

      useEffect(() => {
        if (!open) return undefined
        let alive = true
        setError('')
        setNotice('')
        setBusy(true)
        call('read', { sessionId })
          .then(data => {
            if (!alive) return
            const loaded = typeof data.content === 'string' ? data.content : ''
            setText(loaded)
            savedTextRef.current = loaded
            setPath(typeof data.path === 'string' ? data.path : '')
          })
          .catch(err => {
            if (alive) setError(copy.loadFail + String((err && err.message) || err))
          })
          .then(() => {
            if (alive) setBusy(false)
          })
        return () => {
          alive = false
        }
      }, [open, sessionId])

      useEffect(() => {
        if (!open || busy || areaRef.current === null) return
        areaRef.current.focus()
        const end = areaRef.current.value.length
        try {
          areaRef.current.setSelectionRange(end, end)
        } catch {
          /* not a text control anymore */
        }
      }, [open, busy])

      const savedTextRef = useRef('')

      const isDirty = () => !busy && text !== savedTextRef.current

      const close = (force) => {
        if (!force && isDirty() && !window.confirm(copy.discard)) return
        setOpen(false)
        setError('')
        setNotice('')
      }

      /** 插入信号后按一次 Enter,让宿主把这一轮发出去(和手打输入框一致)。 */
      function autoSend() {
        try {
          const el = document.activeElement
          if (!el || (el.tagName !== 'TEXTAREA' && el.tagName !== 'INPUT')) return
          el.dispatchEvent(new KeyboardEvent('keydown', {
            key: 'Enter', code: 'Enter', keyCode: 13, which: 13, bubbles: true, cancelable: true,
          }))
        } catch {
          /* 宿主不接受合成事件时,内容仍留在输入框里 */
        }
      }

      async function save() {
        const data = await call('write', { sessionId, content: text })
        setPath(data.path)
        return data.path
      }

      async function onSaveOnly() {
        setBusy(true)
        setError('')
        try {
          await save()
          setOpen(false)
        } catch (err) {
          setError(copy.saveFail + String((err && err.message) || err))
        } finally {
          setBusy(false)
        }
      }

      async function onSaveInsert() {
        setBusy(true)
        setError('')
        try {
          const saved = await save()
          const signal = copy.signal(saved)
          const actions = props.inputActions
          if (actions) {
            // Prefer a non-destructive insert: an empty draft ends up holding exactly the signal.
            if (typeof actions.captureInsertion === 'function' && typeof actions.insertText === 'function') {
              try {
                if (actions.insertText(signal, actions.captureInsertion())) {
                  savedTextRef.current = text
                  setOpen(false)
                  autoSend()
                  return
                }
              } catch {
                /* fall through to the whole-draft path */
              }
            }
            if (typeof actions.setDraft === 'function') {
              actions.setDraft(signal)
              savedTextRef.current = text
              setOpen(false)
              autoSend()
              return
            }
          }
          try {
            await navigator.clipboard.writeText(signal)
          } catch {
            /* clipboard may be refused; the message below still tells the user */
          }
          setNotice(copy.noActions)
        } catch (err) {
          setError(copy.saveFail + String((err && err.message) || err))
        } finally {
          setBusy(false)
        }
      }

      const onKeyDown = event => {
        if (event.key === 'Escape') {
          event.preventDefault()
          event.stopPropagation()
          close()
          return
        }
        if (event.key === 'Enter' && (event.ctrlKey || event.metaKey)) {
          event.preventDefault()
          event.stopPropagation()
          if (!busy) void onSaveInsert()
        }
      }

      useEffect(() => {
        const onKey = ev => {
          if (ev.ctrlKey && ev.altKey && (ev.key === 'i' || ev.key === 'I')) {
            ev.preventDefault()
            setOpen(true)
          }
        }
        window.addEventListener('keydown', onKey, true)
        return () => window.removeEventListener('keydown', onKey, true)
      }, [])

      const status = error !== '' ? error : notice !== '' ? notice : copy.hint
      const dialog = h(
        'div',
        {
          style: overlayStyle,
          onMouseDown: event => {
            if (event.target === event.currentTarget) close()
          },
        },
        h(
          'div',
          { style: panelStyle, role: 'dialog', 'aria-modal': 'true', 'aria-label': copy.title },
          h(
            'div',
            { style: headStyle },
            h('span', { style: titleStyle }, copy.title),
            h('button', { type: 'button', style: iconButtonStyle, onClick: () => close(), title: 'Esc' }, '\u00d7'),
          ),
          path !== '' ? h('div', { style: pathStyle, title: path }, copy.pathLabel + '：' + path) : null,
          h('textarea', {
            ref: areaRef,
            style: textareaStyle,
            value: text,
            spellCheck: false,
            placeholder: copy.placeholder,
            onChange: event => setText(event.target.value),
            onKeyDown,
          }),
          h(
            'div',
            { style: footStyle },
            h('span', { style: statusStyle }, status),
            h('button', { type: 'button', style: buttonStyle, onClick: onSaveOnly, disabled: busy }, copy.saveOnly),
            h(
              'button',
              { type: 'button', style: primaryStyle, onClick: onSaveInsert, disabled: busy },
              busy ? copy.saving : copy.saveInsert,
            ),
          ),
        ),
      )

      return h(
        React.Fragment,
        null,
        h(
          'div',
          { style: dockStyle },
          h(
            'button',
            { type: 'button', style: chipStyle, title: copy.tip, onClick: () => setOpen(true) },
            h('span', { 'aria-hidden': 'true' }, '\u{1F4C4}'),
            copy.button,
          ),
        ),
        open ? (createPortal ? createPortal(dialog, document.body) : dialog) : null,
      )
    }

    return {
      inject: ['slots'],
      apply(ctx) {
        ctx.slots.inject('conversation.composer.dock', () =>
          ctx.slots.register(
            { name: 'conversation.composer.dock', id: 'dsh-file-input', order: 40 },
            FileInputDock,
          ),
        )
      },
    }
  },
})
