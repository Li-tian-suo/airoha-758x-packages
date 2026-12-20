// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha xPON — Deep SoC & Hardware Diagnostics tab:
//   - FE / PCS / PPE / BOSA / QDMA telemetry via airoha-soc-ctl --json
//   - EIP-93 hardware crypto sysfs (kat_passed, ops_enc, ops_dec, timeouts)
//   - xPON recovery_status counters
//   - Live thermal_zone* and hwmon sensor readings
//   - Non-secret JSON diagnostic snapshot download

'use strict';
'require view';
'require poll';
'require rpc';

var callDiagnostics = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'diagnostics',
	params: []
});

var CSS = [
	'.ai-pon { --ai-card-bg: rgba(127,127,127,0.08); --ai-card-border: rgba(127,127,127,0.28); --ai-ok: #1a7f37; --ai-warn: #9a6700; --ai-bad: #cf222e; --ai-accent: #0969da; --ai-muted: rgba(110,118,129,0.95); color: inherit; line-height: 1.45; max-width: 1200px; }',
	'@media (prefers-color-scheme: dark) { .ai-pon { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); } }',
	'html.dark .ai-pon, body.dark .ai-pon, [data-theme="dark"] .ai-pon, [data-bs-theme="dark"] .ai-pon { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); }',
	'.ai-pon h3.ai-heading { font-size: 1.02em; font-weight: 600; margin: 0 0 8px 0; color: inherit; background: none; border: 0; padding: 0; }',
	'.ai-pon .ai-section { margin: 0 0 16px 0; }',
	'.ai-pon .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; box-sizing: border-box; }',
	'.ai-pon .ai-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(165px, 1fr)); gap: 8px; }',
	'.ai-pon .ai-metric-label { font-size: 0.78em; opacity: 0.8; margin-bottom: 2px; }',
	'.ai-pon .ai-metric-value { font-size: 1.12em; font-weight: 600; font-variant-numeric: tabular-nums; overflow-wrap: anywhere; }',
	'.ai-pon .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.8em; line-height: 1.5; white-space: nowrap; }',
	'.ai-pon .ai-ok { color: var(--ai-ok); } .ai-pon .ai-warn { color: var(--ai-warn); } .ai-pon .ai-bad { color: var(--ai-bad); } .ai-pon .ai-muted { color: var(--ai-muted); } .ai-pon .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-pon .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-bottom: 8px; }',
	'.ai-pon .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-pon pre.ai-raw { margin: 0; padding: 8px; font-size: 12px; overflow-x: auto; background: rgba(127,127,127,0.08); border-radius: 4px; max-height: 260px; }',
	'.ai-pon .ai-table-wrap { overflow-x: auto; }',
	'.ai-pon table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-pon table.ai-table th, .ai-pon table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-pon table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }'
].join('\n');

function isNum(v) { return typeof v === 'number' && isFinite(v); }
function fill(node, children) { node.textContent = ''; for (var i = 0; i < children.length; i++) node.appendChild(children[i]); }
function badge(text, cls) { return E('span', { 'class': 'ai-badge ' + (cls || '') }, text); }
function metric(label, val, cls) {
	return E('div', { 'class': 'ai-card' }, [
		E('div', { 'class': 'ai-metric-label' }, label),
		E('div', { 'class': 'ai-metric-value' + (val == null ? ' ai-unavailable' : '') + (cls ? ' ' + cls : '') }, val == null ? _('unavailable') : val)
	]);
}
function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { '__rpcError': (err && err.message) ? err.message : '' };
	});
}

function renderKvTable(obj) {
	if (!obj || typeof obj !== 'object')
		return E('div', { 'class': 'ai-hint' }, _('unavailable'));
	var keys = Object.keys(obj);
	if (keys.length === 0)
		return E('div', { 'class': 'ai-hint' }, _('no data'));
	var rows = keys.map(function(k) {
		var v = obj[k];
		var text = (v !== null && typeof v === 'object') ? JSON.stringify(v) : String(v);
		return E('tr', {}, [E('th', {}, k), E('td', {}, text)]);
	});
	return E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [E('tbody', {}, rows)]));
}

