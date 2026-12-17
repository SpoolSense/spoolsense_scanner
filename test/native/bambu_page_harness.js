// Runs the Bambu settings page script against a small stand-in for the
// browser and prints what each scenario did, as JSON. Driven by
// test_bambu_page_rules.py, which feeds {shared, page, elements} on stdin.
'use strict';
const vm = require('vm');

const NO_PRINTER = { status: 409, body: { success: false, error: 'No printer answers at 192.168.1.83.', check_failed: true } };
const SAVED = { status: 200, body: { success: true } };
const STORED = { enabled: 0, host: '', serial: '', access_code_set: false, flash_layout_ok: true };
const FIELDS = ['bambu_enabled', 'bambu_host', 'bambu_serial', 'bambu_code'];

function makeElement(id, hidden) {
  const classes = new Set(hidden ? ['hidden'] : []);
  const handlers = {};
  const el = {
    id, value: '', checked: false, placeholder: '', textContent: '', type: 'password',
    disabled: false, focused: false,
    get className() { return [...classes].join(' '); },
    set className(v) { classes.clear(); v.split(' ').filter(Boolean).forEach(c => classes.add(c)); },
    classList: {
      add: c => classes.add(c), remove: c => classes.delete(c), contains: c => classes.has(c),
      toggle: (c, on) => { (on === undefined ? !classes.has(c) : on) ? classes.add(c) : classes.delete(c); },
    },
    addEventListener(type, fn) { (handlers[type] = handlers[type] || []).push(fn); },
    fire(type) { (handlers[type] || []).forEach(fn => fn({ preventDefault() {} })); },
    focus() { el.focused = true; },
    getAttribute() { return null; },
  };
  return el;
}

// One loaded page. posts collects every POST body; each POST stays open until
// answer() is called, like a scanner that is still checking the printer.
function loadPage(input) {
  const els = {};
  input.elements.forEach(([id, hidden]) => { els[id] = makeElement(id, hidden); });
  els.saveBtn.disabled = true;
  const posts = [];
  const open = [];
  const context = {
    document: {
      getElementById(id) { if (!els[id]) throw new Error('no element ' + id); return els[id]; },
      querySelectorAll: () => [],
    },
    location: { pathname: '/bambu' },
    window: { location: { reload() {} } },
    setTimeout() {},
    fetch(url, options) {
      if (!options || options.method !== 'POST') {
        return Promise.resolve({ ok: true, status: 200, json: () => Promise.resolve(STORED) });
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

  console.log(JSON.stringify(out));
}

let text = '';
process.stdin.on('data', chunk => { text += chunk; });
process.stdin.on('end', () => { run(JSON.parse(text)).catch(e => { console.error(e); process.exit(1); }); });
