// Runs the Bambu settings page script against a small stand-in for the
// browser and prints what each scenario did, as JSON. Driven by
// test_bambu_page_rules.py, which feeds {shared, page, elements} on stdin.
'use strict';
const vm = require('vm');

const NO_PRINTER = { status: 409, body: { success: false, error: 'No printer answers at 192.168.1.83.', check_failed: true } };
const SAVED = { status: 200, body: { success: true } };
const STORED = { enabled: 0, host: '', serial: '', access_code_set: false, flash_layout_ok: true };
const FIELDS = ['bambu_enabled', 'bambu_host', 'bambu_serial', 'bambu_code'];

function makeElement(id, hidden, tag) {
  const classes = new Set(hidden ? ['hidden'] : []);
  const handlers = {};
  let own = '';
  const el = {
    id, tag: tag || 'div', value: '', checked: false, placeholder: '', type: 'password',
    disabled: false, focused: false, style: {}, attrs: {}, children: [],
    // Like a browser: setting the text drops the children, reading it gives
    // the text of the whole subtree.
    get textContent() { return own + el.children.map(c => c.textContent).join(''); },
    set textContent(v) { own = String(v); el.children = []; },
    get firstChild() { return el.children[0] || null; },
    appendChild(child) { el.children.push(child); return child; },
    removeChild(child) { el.children = el.children.filter(c => c !== child); return child; },
    get className() { return [...classes].join(' '); },
    set className(v) { classes.clear(); v.split(' ').filter(Boolean).forEach(c => classes.add(c)); },
    classList: {
      add: c => classes.add(c), remove: c => classes.delete(c), contains: c => classes.has(c),
      toggle: (c, on) => { (on === undefined ? !classes.has(c) : on) ? classes.add(c) : classes.delete(c); },
    },
    addEventListener(type, fn) { (handlers[type] = handlers[type] || []).push(fn); },
    fire(type) { (handlers[type] || []).forEach(fn => fn({ preventDefault() {} })); },
    focus() { el.focused = true; },
    setAttribute(k, v) { el.attrs[k] = String(v); },
    getAttribute(k) { return k in el.attrs ? el.attrs[k] : null; },
  };
  return el;
}

// What a test can compare: the element tree as plain data.
function dump(el) {
  return { tag: el.tag, cls: el.className, text: el.children.length ? '' : el.textContent,
           style: Object.assign({}, el.style), attrs: Object.assign({}, el.attrs), kids: el.children.map(dump) };
}

// One loaded page. posts collects every POST body; each POST stays open until
// answer() is called, like a scanner that is still checking the printer.
function loadPage(input, status) {
  const els = {};
  input.elements.forEach(([id, hidden]) => { els[id] = makeElement(id, hidden); });
  els.saveBtn.disabled = true;
  const posts = [];
  const open = [];
  const held = [];  // status answers given {hold: answer}, sent by release()
  let served = status === undefined ? STORED : status;
  // A status answer of 'network' fails like an unreachable scanner, one
  // with a `status` and a `body` is sent as that HTTP answer.
  const reply = body => {
    if (body === 'network') return Promise.reject(new TypeError('Failed to fetch'));
    if (body && typeof body.status === 'number') {
      return Promise.resolve({ ok: body.status === 200, status: body.status, json: () => Promise.resolve(body.body) });
    }
    return Promise.resolve({ ok: true, status: 200, json: () => Promise.resolve(body) });
  };
  const context = {
    document: {
      createElement(tag) { return makeElement('', false, tag); },
      getElementById(id) { if (!els[id]) throw new Error('no element ' + id); return els[id]; },
      querySelectorAll: () => [],
    },
    location: { pathname: '/bambu' },
    window: { location: { reload() {} } },
    setTimeout() {},
    setInterval() {},  // the status box polls; the tests drive nothing by time
    fetch(url, options) {
      if (!options || options.method !== 'POST') {
        const status = String(url).indexOf('/api/bambu/status') === 0;
        if (!status) return reply(STORED);
        if (served && served.hold !== undefined) {
          const body = served.hold;
          return new Promise((resolve, reject) => held.push(() => reply(body).then(resolve, reject)));
        }
        return reply(served);
      }
      posts.push(JSON.parse(options.body));
      return new Promise(resolve => open.push(resolve));
    },
  };
  vm.createContext(context);
  vm.runInContext(input.shared, context);
  vm.runInContext(input.page, context);
  return {
    els, posts,
    // The next status poll gets this answer; poll() is the 5 second timer.
    poll(next) { served = next; vm.runInContext('refreshLinkStatus()', context); },
    // Sends the answer of the i-th held poll.
    release(i) { held[i](); },
    trayCard() {
      return {
        hidden: els.trayCard.classList.contains('hidden'),
        staged: els.trayStaged.classList.contains('hidden') ? null : els.trayStaged.textContent,
        mismatch: els.trayMismatch.classList.contains('hidden') ? null : els.trayMismatch.textContent,
        stale: els.trayStale.classList.contains('hidden') ? null : els.trayStale.textContent,
        omitted: els.trayOmitted.classList.contains('hidden') ? null : els.trayOmitted.textContent,
        link: els.linkStatus.classList.contains('hidden') ? null
                                                          : { text: els.linkStatus.textContent, color: els.linkStatus.style.color },
        list: els.trayList.children.map(dump),
      };
    },
    fill(host) {
      els.bambu_enabled.checked = true;
      els.bambu_host.value = host;
      els.bambu_serial.value = '01P00A123456789';
      els.bambu_code.value = '12345678';
    },
    answer(reply) {
      open.shift()({ ok: reply.status === 200, status: reply.status, json: () => Promise.resolve(reply.body) });
    },
    state() {
      return {
        posts: JSON.parse(JSON.stringify(posts)),
        hostError: els.hostError.classList.contains('hidden') ? '' : els.hostError.textContent,
        hostFocused: els.bambu_host.focused,
        result: els.saveResult.classList.contains('hidden') ? '' : els.saveResult.textContent,
        anywayOffered: !els.saveAnywayBtn.classList.contains('hidden'),
        fieldsLocked: FIELDS.every(id => els[id].disabled),
        fieldsOpen: FIELDS.every(id => !els[id].disabled),
        saveDisabled: els.saveBtn.disabled,
      };
    },
  };
}

