/* Bitfocus Companion – Flitzi Live. Befehle: GET …/cmd?k=…&c=…  ·  Rückmeldung: GET …/state?k=… (alle 500 ms) */
const { InstanceBase, InstanceStatus, runEntrypoint, combineRgb } = require('@companion-module/base')
const RED = combineRgb(220, 40, 30), GREEN = combineRgb(20, 160, 60), ORANGE = combineRgb(255, 107, 44), BLACK = combineRgb(0, 0, 0), WHITE = combineRgb(255, 255, 255), GREY = combineRgb(40, 40, 44), YEL = combineRgb(255, 200, 0)

function parseAddr(s) {
  try { const u = new URL(String(s || '').trim()); const m = u.pathname.match(/\/ch\/([a-z0-9]{16,40})(?:\/(?:state|cmd))?$/); const k = u.searchParams.get('k')
    if (!m || !k) return null; return { base: u.origin + '/ch/' + m[1], key: k } } catch (e) { return null }
}

class FlitziInstance extends InstanceBase {
  async init(config) { this.config = config; this.st = null; this.fail = 0; this.defs(); this.start() }
  async destroy() { clearInterval(this.t); this.t = null }
  async configUpdated(config) { this.config = config; this.start() }
  getConfigFields() {
    return [
      { type: 'static-text', id: 'i', width: 12, label: 'So geht es', value: 'In Flitzi: Control ▾ → Stream Deck · Companion → „Zustand als JSON“ kopieren und hier einfügen.' },
      { type: 'textinput', id: 'addr', width: 12, label: 'Adresse aus Flitzi', default: '' },
      { type: 'number', id: 'poll', width: 4, label: 'Abfrage alle … ms', default: 500, min: 200, max: 5000 },
    ]
  }
  start() {
    clearInterval(this.t); this.a = parseAddr(this.config && this.config.addr)
    if (!this.a) { this.updateStatus(InstanceStatus.BadConfig, 'Adresse aus Flitzi einfügen'); return }
    this.updateStatus(InstanceStatus.Connecting); const p = Math.max(200, +(this.config.poll || 500)); this.t = setInterval(() => this.poll(), p); this.poll()
  }
  async poll() {
    if (!this.a || this.busy) return; this.busy = true
    try { const r = await fetch(`${this.a.base}/state?k=${encodeURIComponent(this.a.key)}`, { signal: AbortSignal.timeout(2000) })
      if (r.status === 403) { this.updateStatus(InstanceStatus.AuthenticationFailure, 'Schlüssel falsch'); return }
      const j = await r.json(); this.fail = 0
      if (!j || j.open === false || !j.v) { this.updateStatus(InstanceStatus.Disconnected, 'Regie ist nicht offen'); this.st = null }
      else { this.updateStatus(InstanceStatus.Ok); this.st = j }
      this.vars(); this.checkFeedbacks()
    } catch (e) { if (++this.fail >= 3) { this.updateStatus(InstanceStatus.ConnectionFailure, 'Keine Verbindung'); this.st = null; this.vars(); this.checkFeedbacks() } }
    finally { this.busy = false }
  }
  async cmd(c, q) {
    if (!this.a) return; const p = new URLSearchParams(Object.assign({ k: this.a.key, c }, q || {}))
    try { const r = await fetch(`${this.a.base}/cmd?${p}`, { signal: AbortSignal.timeout(2000) }); if (!r.ok) this.log('warn', `Flitzi: ${r.status} ${await r.text()}`); setTimeout(() => this.poll(), 80) }
    catch (e) { this.log('warn', 'Flitzi nicht erreichbar: ' + e.message) }
  }
  vars() {
    const S = this.st || {}, v = { air: S.air ?? '', mode: S.mode || '', pvw: S.pvw || '', tm: S.tm ? S.tm.txt : '', tm_run: S.tm && S.tm.run ? 'läuft' : '', slot: S.slot ? S.slot.title : '', slot_time: S.slot ? S.slot.time : '', slot_n: S.slot ? `${S.slot.n}/${S.slot.of}` : '', ia: S.ia ? S.ia.name : '', tr: S.tr || '', fps: S.eng ? String(S.eng.fps) : '', dropped: S.eng ? String(S.eng.drop) : '', clock: S.eng ? S.eng.clock : '' }
    for (let i = 1; i <= 24; i++) { const it = (S.items || [])[i - 1]; v['item' + i] = it ? it.name : '' }
    const p = (S.items || [])[(S.pvw || 0) - 1]; v.pvw_name = p ? p.name : ''
    this.setVariableValues(v)
  }
  defs() {
    const n = (id, label, d) => ({ type: 'number', id, label, default: d ?? 1, min: 1, max: 24 })
    const simple = (c, name) => ({ name, options: [], callback: () => this.cmd(c) })
    this.setActionDefinitions({
      take: simple('take', 'TAKE'), out: simple('out', 'OUT (oberste Ebene)'), outall: simple('outall', 'Alles raus'), black: simple('black', 'Schwarz an/aus'),
      q: simple('q', 'Q: Abstimmung starten/schließen/auflösen, wartende Grafik starten'),
      next: simple('next', 'Nächste Kachel in die Vorschau'), prev: simple('prev', 'Vorige Kachel in die Vorschau'),
      sel: { name: 'Kachel in die Vorschau', options: [n('i', 'Kachel Nr.')], callback: e => this.cmd('sel', { i: e.options.i }) },
      cut: { name: 'Kachel sofort auf Sendung', options: [n('i', 'Kachel Nr.')], callback: e => this.cmd('cut', { i: e.options.i }) },
      cutname: { name: 'Kachel nach Namen auf Sendung', options: [{ type: 'textinput', id: 'v', label: 'Name', default: 'Opener' }], callback: e => this.cmd('cutname', { v: e.options.v }) },
      slotnext: simple('slotnext', 'Nächster Programmpunkt'), slotprev: simple('slotprev', 'Voriger Programmpunkt'),
      slot: { name: 'Programmpunkt wählen', options: [n('i', 'Programmpunkt Nr.')], callback: e => this.cmd('slot', { i: e.options.i }) },
      snext: simple('snext', 'Nächste Folie'), sprev: simple('sprev', 'Vorige Folie'),
      tmgo: simple('tmgo', 'Redezeit starten'), tmstop: simple('tmstop', 'Redezeit anhalten'), tmreset: simple('tmreset', 'Redezeit zurücksetzen'), tmshow: simple('tmshow', 'Redezeit ein-/ausblenden'),
      tmadd: { name: 'Redezeit ± Minuten', options: [{ type: 'number', id: 'v', label: 'Minuten (−5 … 10)', default: 1, min: -5, max: 10 }], callback: e => this.cmd('tmadd', { v: e.options.v }) },
      msg: { name: 'Nachricht an die Bühne', options: [{ type: 'textinput', id: 'v', label: 'Text', default: 'Bitte zum Ende kommen' }], callback: e => this.cmd('msg', { v: e.options.v }) },
      tr: { name: 'Übergang wählen', options: [{ type: 'dropdown', id: 'v', label: 'Übergang', default: 'mix', choices: [{ id: 'cut', label: 'Cut' }, { id: 'mix', label: 'Mix' }, { id: 'wipe', label: 'Wipe' }] }], callback: e => this.cmd('tr', { v: e.options.v }) },
      edelay: { name: 'Videomaschine: Delay für Ausgang', options: [n('i', 'Ausgang Nr.'), { type: 'number', id: 'v', label: 'Delay in ms', default: 40, min: 0, max: 2000 }], callback: e => this.cmd('edelay', { i: e.options.i, v: e.options.v }) },
    })
    const it = (o) => ((this.st && this.st.items) || [])[(o.i || 1) - 1]
    this.setFeedbackDefinitions({
      onair: { type: 'boolean', name: 'Kachel ist auf Sendung (Tally rot)', defaultStyle: { bgcolor: RED, color: WHITE }, options: [n('i', 'Kachel Nr.')], callback: f => !!(it(f.options) || {}).on },
      preview: { type: 'boolean', name: 'Kachel ist in der Vorschau (grün)', defaultStyle: { bgcolor: GREEN, color: WHITE }, options: [n('i', 'Kachel Nr.')], callback: f => !!(it(f.options) || {}).pv },
      black: { type: 'boolean', name: 'Schwarz ist an', defaultStyle: { bgcolor: RED, color: WHITE }, options: [], callback: () => !!(this.st && this.st.black) },
      anyair: { type: 'boolean', name: 'Irgendetwas ist auf Sendung', defaultStyle: { bgcolor: RED, color: WHITE }, options: [], callback: () => !!(this.st && this.st.air) },
      tmrun: { type: 'boolean', name: 'Redezeit läuft', defaultStyle: { bgcolor: GREEN, color: WHITE }, options: [], callback: () => !!(this.st && this.st.tm && this.st.tm.run) },
      tmwarn: { type: 'boolean', name: 'Redezeit unter … Sekunden', defaultStyle: { bgcolor: YEL, color: BLACK }, options: [{ type: 'number', id: 's', label: 'Sekunden', default: 120, min: 0, max: 3600 }], callback: f => !!(this.st && this.st.tm && this.st.tm.left <= f.options.s && this.st.tm.left > 0) },
      tmover: { type: 'boolean', name: 'Redezeit überzogen', defaultStyle: { bgcolor: RED, color: WHITE }, options: [], callback: () => !!(this.st && this.st.tm && this.st.tm.left <= 0) },
      iaopen: { type: 'boolean', name: 'Abstimmung läuft', defaultStyle: { bgcolor: ORANGE, color: BLACK }, options: [], callback: () => !!(this.st && this.st.ia && this.st.ia.open) },
      tr: { type: 'boolean', name: 'Übergang ist gewählt', defaultStyle: { bgcolor: ORANGE, color: BLACK }, options: [{ type: 'dropdown', id: 'v', label: 'Übergang', default: 'mix', choices: [{ id: 'cut', label: 'Cut' }, { id: 'mix', label: 'Mix' }, { id: 'wipe', label: 'Wipe' }] }], callback: f => !!(this.st && this.st.tr === f.options.v) },
      engbad: { type: 'boolean', name: 'Videomaschine: Freilauf oder Dropped Frames', defaultStyle: { bgcolor: RED, color: WHITE }, options: [], callback: () => !!(this.st && this.st.eng && (this.st.eng.clock === 'Freilauf' || this.st.eng.drop > 0)) },
    })
    const V = [['air', 'Anzahl Ebenen auf Sendung'], ['mode', 'Modus'], ['pvw', 'Vorschau Nr.'], ['pvw_name', 'Vorschau Name'], ['tm', 'Redezeit'], ['tm_run', 'Redezeit läuft'], ['slot', 'Programmpunkt'], ['slot_time', 'Programmpunkt Uhrzeit'], ['slot_n', 'Programmpunkt Nr./von'], ['ia', 'Aktuelle Abstimmung'], ['tr', 'Übergang'], ['fps', 'Videomaschine fps'], ['dropped', 'Videomaschine Dropped Frames'], ['clock', 'Videomaschine Takt']]
    for (let i = 1; i <= 24; i++) V.push(['item' + i, 'Kachel ' + i + ' Name'])
    this.setVariableDefinitions(V.map(([variableId, name]) => ({ variableId, name })))
    const P = {}, btn = (id, cat, text, down, fbs, bg) => { P[id] = { type: 'button', category: cat, name: text.replace(/\\n/g, ' '), style: { text, size: 'auto', color: WHITE, bgcolor: bg ?? GREY }, steps: [{ down, up: [] }], feedbacks: fbs || [] } }
    btn('take', 'Senden', 'TAKE', [{ actionId: 'take', options: {} }], [{ feedbackId: 'anyair', options: {}, style: { bgcolor: RED } }], combineRgb(120, 20, 15))
    btn('out', 'Senden', 'OUT', [{ actionId: 'out', options: {} }]); btn('outall', 'Senden', 'ALLES\\nRAUS', [{ actionId: 'outall', options: {} }])
    btn('black', 'Senden', 'SCHWARZ', [{ actionId: 'black', options: {} }], [{ feedbackId: 'black', options: {} }]); btn('q', 'Senden', 'Q\\n$(flitzi:ia)', [{ actionId: 'q', options: {} }], [{ feedbackId: 'iaopen', options: {} }])
    for (const t of ['cut', 'mix', 'wipe']) btn('tr_' + t, 'Senden', t.toUpperCase(), [{ actionId: 'tr', options: { v: t } }], [{ feedbackId: 'tr', options: { v: t } }])
    for (let i = 1; i <= 12; i++) { btn('item' + i, 'Kacheln (Vorschau)', `${i}\\n$(flitzi:item${i})`, [{ actionId: 'sel', options: { i } }], [{ feedbackId: 'preview', options: { i } }, { feedbackId: 'onair', options: { i } }])
      btn('cut' + i, 'Kacheln (sofort)', `▶ ${i}\\n$(flitzi:item${i})`, [{ actionId: 'cut', options: { i } }], [{ feedbackId: 'onair', options: { i } }]) }
    btn('tm', 'Redezeit', '$(flitzi:tm)', [{ actionId: 'tmgo', options: {} }], [{ feedbackId: 'tmrun', options: {} }, { feedbackId: 'tmwarn', options: { s: 120 } }, { feedbackId: 'tmover', options: {} }])
    btn('tmstop', 'Redezeit', 'PAUSE', [{ actionId: 'tmstop', options: {} }]); btn('tmplus', 'Redezeit', '+1 MIN', [{ actionId: 'tmadd', options: { v: 1 } }]); btn('tmminus', 'Redezeit', '−1 MIN', [{ actionId: 'tmadd', options: { v: -1 } }])
    btn('tmshow', 'Redezeit', 'REDEZEIT\\nZEIGEN', [{ actionId: 'tmshow', options: {} }])
    btn('slotprev', 'Ablauf', '◀ PUNKT', [{ actionId: 'slotprev', options: {} }]); btn('slotnext', 'Ablauf', 'PUNKT ▶\\n$(flitzi:slot_n)', [{ actionId: 'slotnext', options: {} }])
    btn('slot', 'Ablauf', '$(flitzi:slot_time)\\n$(flitzi:slot)', [], []); btn('snext', 'Ablauf', 'FOLIE ▶', [{ actionId: 'snext', options: {} }]); btn('sprev', 'Ablauf', '◀ FOLIE', [{ actionId: 'sprev', options: {} }])
    btn('eng', 'Videomaschine', '$(flitzi:fps) fps\\n$(flitzi:clock)\\nDrop $(flitzi:dropped)', [], [{ feedbackId: 'engbad', options: {} }])
    this.setPresetDefinitions(P)
  }
}
runEntrypoint(FlitziInstance, [])
