#pragma once

// Bambu direct mode settings page served at GET /bambu (issue #387).
// Only the esp32s3devkitc_bambu build serves it: no other build references
// BAMBU_CONFIG_HTML_GZ, so the page adds nothing to their images.
// Field rules mirror src/BambuConfigRules.h; the server has the final word.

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
              <input id="bambu_host" type="text" maxlength="63" placeholder="192.168.1.50" autocorrect="off" autocapitalize="off" spellcheck="false" />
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

    // Same rules as BambuConfigRules.h, so a typo is caught before the reboot.
    function validate(body) {
      if (body.host && !/^[A-Za-z0-9_]([A-Za-z0-9._-]*[A-Za-z0-9_])?$/.test(body.host))
        return 'Printer host must be a name or IP address, without http:// or a port.';
      if (body.serial && !/^[A-Za-z0-9]+$/.test(body.serial))
        return 'Serial number must be letters and digits only.';
      if (body.access_code && !/^[\x21-\x7E]+$/.test(body.access_code))
        return 'Access code must not contain spaces.';
      if (body.enabled && !(body.host && body.serial && (body.access_code || codeStored)))
        return 'Printer host, serial number and access code are required to enable the printer link.';
      return '';
    }

    document.getElementById('bambuForm').addEventListener('submit', function(e) {
      e.preventDefault();
      var btn = document.getElementById('saveBtn');
      var body = {
        enabled: document.getElementById('bambu_enabled').checked ? 1 : 0,
        host: document.getElementById('bambu_host').value.trim(),
        serial: document.getElementById('bambu_serial').value.trim(),
        access_code: document.getElementById('bambu_code').value.trim()
      };

      var problem = validate(body);
      if (problem) { showResult(problem, 'error'); return; }

      btn.disabled = true;
      btn.textContent = 'Saving...';

      api('/api/bambu/config', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body)
      }).then(function() {
        showResult('Settings saved! Rebooting in 3 seconds...', 'success');
        setTimeout(function() {
          document.getElementById('saveResult').textContent += '\nReloading page in 10 seconds...';
        }, 3000);
        setTimeout(function() { window.location.reload(); }, 13000);
      }).catch(function(err) {
        btn.disabled = false;
        btn.textContent = 'Save & Reboot';
        showResult(err.message || 'Failed to save settings', 'error');
      });
    });
  </script>
</body>
</html>
)rawliteral";