const settle = () => new Promise(resolve => setImmediate(() => setImmediate(() => setImmediate(resolve))));

async function run(input) {
  const out = {};
  let page;

  page = loadPage(input); await settle();
  page.fill('192l168.1.82');
  page.els.bambuForm.fire('submit'); await settle();
  out.badAddress = page.state();

  page = loadPage(input); await settle();
  page.fill('192.168.1.82');
  page.els.bambuForm.fire('submit'); await settle();
  out.goodAddressWaiting = page.state();
  page.answer(SAVED); await settle();
  out.goodAddressSaved = page.state();

  page = loadPage(input); await settle();
  page.fill('192.168.1.83');
  page.els.bambuForm.fire('submit'); await settle();
  page.answer(NO_PRINTER); await settle();
  out.noPrinter = page.state();
  page.els.saveAnywayBtn.fire('click'); await settle();
  out.savedAnyway = page.state();

  // The address is changed while the scanner is still checking the old one.
  // A real browser cannot do this to a locked field; the page must not rely
  // on that alone.
  page = loadPage(input); await settle();
  page.fill('192.168.1.83');
  page.els.bambuForm.fire('submit'); await settle();
  page.els.bambu_host.value = '192.168.1.99';
  page.els.bambuForm.fire('input');
  page.answer(NO_PRINTER); await settle();
  out.editedDuringCheck = page.state();
  page.els.saveAnywayBtn.fire('click'); await settle();
  out.editedDuringCheckThenAnyway = page.state();

  page = loadPage(input); await settle();
  page.fill('192.168.1.83');
  page.els.bambuForm.fire('submit'); await settle();
  page.answer(NO_PRINTER); await settle();
  page.els.bambu_host.value = '192.168.1.99';
  page.els.bambuForm.fire('input');
  out.editedAfterFailure = page.state();
  page.els.saveAnywayBtn.fire('click'); await settle();
  out.editedAfterFailureThenAnyway = page.state();
  page.els.bambuForm.fire('submit'); await settle();
  out.editedAfterFailureThenSave = page.state();

  page = loadPage(input); await settle();
  page.fill('p3c.local');
  page.els.bambuForm.fire('submit'); await settle();
  page.answer({ status: 400, body: { success: false, error: 'host is required and must be a string' } }); await settle();
  out.refusedByScanner = page.state();

  // scenarios: name -> [status answers]. The first is what the page gets when
  // it loads, each further one is a later poll; the card is read after each.
  out.trays = {};
  for (const [name, answers] of Object.entries(input.scenarios || {})) {
    page = loadPage(input, answers[0]); await settle();
    const seen = [page.trayCard()];
    // {release: i} answers the i-th poll that was given {hold: answer}.
    for (const answer of answers.slice(1)) {
      if (answer && answer.release !== undefined) page.release(answer.release);
      else page.poll(answer);
      await settle();
      seen.push(page.trayCard());
    }
    out.trays[name] = seen;
  }

  console.log(JSON.stringify(out));
}

let text = '';
process.stdin.on('data', chunk => { text += chunk; });
process.stdin.on('end', () => { run(JSON.parse(text)).catch(e => { console.error(e); process.exit(1); }); });
