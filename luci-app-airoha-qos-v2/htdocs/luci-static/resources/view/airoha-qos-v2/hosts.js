// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha QoS v2: 32-slot per-MAC host bandwidth limiting & live accounting.

'use strict';
'require view';
'require poll';
'require rpc';

var callHostStatus = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'hostStatus',
	params: []
});

var callSaveHost = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'saveHost',
	params: ['mac', 'name', 'up_kbps', 'down_kbps', 'enabled', 'comment']
});

var callDelHost = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'delHost',
	params: ['mac']
});

var CSS = [
	'.ai-qos { --ai-card-bg: rgba(127,127,127,0.08); --ai-card-border: rgba(127,127,127,0.28); --ai-ok: #1a7f37; --ai-warn: #9a6700; --ai-bad: #cf222e; --ai-accent: #0969da; --ai-muted: rgba(110,118,129,0.95); max-width: 1300px; line-height: 1.45; }',
	'@media (prefers-color-scheme: dark) { .ai-qos { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); } }',
	'html.dark .ai-qos, body.dark .ai-qos, [data-theme="dark"] .ai-qos, [data-bs-theme="dark"] .ai-qos { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); }',
	'.ai-qos .ai-section { margin: 0 0 16px 0; }',
	'.ai-qos h3.ai-heading { font-size: 1.02em; font-weight: 600; margin: 0 0 8px 0; color: inherit; background: none; border: 0; }',
	'.ai-qos .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; }',
	'.ai-qos .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; }',
	'.ai-qos .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 120px; flex: 0 1 170px; }',
	'.ai-qos .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-qos .ai-table-wrap { overflow-x: auto; }',
	'.ai-qos table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-qos table.ai-table th, .ai-qos table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-qos .ai-badge { display: inline-block; padding: 0.05em 0.5em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.78em; }',
	'.ai-qos .ai-ok { color: var(--ai-ok); } .ai-qos .ai-warn { color: var(--ai-warn); } .ai-qos .ai-bad { color: var(--ai-bad); } .ai-qos .ai-muted { color: var(--ai-muted); }',
	'.ai-qos .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-qos .ai-msg { font-size: 0.85em; }',
	'.ai-qos .ai-alert { padding: 8px 10px; border-radius: 6px; border: 1px solid var(--ai-warn); color: var(--ai-warn); margin-bottom: 10px; font-size: 0.88em; }'
].join('\n');

function fill(node, children) {
	node.textContent = '';
	for (var i = 0; i < children.length; i++)
		node.appendChild(children[i]);
}

function fmtBytes(v) {
	if (typeof v !== 'number' || !isFinite(v)) return '0 B';
	var units = ['B', 'KiB', 'MiB', 'GiB'];
	var i = 0, n = v;
	while (n >= 1024 && i < units.length - 1) { n /= 1024; i++; }
	return (i === 0 ? String(Math.round(n)) : n.toFixed(n >= 100 ? 0 : 1)) + ' ' + units[i];
}

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(e) {
		return { ok: false, error: (e && e.message) ? e.message : 'RPC error' };
	});
}

