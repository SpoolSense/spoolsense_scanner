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

    <section class="card">
      <div class="card-head">
        <h1 class="card-title">Bambu Printer</h1>
        <p class="card-subtitle">Connect this scanner to a Bambu Lab printer on your local network. Device will reboot after saving.</p>
      </div>

      <div class="card-body">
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
