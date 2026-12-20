// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha xPON — OMCI & Factory Identity Inspector + Safe Override Manager.
// Compares factory /etc/board.json and live xPON auth metadata against
// /etc/airoha/omci-identity.conf without ever reading or exposing passwords.

'use strict';
'require view';
'require rpc';

var callIdentity = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'identity',
	params: []
});

var callSetIdentity = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setIdentity',
	params: [
		'vendor_profile',
		'vendor_id', 'vendor_name', 'serial_hex',
		'equipment_id', 'version', 'loid', 'reg_id',
		'mac', 'bosa_vendor'
	]
});

var CSS = [
	'.ai-pon { --ai-card-bg: rgba(127,127,127,0.08); --ai-card-border: rgba(127,127,127,0.28); --ai-ok: #1a7f37; --ai-warn: #9a6700; --ai-bad: #cf222e; --ai-accent: #0969da; --ai-muted: rgba(110,118,129,0.95); color: inherit; line-height: 1.45; max-width: 1200px; }',
	'@media (prefers-color-scheme: dark) { .ai-pon { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); } }',
	'html.dark .ai-pon, body.dark .ai-pon, [data-theme="dark"] .ai-pon, [data-bs-theme="dark"] .ai-pon { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); }',
	'.ai-pon h3.ai-heading { font-size: 1.02em; font-weight: 600; margin: 0 0 8px 0; color: inherit; background: none; border: 0; padding: 0; }',
	'.ai-pon .ai-section { margin: 0 0 16px 0; }',
	'.ai-pon .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; box-sizing: border-box; }',
	'.ai-pon .ai-form-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(195px, 1fr)); gap: 8px 12px; align-items: end; }',
	'.ai-pon .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 0; }',
	'.ai-pon .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-pon .ai-input { width: 100%; min-width: 0; box-sizing: border-box; }',
	'.ai-pon .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.8em; line-height: 1.5; white-space: nowrap; }',
	'.ai-pon .ai-ok { color: var(--ai-ok); } .ai-pon .ai-warn { color: var(--ai-warn); } .ai-pon .ai-bad { color: var(--ai-bad); } .ai-pon .ai-accent { color: var(--ai-accent); } .ai-pon .ai-muted { color: var(--ai-muted); } .ai-pon .ai-unavailable { color: var(--ai-muted); font-style: italic; }',
	'.ai-pon .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 8px; }',
	'.ai-pon .ai-msg { font-size: 0.85em; } .ai-pon .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-pon .ai-table-wrap { overflow-x: auto; }',
	'.ai-pon table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-pon table.ai-table th, .ai-pon table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-pon table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }'
].join('\n');

function fill(node, children) { node.textContent = ''; for (var i = 0; i < children.length; i++) node.appendChild(children[i]); }
function badge(text, cls) { return E('span', { 'class': 'ai-badge ' + (cls || '') }, text); }
function field(label, input) { return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]); }
function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { '__rpcError': (err && err.message) ? err.message : '' };
	});
}