return view.extend({
	render: function() {
		var lastData = null;

		var updatedEl = E('span', { 'class': 'ai-muted' });
		var cryptoCards = E('div', { 'class': 'ai-grid' });
		var recoveryCards = E('div', { 'class': 'ai-grid' });
		var thermalCards = E('div', { 'class': 'ai-grid' });
		var hwmonBox = E('div', {});
		var bosaCards = E('div', { 'class': 'ai-grid' });
		var ppeCards = E('div', { 'class': 'ai-grid' });
		var feBox = E('div', {});
		var pcsBox = E('div', {});
		var rawPre = E('pre', { 'class': 'ai-raw' });

		var dlBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-action' }, _('Download JSON snapshot'));

		dlBtn.addEventListener('click', function() {
			var payload = JSON.stringify(lastData || {}, null, 2);
			var url = URL.createObjectURL(new Blob([payload], { type: 'application/json;charset=utf-8' }));
			var a = document.createElement('a');
			a.href = url;
			a.download = 'airoha-pon-diagnostics.json';
			document.body.appendChild(a);
			a.click();
			document.body.removeChild(a);
			setTimeout(function() { URL.revokeObjectURL(url); }, 1000);
		});

		function applyDiag(res) {
			if (!res || res.__rpcError)
				return;
			lastData = res;

			/* EIP-93 Hardware Crypto */
			if (res.eip93 && res.eip93.ok && res.eip93.data) {
				var c = res.eip93.data;
				var katNode = typeof c.kat_passed === 'boolean'
					? badge(c.kat_passed ? _('PASS') : _('FAIL'), c.kat_passed ? 'ai-ok' : 'ai-bad')
					: E('span', { 'class': 'ai-unavailable' }, _('unavailable'));
				fill(cryptoCards, [
					E('div', { 'class': 'ai-card' }, [E('div', { 'class': 'ai-metric-label' }, 'EIP-93 KAT'), E('div', { 'class': 'ai-metric-value' }, [katNode])]),
					metric(_('Encrypt ops'), isNum(c.ops_enc) ? String(c.ops_enc) : null),
					metric(_('Decrypt ops'), isNum(c.ops_dec) ? String(c.ops_dec) : null),
					metric(_('Timeouts'), isNum(c.timeouts) ? String(c.timeouts) : null, c.timeouts > 0 ? 'ai-bad' : null)
				]);
			}
			else {
				fill(cryptoCards, [metric('EIP-93 (1fb70000.crypto)', null)]);
			}

			/* xPON recovery_status */
			if (res.recovery && res.recovery.ok && res.recovery.data) {
				var rv = res.recovery.data;
				var rc = [];
				Object.keys(rv).forEach(function(k) {
					rc.push(metric(k, String(rv[k]), (/timeout|strike|overrun/.test(k) && Number(rv[k]) > 0) ? 'ai-warn' : null));
				});
				fill(recoveryCards, rc);
			}
			else {
				fill(recoveryCards, [metric('recovery_status', null)]);
			}

			/* Thermal zones */
			var ths = Array.isArray(res.thermals) ? res.thermals : [];
			if (ths.length > 0) {
				fill(thermalCards, ths.map(function(t) {
					var cls = null;
					if (isNum(t.temp_c))
						cls = t.temp_c >= 85 ? 'ai-bad' : (t.temp_c >= 75 ? 'ai-warn' : 'ai-ok');
					return metric((t.type || t.zone), isNum(t.temp_c) ? t.temp_c.toFixed(1) + ' °C' : null, cls);
				}));
			}
			else {
				fill(thermalCards, [metric(_('Thermal sensors'), null)]);
			}

			/* hwmon sensors */
			var hwm = Array.isArray(res.hwmon) ? res.hwmon : [];
			if (hwm.length > 0) {
				fill(hwmonBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
					E('thead', {}, E('tr', {}, [E('th', {}, _('Sensor chip')), E('th', {}, _('Channel')), E('th', {}, _('Value'))])),
					E('tbody', {}, hwm.map(function(h) {
						return E('tr', {}, [
							E('td', {}, h.chip || '-'),
							E('td', {}, h.label || '-'),
							E('td', {}, isNum(h.value) ? (h.value.toFixed(2) + (h.unit ? ' ' + h.unit : '')) : '-')
						]);
					}))
				]))]);
			}
			else {
				fill(hwmonBox, [E('div', { 'class': 'ai-hint' }, _('No hwmon sensor inputs reported.'))]);
			}

			/* BOSA */
			var b = (res.bosa && res.bosa.ok && res.bosa.data) ? res.bosa.data : null;
			fill(bosaCards, b ? [
				metric(_('BOSA vendor'), b.vendor),
				metric(_('Temperature'), isNum(b.temperature_c) ? b.temperature_c.toFixed(1) + ' °C' : null),
				metric(_('Voltage'), isNum(b.voltage_v) ? b.voltage_v.toFixed(3) + ' V' : null),
				metric(_('Bias'), isNum(b.bias_ma) ? b.bias_ma.toFixed(2) + ' mA' : null),
				metric(_('TX dBm'), isNum(b.tx_dbm) ? b.tx_dbm.toFixed(2) : null),
				metric(_('RX dBm'), isNum(b.rx_dbm) ? b.rx_dbm.toFixed(2) : null)
			] : [metric(_('BOSA'), null)]);

			/* PPE */
			var p = (res.ppe && res.ppe.ok && res.ppe.data) ? res.ppe.data : null;
			fill(ppeCards, p ? [
				metric(_('PPE entries'), isNum(p.entries) ? String(p.entries) : null),
				metric(_('SRAM entries'), isNum(p.sram_entries) ? String(p.sram_entries) : null),
				metric(_('DRAM entries'), isNum(p.dram_entries) ? String(p.dram_entries) : null),
				metric(_('Unbind age'), isNum(p.unbind_age) ? p.unbind_age + ' s' : null)
			] : [metric(_('PPE'), null)]);

			/* FE & PCS */
			fill(feBox, [res.fe && res.fe.ok ? renderKvTable(res.fe.data) : E('div', { 'class': 'ai-hint' }, (res.fe && res.fe.error) || _('unavailable'))]);
			fill(pcsBox, [res.pcs && res.pcs.ok ? renderKvTable(res.pcs.data) : E('div', { 'class': 'ai-hint' }, (res.pcs && res.pcs.error) || _('unavailable'))]);

			rawPre.textContent = JSON.stringify({
				caps: res.caps,
				fe: res.fe,
				pcs: res.pcs,
				qdma: res.qdma,
				eip93: res.eip93,
				recovery: res.recovery
			}, null, 2);
			updatedEl.textContent = _('Updated at') + ' ' + new Date().toLocaleTimeString();
		}

		function refresh() {
			return callSafe(callDiagnostics).then(applyDiag);
		}

		var content = E('div', { 'class': 'ai-pon' }, [
			E('style', {}, CSS),
			E('div', { 'class': 'ai-row' }, [dlBtn, updatedEl]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('EIP-93 Hardware Crypto Engine (1fb70000.crypto)')),
				cryptoCards
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Thermal Zones')),
				thermalCards
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('PHY & Board hwmon Sensors')),
				hwmonBox
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('xPON Recovery Counters (recovery_status)')),
				recoveryCards
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('BOSA Optical Diagnostics')),
				bosaCards
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('PPE Overview')),
				ppeCards
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Frame Engine (FE) Status')),
				feBox
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('PCS Status')),
				pcsBox
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Raw Non-Secret Diagnostics Snapshot')),
				rawPre,
				E('div', { 'class': 'ai-hint' }, _('Snapshot excludes passwords, LOID, and factory secrets.'))
			])
		]);

		refresh();
		poll.add(refresh, 5);
		return content;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
