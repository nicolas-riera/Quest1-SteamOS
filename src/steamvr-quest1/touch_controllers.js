// The Touch controllers on the "Oculus Quest" page of SteamVR's settings (issue #167, docs/controller-pairing.md): each
// paired one by itself: its hand, whether it is connected, its charge, its serial number, and Forget, which a second
// press confirms.
// device/holo-steamvr.sh puts this file in the dashboard's settings renderer, as the "touch_controllers" control that
// quest1_settingsschema.json asks for. It is one expression: a function that takes the page's React and gives the
// component. The rows are drawn with the class names SteamVR's own settings use, like our "button" control.
// The list comes from q1-pairing (src/q1pairing) through SteamVR's mailboxes, on the web socket every SteamVR page uses:
// "mailbox_open <name>", then "mailbox_send <address> <json>". Asked every 2 s, only while the page is open. Without an
// answer, there are no rows. An error here takes away the rows, not the page. The serial numbers are personal data:
// drawn, never logged.
(React) => {
  const h = React.createElement;
  const SOCKET = 'ws://127.0.0.1:27062', SERVICE = 'frame_controller_pairing';
  let opened = 0;
  // the rows' words in English; the schema item brings the headset's language's (src/q1lang, docs/headset-languages.md)
  const ENGLISH = { left: 'Left Touch controller', right: 'Right Touch controller', forget: 'Forget', confirm: 'Confirm',
    connected: 'Connected', connectedBattery: 'Connected, {0} %', notConnected: 'Not connected', serial: 'Serial number {0}', firmware: 'Firmware {0}',
    oldFirmware: 'Firmware {0} is too old: this controller works once Horizon OS has updated it' };

  // the list as it is now, and the request to forget one
  const connect = (onList) => {
    const name = 'quest1_touch_controllers/' + Date.now().toString(36) + '_' + ++opened;
    let socket = null, unanswered = 0;
    const send = (message) => {
      if (socket && socket.readyState === 1) {
        socket.send('mailbox_send ' + SERVICE + ' ' + JSON.stringify({ ...message, returnAddress: name }));
      }
    };
    const open = () => {
      const s = socket = new WebSocket(SOCKET);
      s.onopen = () => { s.send('mailbox_open ' + name); send({ type: 'touch_controllers' }); };
      s.onmessage = (e) => {
        let m = null;
        try { m = JSON.parse(e.data); } catch (err) { /* not for us */ }
        if (s !== socket || !m || m.type !== 'touch_controllers' || !Array.isArray(m.controllers)) return;
        unanswered = 0;
        onList(m.controllers.filter((c) => c && typeof c.key === 'string'));
      };
      s.onclose = () => { if (s === socket) socket = null; }; // opened again at the next tick
    };
    const tick = () => {
      if (document.visibilityState === 'hidden') return;
      if (++unanswered > 3) onList([]); // q1-pairing is not there any more: nothing to show that may be wrong
      if (!socket) open(); else send({ type: 'touch_controllers' });
    };
    open();
    const timer = setInterval(tick, 2000);
    return {
      forget: (key) => send({ type: 'forget_touch_controller', key }),
      close: () => { clearInterval(timer); const s = socket; socket = null; if (s) s.close(); },
    };
  };

  const Rows = ({ words }) => {
    const w = { ...ENGLISH, ...words };
    const [list, setList] = React.useState([]);
    const [pressed, setPressed] = React.useState(null); // {key, sent}: Forget pressed once, then confirmed
    const link = React.useRef(null), last = React.useRef('[]'), timer = React.useRef(null);
    React.useEffect(() => {
      link.current = connect((l) => { // (drawn again only when something changed)
        const text = JSON.stringify(l);
        if (text !== last.current) { last.current = text; setList(l); }
      });
      return () => { link.current.close(); clearTimeout(timer.current); };
    }, []);
    const now = pressed && list.some((c) => c.key === pressed.key) ? pressed : null; // (done once it is gone)
    const press = (key) => {
      if (now && now.sent) return; // one at a time: about a second
      const sent = !!now && now.key === key;
      if (sent) link.current.forget(key);
      setPressed({ key, sent });
      clearTimeout(timer.current);
      timer.current = setTimeout(() => setPressed(null), 4000);
    };
    return h(React.Fragment, null, list.map((c) => {
      // two controllers of one hand: which is which
      const twin = c.model && list.some((o) => o !== c && o.hand === c.hand);
      const name = (c.hand === 'left' ? w.left : w.right) + (twin ? ' (' + c.model + ')' : '');
      const state = (typeof c.oldFirmware === 'string' ? w.oldFirmware.replace('{0}', c.oldFirmware) : !c.connected ? w.notConnected : typeof c.battery === 'number' ? w.connectedBattery.replace('{0}', c.battery) : w.connected) +
        (typeof c.firmware === 'string' ? ' \u00b7 ' + w.firmware.replace('{0}', c.firmware) : '') +
        (typeof c.serial === 'string' ? ' \u00b7 ' + w.serial.replace('{0}', c.serial) : '');
      const mine = now && now.key === c.key;
      return h('div', { key: c.key, className: 'SettingsItem' },
        h('div', { className: 'Label' }, name),
        h('div', { className: 'SubsectionStem' },
          h('div', { className: 'ButtonControl', onClick: () => press(c.key) }, !mine ? w.forget : now.sent ? '...' : w.confirm)),
        h('div', { className: 'SettingsExplainer' }, state));
    }));
  };

  return class Quest1TouchControllers extends React.Component {
    constructor(props) { super(props); this.state = { failed: false }; }
    static getDerivedStateFromError() { return { failed: true }; }
    render() { return this.state.failed ? null : h(Rows, { words: this.props.words }); }
  };
}