return view.extend({
	render: function() {
		var compareBox = E('div', {});
		var factoryBox = E('div', {});
		var saveMsg = E('span', { 'class': 'ai-msg' });
		var overridePathHint = E('div', { 'class': 'ai-hint' });

		var inProfile = E('select', { 'class': 'ai-input cbi-input-select' });
		var inVendorId = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '4', 'placeholder': 'HWTC' });
		var inVendorName = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '64', 'placeholder': 'Huawei' });
		var inSerialHex = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '16', 'placeholder': '0011223344556677' });
		var inEquipId = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '20', 'placeholder': 'AIROHA-OPEN-ONU' });
		var inVersion = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '32', 'placeholder': '1.0.0' });
		var inLoid = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '64', 'placeholder': 'user@isp' });
		var inRegId = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '10', 'placeholder': '0' });
		var inMac = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '17', 'placeholder': '02:00:00:00:00:01' });
		var inBosaVendor = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '32', 'placeholder': 'e.g. UX3363' });
		var saveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Save identity overrides'));

		function setMsg(text, cls) {
			saveMsg.textContent = text || '';
			saveMsg.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function applyData(res) {
			if (!res || res.__rpcError) {
				fill(compareBox, [E('div', { 'class': 'ai-bad' }, _('Failed to load identity information.'))]);
				return;
			}
			var profiles = Array.isArray(res.available_profiles) ? res.available_profiles : ['auto', 'huawei', 'zte', 'nokia', 'bell', 'generic'];
			inProfile.textContent = '';
			profiles.forEach(function(p) {
				inProfile.appendChild(E('option', { 'value': p }, p));
			});

			var fac = (res.factory && res.factory.ok && res.factory.data) ? res.factory.data : {};
			var auth = (res.auth && res.auth.ok && res.auth.data) ? res.auth.data : {};
			var omci = (res.omci && res.omci.ok && res.omci.data) ? res.omci.data : {};
			var ov = omci.identity || {};

			inProfile.value = omci.vendor_profile || 'auto';
			inVendorId.value = ov.vendor_id || '';
			inVendorName.value = ov.vendor_name || '';
			inSerialHex.value = ov.serial_hex || '';
			inEquipId.value = ov.equipment_id || '';
			inVersion.value = ov.version || '';
			inLoid.value = ov.loid || '';
			inRegId.value = ov.reg_id || '';
			inMac.value = ov.mac || '';
			inBosaVendor.value = ov.bosa_vendor || '';

			overridePathHint.textContent = _('Override file') + ': ' + (omci.identity_override || '/etc/airoha/omci-identity.conf') +
				' · ' + _('Password in override file') + ': ' + (omci.password_present ? _('present (preserved untouched, never shown)') : _('not set'));

			var macText = '-';
			if (fac.macs) {
				var parts = [];
				Object.keys(fac.macs).sort().forEach(function(k) {
					if (fac.macs[k]) parts.push(k + '=' + fac.macs[k]);
				});
				if (parts.length) macText = parts.join(', ');
			}
			fill(factoryBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
				E('tbody', {}, [
					E('tr', {}, [E('th', {}, _('Model')), E('td', {}, fac.model || _('unavailable'))]),
					E('tr', {}, [E('th', {}, _('Board ID')), E('td', {}, fac.board_name || _('unavailable'))]),
					E('tr', {}, [E('th', {}, _('Factory MACs (/etc/board.json)')), E('td', {}, macText)]),
					E('tr', {}, [E('th', {}, _('OMCI daemon')), E('td', {}, typeof omci.enabled === 'boolean' ? badge(omci.enabled ? _('enabled') : _('disabled'), omci.enabled ? 'ai-ok' : 'ai-muted') : _('unavailable'))]),
					E('tr', {}, [E('th', {}, _('Active vendor profile')), E('td', {}, omci.vendor_profile || 'auto')])
				])
			]))]);

			function cmpRow(label, liveVal, ovVal) {
				var status;
				if (!ovVal)
					status = badge(_('default'), 'ai-muted');
				else if (!liveVal)
					status = badge(_('override only'), 'ai-accent');
				else if (String(liveVal).toLowerCase() === String(ovVal).toLowerCase())
					status = badge(_('matched'), 'ai-ok');
				else
					status = badge(_('override differs'), 'ai-warn');
				return E('tr', {}, [
					E('td', {}, label),
					E('td', {}, liveVal != null && liveVal !== '' ? String(liveVal) : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
					E('td', {}, ovVal != null && ovVal !== '' ? String(ovVal) : E('span', { 'class': 'ai-unavailable' }, _('none'))),
					E('td', {}, status)
				]);
			}

			fill(compareBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
				E('thead', {}, E('tr', {}, [
					E('th', {}, _('Field')),
					E('th', {}, _('Live xPON auth (airoha-soc-ctl)')),
					E('th', {}, _('OMCI override file')),
					E('th', {}, _('Status'))
				])),
				E('tbody', {}, [
					cmpRow(_('Serial (hex)'), auth.sn, ov.serial_hex),
					cmpRow(_('Vendor / Vendor ID'), auth.vendor, ov.vendor_id || ov.vendor_name),
					cmpRow(_('LOID'), auth.loid, ov.loid),
					cmpRow(_('Registration ID'), auth.reg_id != null ? String(auth.reg_id) : null, ov.reg_id),
					cmpRow(_('Equipment ID'), null, ov.equipment_id),
					cmpRow(_('Version'), null, ov.version),
					cmpRow(_('MAC override'), fac.macs && fac.macs.lan ? fac.macs.lan : null, ov.mac),
					cmpRow(_('BOSA vendor'), null, ov.bosa_vendor),
					cmpRow(_('Password configured'), auth.password_set === true ? _('set') : (auth.password_set === false ? _('not set') : null), omci.password_present ? _('present (hidden)') : null)
				])
			]))]);
		}

		function refresh() {
			return callSafe(callIdentity).then(applyData);
		}

		saveBtn.addEventListener('click', function() {
			if (!confirm(_('Save non-secret OMCI identity overrides? Existing password entries are preserved untouched.')))
				return;
			saveBtn.disabled = true;
			setMsg(_('Saving…'), 'ai-muted');
			callSafe(function() {
				return callSetIdentity(
					inProfile.value,
					inVendorId.value.trim(),
					inVendorName.value.trim(),
					inSerialHex.value.trim(),
					inEquipId.value.trim(),
					inVersion.value.trim(),
					inLoid.value.trim(),
					inRegId.value.trim(),
					inMac.value.trim(),
					inBosaVendor.value.trim()
				);
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(_('Identity overrides saved atomically (mode 0600)'), 'ai-ok');
					refresh();
				}
				else {
					setMsg(_('Save failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		var content = E('div', { 'class': 'ai-pon' }, [
			E('style', {}, CSS),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Factory Board Identity & OMCI Profile')),
				factoryBox
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Factory / Live vs OMCI Override Comparison')),
				compareBox,
				E('div', { 'class': 'ai-hint' }, _('Passwords are never returned by the RPC or displayed in the browser.'))
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Safe Identity Override Editor')),
				E('div', { 'class': 'ai-form-grid' }, [
					field(_('OMCI vendor profile'), inProfile),
					field(_('Vendor ID (4 chars)'), inVendorId),
					field(_('Vendor name'), inVendorName),
					field(_('Serial hex (16 hex digits)'), inSerialHex),
					field(_('Equipment ID (max 20 chars)'), inEquipId),
					field(_('Version'), inVersion),
					field(_('LOID'), inLoid),
					field(_('Registration ID (u32)'), inRegId),
					field(_('MAC address'), inMac),
					field(_('BOSA vendor'), inBosaVendor)
				]),
				E('div', { 'class': 'ai-row' }, [saveBtn, saveMsg]),
				overridePathHint
			])
		]);

		refresh();
		return content;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
