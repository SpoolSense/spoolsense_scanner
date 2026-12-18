#pragma once

// Bambu direct mode settings page served at GET /bambu (issue #387).
// Only the esp32s3devkitc_bambu build serves it: no other build references
// BAMBU_CONFIG_HTML_GZ, so the page adds nothing to their images.
// Field rules mirror src/BambuConfigRules.h; the server has the final word.
// test/native/test_bambu_page_rules.py runs this page's script under node:
// the address rule and its three messages against that header, and what Save
// and "Save anyway" send.

const char BAMBU_CONFIG_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width,initial-scale=1" />
  <title>Bambu Printer &mdash; SpoolSense</title>
  <link rel="stylesheet" href="/css/shared.css?v=)rawliteral" FIRMWARE_VERSION R"rawliteral(" />
  <style>
    .toggle-row{
      display:flex;align-items:center;justify-content:space-between;
      padding:12px 14px;border:1px solid var(--border);border-radius:12px;
      background:rgba(255,255,255,.02);
    }
    .toggle-label{font-size:14px;font-weight:700;color:#e5e7eb}
    .toggle-switch{position:relative;width:44px;height:24px;cursor:pointer}
    .toggle-switch input{opacity:0;width:0;height:0}
    .toggle-track{
      position:absolute;top:0;left:0;right:0;bottom:0;
      background:#23262f;border-radius:12px;border:1px solid var(--border);
      transition:background .2s;
    }
    .toggle-track:before{
      content:'';position:absolute;width:18px;height:18px;left:3px;top:2px;
      background:#fff;border-radius:50%;transition:transform .2s;
    }
    .toggle-switch input:checked+.toggle-track{background:var(--green);border-color:var(--green)}
    .toggle-switch input:checked+.toggle-track:before{transform:translateX(19px)}
    .pass-wrap{position:relative}
    .pass-wrap input{padding-right:48px}
    .pass-toggle{
      position:absolute;right:12px;top:50%;transform:translateY(-50%);
      background:none;border:none;color:var(--muted);cursor:pointer;
      font-size:12px;font-weight:700;padding:4px;
    }
  </style>
</head>
<body>
  <div class="wrap">
    <nav>
      <span class="nav-brand">SpoolSense</span>
      <a href="/">Home</a>
      <a href="/reader">Reader</a>
      <a href="/writer/openprinttag">OpenPrintTag</a>
      <a href="/writer/tigertag">TigerTag</a>
      <a href="/writer/opentag3d">OpenTag3D</a>
      <a href="/writer/openspool">OpenSpool</a>
      <a href="/register/uid">NFC+</a>
      <a href="/update">Update</a>
      <a href="/troubleshooting">Troubleshooting</a>
      <a href="/bambu">Bambu</a>
      <a href="/config">Config</a>
    </nav>

    <div id="layoutWarn" class="hidden" style="background:#f59e0b;color:#000;padding:12px 16px;border-radius:12px;margin-bottom:16px;font-weight:700;">
      This scanner still has the flash layout of the standard firmware.<br>
      <span style="font-weight:400;font-size:0.9em;">The Bambu firmware was installed over the air on top of it, so later updates will stop fitting. Install the Bambu firmware once over USB to fix this.</span>
    </div>

    <section id="trayCard" class="card hidden" style="margin-bottom:16px">
      <div class="card-head">
        <h2 class="card-title" style="font-size:18px">Filaments in the printer</h2>
        <p class="card-subtitle">What the printer reports for each slot, and the scanned spool linked to it.</p>
      </div>
      <div class="card-body">
        <div id="trayStale" class="hidden" role="status" style="padding:10px 14px;border-radius:10px;margin-bottom:12px;font-weight:700;font-size:14px;border:2px solid #f87171;color:#fecaca"></div>
        <div id="trayStaged" class="hidden" role="status" style="padding:10px 14px;border-radius:10px;margin-bottom:12px;font-weight:700;font-size:14px;background:#78350f;color:#fde68a"></div>
        <div id="trayMismatch" class="hidden" role="status" style="padding:10px 14px;border-radius:10px;margin-bottom:12px;font-weight:700;font-size:14px;border:2px solid #f59e0b;color:#fde68a"></div>
        <div id="trayList"></div>
        <div id="trayOmitted" class="hidden" role="status" style="margin-top:12px;color:var(--muted);font-size:13px"></div>
      </div>
    </section>

    <section class="card">
      <div class="card-head">
        <h1 class="card-title">Bambu Printer</h1>
        <p class="card-subtitle">Connect this scanner to a Bambu Lab printer on your local network. Device will reboot after saving.</p>
      </div>

      <div class="card-body">
        <div id="linkStatus" class="hidden" role="status" style="padding:10px 14px;border-radius:10px;margin-bottom:16px;font-weight:700;font-size:14px"></div>
        <form id="bambuForm">
          <section>
            <div class="toggle-row" style="margin-bottom:14px">
              <span id="bambu_enabled_label" class="toggle-label">Enable printer link</span>
              <label class="toggle-switch">
                <input id="bambu_enabled" type="checkbox" aria-labelledby="bambu_enabled_label" />
                <span class="toggle-track"></span>
              </label>
            </div>
            <div class="field">
              <label for="bambu_host">Printer IP address or host name</label>
              <input id="bambu_host" type="text" maxlength="63" placeholder="192.168.1.50" autocorrect="off" autocapitalize="off" spellcheck="false" aria-describedby="hostError" />
              <div id="hostError" class="hidden" role="alert" style="color:#fca5a5;font-size:13px;font-weight:700;margin-top:6px"></div>
              <div class="hint" style="margin-top:4px">Without http:// and without a port. A fixed IP address is the most reliable.</div>
            </div>
            <div class="grid-2" style="margin-top:14px">
              <div class="field">
                <label for="bambu_serial">Serial number</label>
                <input id="bambu_serial" type="text" maxlength="31" autocorrect="off" autocapitalize="off" spellcheck="false" />
                <div class="hint" style="margin-top:4px">Letters and digits, exactly as the printer shows it.</div>
              </div>
              <div class="field">
                <label for="bambu_code">LAN access code</label>
                <div class="pass-wrap">
                  <input id="bambu_code" type="password" maxlength="15" placeholder="From the printer's network settings" autocomplete="off" autocorrect="off" autocapitalize="off" spellcheck="false" />
                  <button type="button" class="pass-toggle" onclick="togglePass('bambu_code',this)">Show</button>
                </div>
                <div class="hint" style="margin-top:4px">Stored on the scanner and never shown again.</div>
              </div>
            </div>
          </section>

          <div id="saveResult" class="hidden"></div>

          <div class="actions">
            <button type="submit" class="btn-primary" id="saveBtn" disabled>Save &amp; Reboot</button>
            <button type="button" class="btn-secondary hidden" id="saveAnywayBtn">Save anyway</button>
          </div>
        </form>
      </div>
    </section>

    <div class="footer-note">Settings are saved to NVS and persist across OTA updates.</div>
  </div>

  <script src="/js/shared.js?v=)rawliteral" FIRMWARE_VERSION R"rawliteral("></script>
  <script>
    function togglePass(id, btn) {
      var el = document.getElementById(id);
      if (el.type === 'password') { el.type = 'text'; btn.textContent = 'Hide'; }
      else { el.type = 'password'; btn.textContent = 'Show'; }
    }

    function showResult(text, type) {
      var result = document.getElementById('saveResult');
      result.textContent = text;
      result.className = 'result ' + type;
    }

    var codeStored = false;

    api('/api/bambu/config').then(function(cfg) {
      document.getElementById('bambu_enabled').checked = !!cfg.enabled;
      document.getElementById('bambu_host').value = cfg.host || '';
      document.getElementById('bambu_serial').value = cfg.serial || '';
      codeStored = !!cfg.access_code_set;
      if (codeStored) document.getElementById('bambu_code').placeholder = '(set) Leave blank to keep';
      if (cfg.flash_layout_ok === false) document.getElementById('layoutWarn').classList.remove('hidden');
      // Saving replaces host and serial, so the button stays off until the
      // stored values are in the form.
      document.getElementById('saveBtn').disabled = false;
    }).catch(function() {
      showResult('Could not load the current settings. Reload the page to try again.', 'error');
    });

    function unitName(ams) {
      if (ams >= 0 && ams <= 3) return 'AMS ' + (ams + 1);
      if (ams === 33) return 'AMS 3P';
      if (ams === 254 || ams === 255) return 'External';
      return 'Unit ' + ams;
    }

    function clock(seconds) {
      var s = Math.max(0, Math.floor(Number(seconds) || 0));
      return Math.floor(s / 60) + ':' + ('0' + (s % 60)).slice(-2);
    }

    function trayPart(row, cls, text) {
      var part = document.createElement('span');
      part.className = cls;
      part.textContent = text;
      row.appendChild(part);
      return part;
    }

    // What the printer is feeding from now, only while a print runs, and the
    // grams that tray has used so far when the scanner has counted them. A
    // print with no usage table, or one the scanner did not see start, still
    // runs: it gets the badge without grams.
    function trayUse(tray, print) {
      if (!print || !tray.active) return null;
      var counted = print.phase === 'fetching' || print.phase === 'tracking';
      if (!counted && print.phase !== 'no_table' && !print.untracked) return null;
      var used = null;
      if (counted) {
        (print.trays || []).forEach(function(t) {
          if (t.ams === tray.ams && t.slot === tray.slot && typeof t.grams === 'number') used = t.grams;
        });
      }
      return { grams: used };
    }

    function validColor(c) { return /^[0-9A-Fa-f]{6}$/.test(c || ''); }

    // The linked spool differs from what the printer has set. Only a present
    // tray can be flagged, and only the two flags the page knows count.
    function trayFlags(tray) {
      var flags = [];
      if (!tray.present || !tray.mismatch || !tray.mismatch.length) return flags;
      if (tray.mismatch.indexOf('material') !== -1) flags.push('material');
      if (tray.mismatch.indexOf('color') !== -1) flags.push('color');
      return flags;
    }

    function trayWarning(tray, flags) {
      var lines = [];
      if (flags.indexOf('material') !== -1) {
        lines.push(tray.type && tray.spool_type
          ? 'the printer has ' + tray.type + ' set, the spool is ' + tray.spool_type
          : "the printer's material differs from the spool's");
      }
      if (flags.indexOf('color') !== -1) lines.push("the printer's colour differs from the spool's");
      return '! ' + lines.map(function(l) { return 'Check: ' + l; }).join('. ');
    }

    function trayRow(tray, print) {
      var row = document.createElement('div');
      row.className = 'tray-row';
      row.style.cssText = 'display:flex;flex-wrap:wrap;align-items:center;gap:6px 10px;padding:8px 0;border-top:1px solid var(--border)';
      if (!tray.present) row.style.opacity = '0.5';

      var swatch = document.createElement('span');
      swatch.className = 'tray-swatch';
      swatch.style.cssText = 'flex:none;width:22px;height:22px;border-radius:50%;box-sizing:border-box;border:2px solid #9ca3af';
      if (tray.present && validColor(tray.color)) swatch.style.background = '#' + tray.color;
      swatch.setAttribute('title', 'Printer colour');
      row.appendChild(swatch);
      if (tray.present && tray.uid && validColor(tray.spool_color)) {
        var spoolSwatch = document.createElement('span');
        spoolSwatch.className = 'tray-spool-swatch';
        spoolSwatch.style.cssText = swatch.style.cssText;
        spoolSwatch.style.background = '#' + tray.spool_color;
        spoolSwatch.setAttribute('title', 'Spool colour');
        row.appendChild(spoolSwatch);
        trayPart(row, 'tray-swatch-caption', 'printer / spool').style.cssText = 'font-size:11px;color:var(--muted)';
      }

      trayPart(row, 'tray-slot', 'Slot ' + tray.slot).style.fontWeight = '700';
      if (tray.present) trayPart(row, 'tray-type', tray.type ? tray.type : 'Unknown filament');

      var use = trayUse(tray, print);
      if (use) {
        var badge = trayPart(row, 'tray-badge', 'Printing');
        badge.style.cssText = 'background:#14532d;color:#bbf7d0;border-radius:8px;padding:2px 8px;font-size:12px;font-weight:700';
        if (use.grams !== null) trayPart(row, 'tray-used', 'used ' + use.grams.toFixed(1) + ' g');
      }

      var spool = 'Empty';
      if (tray.present) {
        if (!tray.uid) spool = 'No spool scanned';
        else if (typeof tray.grams_left === 'number' && tray.grams_left >= 0) spool = Math.round(tray.grams_left) + ' g left';
        else spool = 'Spool linked';
      }
      var spoolEl = trayPart(row, 'tray-spool', spool);
      spoolEl.style.cssText = 'margin-left:auto;color:var(--muted);font-size:14px';

      var flags = trayFlags(tray);
      if (flags.length) {
        var warn = trayPart(row, 'tray-warn', trayWarning(tray, flags));
        warn.style.cssText = 'flex-basis:100%;color:#fde68a;font-size:13px;font-weight:700;border-left:3px solid #f59e0b;padding-left:8px';
      }
      return row;
    }

    // Rebuilds the list from the answer. Text only: tray types come from the
    // printer, so nothing from the answer is ever parsed as markup.
    function renderTrays(st) {
      var card = document.getElementById('trayCard');
      var trays = (st && st.printer_trays) || [];
      if (!trays.length && !(st && st.staged)) { card.classList.add('hidden'); return; }

      var staged = document.getElementById('trayStaged');
      if (st.staged) {
        staged.textContent = 'Scanned ' + (st.staged.type ? st.staged.type + ' ' : '') +
          'spool: put it in a tray now (' + clock(st.staged.seconds_left) + ' left)';
        staged.classList.remove('hidden');
      } else {
        staged.classList.add('hidden');
      }

      var flagged = trays.filter(function(t) { return trayFlags(t).length > 0; }).length;
      var summary = document.getElementById('trayMismatch');
      if (flagged) {
        summary.textContent = '! ' + (flagged === 1 ? '1 tray does not match its spool'
                                                    : flagged + ' trays do not match their spools');
        summary.classList.remove('hidden');
      } else {
        summary.classList.add('hidden');
      }

      var list = document.getElementById('trayList');
      list.textContent = '';
      var unit = null;
      trays.forEach(function(tray) {
        if (tray.ams !== unit) {
          unit = tray.ams;
          var head = document.createElement('div');
          head.className = 'tray-unit';
          head.textContent = unitName(unit);
          head.style.cssText = 'margin-top:12px;font-size:12px;font-weight:800;letter-spacing:.06em;text-transform:uppercase;color:var(--muted)';
          list.appendChild(head);
        }
        list.appendChild(trayRow(tray, st.print));
      });
      var omitted = document.getElementById('trayOmitted');
      var more = Number(st.trays_omitted) || 0;
      if (more > 0) {
        omitted.textContent = more === 1 ? '1 more tray is not shown' : more + ' more trays are not shown';
        omitted.classList.remove('hidden');
      } else {
        omitted.classList.add('hidden');
      }
      card.classList.remove('hidden');
    }

    var STATUS_COLORS = { good: ['#14532d', '#bbf7d0'], waiting: ['#1e3a8a', '#bfdbfe'], problem: ['#7f1d1d', '#fecaca'] };

    function showLinkStatus(level, text) {
      var box = document.getElementById('linkStatus');
      var colors = STATUS_COLORS[level];
      if (!colors) { box.classList.add('hidden'); return; }
      box.textContent = text;
      box.style.background = colors[0];
      box.style.color = colors[1];
      box.classList.remove('hidden');
    }

    // The last trays stay on screen, said in words to be old; the countdown
    // goes, since nobody knows any more whether the scan still waits.
    function showStatusUnavailable() {
      showLinkStatus('problem', 'Printer status unavailable: the scanner did not answer. Trying again.');
      document.getElementById('trayStaged').classList.add('hidden');
      var stale = document.getElementById('trayStale');
      stale.textContent = '! Status unavailable. These trays may be out of date.';
      stale.classList.remove('hidden');
    }

    // A poll that is still out when the next one starts may answer after it:
    // only an answer newer than the one on screen is used.
    var pollsSent = 0, pollShown = 0;

    function refreshLinkStatus() {
      var poll = ++pollsSent;
      api('/api/bambu/status').then(function(st) {
        if (poll < pollShown) return;
        pollShown = poll;
        // The scanner answered, but the trays are the last the printer sent
        // while it was connected.
        var stale = document.getElementById('trayStale');
        if (st.connected === false) {
          stale.textContent = '! Printer not connected. These trays may be out of date.';
          stale.classList.remove('hidden');
        } else {
          stale.classList.add('hidden');
        }
        renderTrays(st);
        showLinkStatus(st.level, st.text);
      }).catch(function() {
        if (poll < pollShown) return;
        pollShown = poll;
        showStatusUnavailable();
      });
    }
    refreshLinkStatus();
    setInterval(refreshLinkStatus, 5000);

    var HOST_FORMAT = 'Printer host must be a name or IP address, without http:// or a port (max 63 characters)';
    var HOST_NOT_AN_IP = 'That is not a complete IP address. It needs four numbers from 0 to 255 with dots between them, like 192.168.1.82.';
    var HOST_LEADING_ZERO = 'Write the IP address without leading zeros, like 192.168.1.82.';

    // Same rule and same messages as hostError() in BambuConfigRules.h: a value
    // that ends in a number, or is only digits and dots, must be a whole IP address.
    function hostProblem(host) {
      if (!/^[A-Za-z0-9._-]{1,63}$/.test(host)) return HOST_FORMAT;
      var parts = host.split('.');
      var empty = parts.indexOf('') !== -1;
      var ip = /^[0-9]+$/.test(parts[parts.length - 1]) || /^[0-9.]+$/.test(host);
      if (!ip) return (empty || /^-|-$/.test(host)) ? HOST_FORMAT : '';
      if (empty || parts.length !== 4) return HOST_NOT_AN_IP;
      var zero = false;
      for (var i = 0; i < 4; i++) {
        if (!/^[0-9]{1,3}$/.test(parts[i]) || Number(parts[i]) > 255) return HOST_NOT_AN_IP;
        if (parts[i].length > 1 && parts[i].charAt(0) === '0') zero = true;
      }
      return zero ? HOST_LEADING_ZERO : '';
    }

    // Shows the problem right under the address field. True while it is wrong.
    function showHostProblem() {
      var host = document.getElementById('bambu_host').value.trim();
      var problem = host ? hostProblem(host) : '';
      var el = document.getElementById('hostError');
      el.textContent = problem;
      el.classList.toggle('hidden', !problem);
      return !!problem;
    }

    // The other rules of BambuConfigRules.h, so a typo is caught before the reboot.
    function validate(body) {
      if (body.serial && !/^[A-Za-z0-9]+$/.test(body.serial))
        return 'Serial number must be letters and digits only.';
      if (body.access_code && !/^[\x21-\x7E]+$/.test(body.access_code))
        return 'Access code must not contain spaces.';
      if (body.enabled && !(body.host && body.serial && (body.access_code || codeStored)))
        return 'Printer host, serial number and access code are required to enable the printer link.';
      return '';
    }

    var FIELD_IDS = ['bambu_enabled', 'bambu_host', 'bambu_serial', 'bambu_code'];

    // The values the scanner checked and found no printer for. "Save anyway"
    // sends exactly these, never what the form holds by then: an address that
    // was typed in later has not been checked by anyone.
    var uncheckedOffer = null;

    function withdrawOffer() {
      uncheckedOffer = null;
      document.getElementById('saveAnywayBtn').classList.add('hidden');
    }

    // The fields are locked while a request is out, so what comes back is
    // about the values still on screen.
    function setBusy(busy, label) {
      var btn = document.getElementById('saveBtn');
      btn.disabled = busy;
      btn.textContent = busy ? label : 'Save & Reboot';
      document.getElementById('saveAnywayBtn').disabled = busy;
      FIELD_IDS.forEach(function(id) { document.getElementById(id).disabled = busy; });
    }

    function readForm() {
      return {
        enabled: document.getElementById('bambu_enabled').checked ? 1 : 0,
        host: document.getElementById('bambu_host').value.trim(),
        serial: document.getElementById('bambu_serial').value.trim(),
        access_code: document.getElementById('bambu_code').value.trim()
      };
    }

    function sameValues(a, b) {
      return a.enabled === b.enabled && a.host === b.host && a.serial === b.serial &&
             a.access_code === b.access_code;
    }

    // values: what readForm() gave. anyway: the scanner found no printer for
    // exactly these values and the user chose to save them all the same.
    function send(values, anyway) {
      var body = {
        enabled: values.enabled, host: values.host, serial: values.serial,
        access_code: values.access_code
      };
      if (anyway) body.skip_check = true;
      withdrawOffer();
      setBusy(true, (body.enabled && !anyway) ? 'Checking the printer...' : 'Saving...');

      fetch('/api/bambu/config', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body)
      }).then(function(res) {
        return res.json().then(function(data) { return { ok: res.ok, data: data || {} }; });
      }).then(function(reply) {
        if (reply.ok && reply.data.success) {
          showResult('Settings saved! Rebooting in 3 seconds...', 'success');
          setTimeout(function() {
            document.getElementById('saveResult').textContent += '\nReloading page in 10 seconds...';
          }, 3000);
          setTimeout(function() { window.location.reload(); }, 13000);
          return;
        }
        setBusy(false);
        if (reply.data.check_failed !== true) {
          showResult(reply.data.error || 'Failed to save settings', 'error');
          return;
        }
        if (!sameValues(readForm(), values)) {
          showResult('The settings were changed while the printer was being checked. Nothing was saved. Choose Save to check them again.', 'error');
          return;
        }
        uncheckedOffer = values;
        document.getElementById('saveAnywayBtn').classList.remove('hidden');
        showResult((reply.data.error || 'The printer could not be checked.') +
                   '\nNothing was saved. If the printer is only switched off, choose Save anyway.',
                   'error');
      }).catch(function() {
        setBusy(false);
        showResult('The scanner did not answer. Check that it is on, then try again.', 'error');
      });
    }

    function save() {
      if (showHostProblem()) {
        document.getElementById('bambu_host').focus();
        return;
      }
      var values = readForm();
      var problem = validate(values);
      if (problem) { showResult(problem, 'error'); return; }
      send(values, false);
    }

    document.getElementById('bambu_host').addEventListener('change', showHostProblem);
    document.getElementById('bambu_host').addEventListener('input', function() {
      if (!document.getElementById('hostError').classList.contains('hidden')) showHostProblem();
    });

    // Once the form changes, the offer goes away with its message and the
    // next save is checked again.
    ['input', 'change'].forEach(function(type) {
      document.getElementById('bambuForm').addEventListener(type, function() {
        if (!uncheckedOffer) return;
        withdrawOffer();
        document.getElementById('saveResult').className = 'hidden';
      });
    });

    document.getElementById('bambuForm').addEventListener('submit', function(e) {
      e.preventDefault();
      save();
    });
    document.getElementById('saveAnywayBtn').addEventListener('click', function() {
      if (uncheckedOffer) send(uncheckedOffer, true);
    });
  </script>
</body>
</html>
)rawliteral";