return view.extend({
	render: function() {
		var alerts = E('div', {});
		var slotInfo = E('div', { 'class': 'ai-hint' });
		var hostTable = E('div', {});
		var formMsg = E('span', { 'class': 'ai-msg' });

		var leaseSelect = E('select', { 'class': 'cbi-input-select' });
		var fMac = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '17', 'placeholder': 'aa:bb:cc:dd:ee:ff' });
		var fName = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '48', 'placeholder': _('Workstation') });
		var fUp = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '0', 'max': '10000000', 'value': '0' });
		var fDown = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '0', 'max': '10000000', 'value': '0' });
		var fComment = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '64', 'placeholder': '' });
		var fEnabled = E('input', { 'type': 'checkbox', 'checked': 'checked' });
		var saveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Save host'));

		function setMsg(txt, cls) {
			formMsg.textContent = txt || '';
			formMsg.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function field(label, el) {
			return E('div', { 'class': 'ai-field' }, [E('label', {}, label), el]);
		}

		function renderLeases(leases) {
			var cur = leaseSelect.value;
			var opts = [E('option', { 'value': '' }, _('-- Select DHCP client --'))];
			for (var i = 0; i < (leases || []).length; i++) {
				var l = leases[i];
				var lbl = (l.name ? (l.name + ' · ') : '') + l.mac + (l.ip ? (' (' + l.ip + ')') : '');
				opts.push(E('option', { 'value': l.mac + '|' + (l.name || '') }, lbl));
			}
			fill(leaseSelect, opts);
			leaseSelect.value = cur;
		}

		leaseSelect.addEventListener('change', function() {
			if (!leaseSelect.value) return;
			var parts = leaseSelect.value.split('|');
			fMac.value = parts[0] || '';
			if (parts[1]) fName.value = parts[1];
		});

		function renderHosts(res) {
			var hosts = res.hosts || [];
			slotInfo.textContent = _('Host policy slots used: %d / %d').format(res.used_slots || hosts.length, res.max_slots || 32);
			if (!hosts.length) {
				fill(hostTable, [E('div', { 'class': 'ai-hint' }, _('No per-MAC host limits configured yet.'))]);
				return;
			}
			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Slot')),
				E('th', {}, _('MAC')),
				E('th', {}, _('Device')),
				E('th', {}, _('Upload (KBPS)')),
				E('th', {}, _('Download (KBPS)')),
				E('th', {}, _('TX (pkts / bytes)')),
				E('th', {}, _('RX (pkts / bytes)')),
				E('th', {}, _('Status')),
				E('th', {}, _('Action'))
			]));
			var tbody = E('tbody', {});
			for (var i = 0; i < hosts.length; i++) {
				(function(h) {
					var editBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-edit' }, _('Edit'));
					editBtn.addEventListener('click', function() {
						fMac.value = h.mac;
						fName.value = h.name || '';
						fUp.value = String(h.up_kbps || 0);
						fDown.value = String(h.down_kbps || 0);
						fComment.value = h.comment || '';
						fEnabled.checked = (h.enabled !== false);
						fMac.focus();
					});
					var togBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button' }, h.enabled === false ? _('Enable') : _('Disable'));
					togBtn.addEventListener('click', function() {
						togBtn.disabled = true;
						callSafe(function() {
							return callSaveHost(h.mac, h.name || '', h.up_kbps || 0, h.down_kbps || 0, h.enabled === false, h.comment || '');
						}).then(refresh);
					});
					var delBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-remove' }, _('Delete'));
					delBtn.addEventListener('click', function() {
						if (!confirm(_('Delete host policy for "%s"?').format(h.mac))) return;
						delBtn.disabled = true;
						callSafe(function() { return callDelHost(h.mac); }).then(refresh);
					});
					tbody.appendChild(E('tr', {}, [
						E('td', {}, h.hw_slot != null ? String(h.hw_slot) : '—'),
						E('td', {}, E('code', {}, h.mac)),
						E('td', {}, (h.name || '—') + (h.ip ? (' (' + h.ip + ')') : '')),
						E('td', {}, h.up_kbps > 0 ? String(h.up_kbps) : _('unlimited')),
						E('td', {}, h.down_kbps > 0 ? String(h.down_kbps) : _('unlimited')),
						E('td', {}, String(h.tx_packets || 0) + ' / ' + fmtBytes(h.tx_bytes || 0)),
						E('td', {}, String(h.rx_packets || 0) + ' / ' + fmtBytes(h.rx_bytes || 0)),
						E('td', {}, E('span', { 'class': 'ai-badge ' + (h.enabled === false ? 'ai-muted' : 'ai-ok') }, h.enabled === false ? _('disabled') : _('active'))),
						E('td', {}, E('div', { 'style': 'display:flex;gap:4px;' }, [editBtn, togBtn, delBtn]))
					]));
				})(hosts[i]);
			}
			fill(hostTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function refresh() {
			return callSafe(callHostStatus).then(function(res) {
				if (!res || !res.ok) {
					fill(alerts, [E('div', { 'class': 'ai-alert' }, _('Host status unavailable') + ': ' + (res && res.error ? res.error : _('no response')))]);
					return;
				}
				fill(alerts, res.kernel_hosts ? [] : [
					E('div', { 'class': 'ai-alert' }, _('/proc/net/airoha_qos_hosts is not available; host limits are enforced via inet airoha_qos_v2 nftables rules only.'))
				]);
				renderLeases(res.leases || []);
				renderHosts(res);
			});
		}

		saveBtn.addEventListener('click', function() {
			var mac = fMac.value.trim().toLowerCase();
			if (!/^[0-9a-f]{2}(:[0-9a-f]{2}){5}$/.test(mac)) {
				setMsg(_('Please enter a valid unicast MAC address (aa:bb:cc:dd:ee:ff).'), 'ai-bad');
				return;
			}
			var up = parseInt(fUp.value.trim() || '0', 10);
			var dn = parseInt(fDown.value.trim() || '0', 10);
			saveBtn.disabled = true;
			setMsg(_('Applying…'), 'ai-muted');
			callSafe(function() {
				return callSaveHost(mac, fName.value.trim(), isNaN(up) ? 0 : up, isNaN(dn) ? 0 : dn, fEnabled.checked, fComment.value.trim());
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(_('Host policy saved'), 'ai-ok');
					refresh();
				} else {
					setMsg(_('Save failed') + ': ' + (res && res.error ? res.error : ''), 'ai-bad');
				}
			});
		});

		var node = E('div', { 'class': 'ai-qos' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Add or edit per-MAC host limit')),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-row', 'style': 'margin-bottom:8px' }, [
						field(_('Pick from DHCP leases'), leaseSelect)
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('MAC address'), fMac),
						field(_('Device name'), fName),
						field(_('Upload (KBPS, 0=unlimited)'), fUp),
						field(_('Download (KBPS, 0=unlimited)'), fDown),
						field(_('Note'), fComment),
						E('div', { 'class': 'ai-field', 'style': 'flex:0 0 auto;min-width:80px' }, [
							E('label', {}, _('Enabled')),
							fEnabled
						]),
						E('div', { 'class': 'ai-field', 'style': 'flex:0 0 auto' }, [
							E('label', {}, ' '),
							saveBtn
						]),
						formMsg
					]),
					E('div', { 'class': 'ai-hint' }, _('Active entries mirror to /proc/net/airoha_qos_hosts (32 slots) and enforce rate limits + live TX/RX byte accounting through nftables inet airoha_qos_v2.'))
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Configured hosts & live accounting')),
				E('div', { 'class': 'ai-card' }, [slotInfo, hostTable])
			])
		]);

		refresh();
		poll.add(refresh, 5);
		return node;
	},
	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
