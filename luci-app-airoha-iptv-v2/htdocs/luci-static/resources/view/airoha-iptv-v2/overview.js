// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha IPTV v2 cockpit: hardware 1-to-N multicast (bridge IGMP snooping)
// and the NPU 0-CPU M2U fusion centre.

'use strict';
'require view';
'require poll';
'require rpc';

var callOverview = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'overview',
	params: []
});

var callSetIgmp = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'setIgmpSnooping',
	params: ['bridge', 'enabled']
});

var callSetRole = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'setRole',
	params: ['hart', 'role']
});

var callSetMsdConfig = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'setMsdConfig',
	params: ['enabled', 'mode', 'port', 'iface', 'ring_kb', 'precache_kb', 'fcc_addr']
});

var ROLE_LABELS = [
	_('Off'),
	_('Supervisor and control'),
	_('Wi-Fi RX / WED offload'),
	_('Wi-Fi TX + CoDel'),
	_('xPON DBA and OAM'),
	_('Tunnel and IPv6'),
	_('IPTV M2U / FQ-CoDel'),
	_('SQM'),
	_('TR-471 / custom')
];

var CSS = [
	'.ai-iptv {',
	'  --ai-card-bg: rgba(127,127,127,0.08);',
	'  --ai-card-border: rgba(127,127,127,0.28);',
	'  --ai-ok: #1a7f37;',
	'  --ai-warn: #9a6700;',
	'  --ai-bad: #cf222e;',
	'  --ai-accent: #0969da;',
	'  --ai-muted: rgba(110,118,129,0.95);',
	'  color: inherit;',
	'  line-height: 1.45;',
	'  max-width: 1300px;',
	'}',
	'@media (prefers-color-scheme: dark) {',
	'  .ai-iptv {',
	'    --ai-card-bg: rgba(255,255,255,0.06);',
	'    --ai-card-border: rgba(255,255,255,0.17);',
	'    --ai-ok: #56d364;',
	'    --ai-warn: #e3b341;',
	'    --ai-bad: #ff7b72;',
	'    --ai-accent: #79c0ff;',
	'    --ai-muted: rgba(200,205,212,0.85);',
	'  }',
	'}',
	'html.dark .ai-iptv, body.dark .ai-iptv, [data-theme="dark"] .ai-iptv, [data-bs-theme="dark"] .ai-iptv {',
	'  --ai-card-bg: rgba(255,255,255,0.06);',
	'  --ai-card-border: rgba(255,255,255,0.17);',
	'  --ai-ok: #56d364;',
	'  --ai-warn: #e3b341;',
	'  --ai-bad: #ff7b72;',
	'  --ai-accent: #79c0ff;',
	'  --ai-muted: rgba(200,205,212,0.85);',
	'}',
	'.ai-iptv h2, .ai-iptv h3, .ai-iptv h4 {',
	'  color: inherit !important;',
	'  background: none !important;',
	'  border: 0 !important;',
	'  box-shadow: none !important;',
	'  text-shadow: none !important;',
	'  padding: 0 !important;',
	'  margin: 0 0 8px 0 !important;',
	'  min-height: 0 !important;',
	'}',
	'.ai-iptv h3.ai-heading { font-size: 1.02em; font-weight: 600; }',
	'.ai-iptv .ai-section { margin: 0 0 16px 0; }',
	'.ai-iptv .ai-card {',
	'  background: var(--ai-card-bg);',
	'  border: 1px solid var(--ai-card-border);',
	'  border-radius: 6px;',
	'  padding: 10px 12px;',
	'  box-sizing: border-box;',
	'  min-width: 0;',
	'}',
	'.ai-iptv .ai-summary { display: flex; flex-wrap: wrap; gap: 6px 16px; font-size: 0.88em; margin-bottom: 8px; }',
	'.ai-iptv .ai-summary-item { display: inline-flex; align-items: center; gap: 6px; }',
	'.ai-iptv .ai-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(180px, 1fr)); gap: 8px; }',
	'.ai-iptv .ai-grid-cards { display: grid; grid-template-columns: repeat(auto-fill, minmax(300px, 1fr)); gap: 10px; }',
	'.ai-iptv .ai-kv { display: grid; grid-template-columns: repeat(auto-fit, minmax(110px, 1fr)); gap: 6px 10px; font-variant-numeric: tabular-nums; }',
	'.ai-iptv .ai-kv-label { font-size: 0.75em; opacity: 0.8; }',
	'.ai-iptv .ai-kv-value { font-size: 0.98em; font-weight: 600; overflow-wrap: anywhere; }',
	'.ai-iptv .ai-hart-head { display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 8px; margin-bottom: 6px; }',
	'.ai-iptv .ai-hart-id { font-size: 1.02em; font-weight: 600; }',
	'.ai-iptv .ai-metric-label { font-size: 0.78em; opacity: 0.8; margin-bottom: 2px; }',
	'.ai-iptv .ai-metric-value { font-size: 1.15em; font-weight: 600; font-variant-numeric: tabular-nums; overflow-wrap: anywhere; }',
	'.ai-iptv .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.82em; line-height: 1.5; white-space: nowrap; }',
	'.ai-iptv .ai-ok { color: var(--ai-ok); }',
	'.ai-iptv .ai-warn { color: var(--ai-warn); }',
	'.ai-iptv .ai-bad { color: var(--ai-bad); }',
	'.ai-iptv .ai-accent { color: var(--ai-accent); }',
	'.ai-iptv .ai-muted { color: var(--ai-muted); }',
	'.ai-iptv .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-iptv .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 6px; }',
	'.ai-iptv .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 120px; flex: 0 1 170px; }',
	'.ai-iptv .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-iptv .ai-input { min-width: 0; max-width: 100%; }',
	'.ai-iptv .ai-msg { font-size: 0.85em; overflow-wrap: anywhere; }',
	'.ai-iptv .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-iptv .ai-alert { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-bad); color: var(--ai-bad); margin-bottom: 12px; }',
	'.ai-iptv .ai-table-wrap { overflow-x: auto; }',
	'.ai-iptv table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-iptv table.ai-table th, .ai-iptv table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-iptv table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }'
].join('\n');

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function fmtInt(v) {
	if (!isNum(v))
		return null;
	return String(Math.round(v));
}

function fmtBytes(v) {
	if (!isNum(v))
		return null;
	var units = ['B', 'KiB', 'MiB', 'GiB', 'TiB'];
	var i = 0, n = v;
	while (n >= 1024 && i < units.length - 1) {
		n = n / 1024;
		i++;
	}
	return (i === 0 ? String(Math.round(n)) : n.toFixed(n >= 100 ? 0 : 1)) + ' ' + units[i];
}

function fill(node, children) {
	node.textContent = '';
	for (var i = 0; i < children.length; i++)
		node.appendChild(children[i]);
}

function badge(text, cls) {
	return E('span', { 'class': 'ai-badge ' + (cls || '') }, text);
}

function callSafe(fn) {
	return Promise.resolve().then(function() {
		return fn();
	}).then(null, function(err) {
		return { '__rpcError': (err && err.message) ? err.message : '' };
	});
}

function boxErrorText(box) {
	if (box && box.__rpcError)
		return _('RPC request failed') + (box.__rpcError ? ': ' + box.__rpcError : '');
	if (box && box.error)
		return box.error;
	return _('no data');
}

function roleLabel(role) {
	if (role != null && ROLE_LABELS[role])
		return ROLE_LABELS[role];
	return null;
}

function metric(label, value, cls) {
	return E('div', { 'class': 'ai-card' }, [
		E('div', { 'class': 'ai-metric-label' }, label),
		E('div', { 'class': 'ai-metric-value' + (value == null ? ' ai-unavailable' : '') + (cls ? ' ' + cls : '') },
			value == null ? _('unavailable') : value)
	]);
}

return view.extend({
	render: function() {
		var prevHb = {};
		var lastHarts = [];

		var alerts = E('div', {});
		var summary = E('div', { 'class': 'ai-summary' });
		var m2uBox = E('div', { 'class': 'ai-grid-cards' });
		var m2uNote = E('div', { 'class': 'ai-hint' });
		var roleMsg = E('span', { 'class': 'ai-msg' });
		var hartsTable = E('div', {});
		var bridgesTable = E('div', {});
		var bridgesMsg = E('span', { 'class': 'ai-msg' });
		var feCards = E('div', { 'class': 'ai-grid' });
		var ifcSummary = E('div', { 'class': 'ai-summary' });
		var ifcTable = E('div', {});
		var msdSummary = E('div', { 'class': 'ai-summary' });
		var msdMsg = E('span', { 'class': 'ai-msg' });
		var msdEnable = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '0' }, _('Disabled')),
			E('option', { 'value': '1' }, _('Enabled'))
		]);
		var msdPort = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'value': '4088' });
		var msdIface = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'value': 'iptv' });
		var msdFcc = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'optional ip:port' });
		var msdSaveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Apply MSD hub'));
		var msdLoaded = false;

		var hartSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		var roleSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		[0, 6].forEach(function(r) {
			roleSelect.appendChild(E('option', { 'value': String(r) }, ROLE_LABELS[r]));
		});
		var roleBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Apply role'));

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function field(label, input) {
			return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]);
		}

		function kv(label, valueNode) {
			return E('div', {}, [
				E('div', { 'class': 'ai-kv-label' }, label),
				valueNode
			]);
		}

		function valueDiv(v, cls) {
			if (v == null)
				return E('div', { 'class': 'ai-kv-value ai-unavailable' }, _('unavailable'));
			return E('div', { 'class': 'ai-kv-value' + (cls ? ' ' + cls : '') }, v);
		}

		function isM2u(rec) {
			if (rec.role === 6)
				return true;
			return typeof rec.app === 'string' && /m2u/i.test(rec.app);
		}

		function renderM2u(rec) {
			var role = roleLabel(rec.role);
			var hb = isNum(rec.heartbeat) ? rec.heartbeat : null;
			var delta = null;

			if (hb != null) {
				if (prevHb[rec.hart] != null)
					delta = hb - prevHb[rec.hart];
				prevHb[rec.hart] = hb;
			}
			else {
				prevHb[rec.hart] = null;
			}

			var onlineDiv = typeof rec.online === 'boolean'
				? E('div', { 'class': 'ai-kv-value' }, [badge(rec.online ? _('online') : _('offline'), rec.online ? 'ai-ok' : 'ai-bad')])
				: valueDiv(null);
			var clockDiv = typeof rec.clock_on === 'boolean'
				? E('div', { 'class': 'ai-kv-value' }, [badge(rec.clock_on ? _('clock on') : _('clock off'), rec.clock_on ? 'ai-ok' : 'ai-muted')])
				: valueDiv(null);

			return E('div', { 'class': 'ai-card' }, [
				E('div', { 'class': 'ai-hart-head' }, [
					E('span', { 'class': 'ai-hart-id' }, _('Hart') + ' ' + rec.hart),
					badge(role != null ? role : _('unavailable'), role != null ? 'ai-accent' : 'ai-muted')
				]),
				E('div', { 'class': 'ai-kv' }, [
					kv(_('Online'), onlineDiv),
					kv(_('Clock'), clockDiv),
					kv(_('Heartbeat'), valueDiv(hb != null ? fmtInt(hb) : null)),
					kv(_('Heartbeat delta'), delta != null ? valueDiv((delta > 0 ? '+' : '') + fmtInt(delta)) : valueDiv(null)),
					kv(_('Faults'), valueDiv(isNum(rec.faults) ? fmtInt(rec.faults) : null, (isNum(rec.faults) && rec.faults > 0) ? 'ai-bad' : null)),
					kv(_('Mailbox timeouts'), valueDiv(isNum(rec.mailbox_timeouts) ? fmtInt(rec.mailbox_timeouts) : null, (isNum(rec.mailbox_timeouts) && rec.mailbox_timeouts > 0) ? 'ai-bad' : null)),
					kv(_('Application'), valueDiv(rec.app != null ? rec.app : null)),
					kv(_('Application state'), valueDiv(rec.app_state != null ? rec.app_state : null))
				])
			]);
		}

		function renderHarts(recs) {
			if (!recs || recs.length === 0) {
				fill(hartsTable, [E('div', { 'class': 'ai-hint' }, _('No hart records were reported.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Hart')),
				E('th', {}, _('Role')),
				E('th', {}, _('Online')),
				E('th', {}, _('Clock')),
				E('th', {}, _('Heartbeat')),
				E('th', {}, _('Faults')),
				E('th', {}, _('Application'))
			]));

			var tbody = E('tbody', {});
			for (var i = 0; i < recs.length; i++) {
				var rec = recs[i];
				var role = roleLabel(rec.role);
				tbody.appendChild(E('tr', {}, [
					E('td', {}, String(rec.hart)),
					E('td', {}, role != null ? role : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
					E('td', {}, typeof rec.online === 'boolean' ? badge(rec.online ? _('online') : _('offline'), rec.online ? 'ai-ok' : 'ai-bad') : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
					E('td', {}, typeof rec.clock_on === 'boolean' ? badge(rec.clock_on ? _('clock on') : _('clock off'), rec.clock_on ? 'ai-ok' : 'ai-muted') : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
					E('td', {}, isNum(rec.heartbeat) ? fmtInt(rec.heartbeat) : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
					E('td', {}, isNum(rec.faults) ? fmtInt(rec.faults) : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
					E('td', {}, rec.app != null ? rec.app : E('span', { 'class': 'ai-unavailable' }, _('unavailable')))
				]));
			}

			fill(hartsTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function renderBridges(box) {
			if (!box || !box.ok) {
				fill(bridgesTable, [E('div', { 'class': 'ai-hint ai-bad' }, _('Bridge configuration is unavailable') + ': ' + boxErrorText(box))]);
				return;
			}

			var list = box.data || [];
			if (list.length === 0) {
				fill(bridgesTable, [E('div', { 'class': 'ai-hint' }, _('No bridge device is configured in /etc/config/network.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Bridge')),
				E('th', {}, _('Type')),
				E('th', {}, _('Ports')),
				E('th', {}, _('IGMP snooping')),
				E('th', {}, _('Action'))
			]));

			var tbody = E('tbody', {});
			for (var i = 0; i < list.length; i++) {
				(function(b) {
					var on = b.igmp_snooping === '1';
					var off = b.igmp_snooping === '0';
					var stateNode;
					if (on)
						stateNode = badge(_('enabled'), 'ai-ok');
					else if (off)
						stateNode = badge(_('disabled'), 'ai-muted');
					else if (b.igmp_snooping == null)
						stateNode = badge(_('default'), 'ai-muted');
					else
						stateNode = E('span', {}, b.igmp_snooping);

					var btn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' },
						on ? _('Disable snooping') : _('Enable snooping'));
					btn.addEventListener('click', function() {
						var target = on ? 0 : 1;
						if (!confirm(_('Change IGMP snooping on bridge %s?').format(b.name)))
							return;
						btn.disabled = true;
						setMsg(bridgesMsg, _('Applying…'), 'ai-muted');
						callSafe(function() { return callSetIgmp(b.name, target); }).then(function(res) {
							btn.disabled = false;
							if (res && res.ok) {
								if (res.warning)
									setMsg(bridgesMsg, _('IGMP snooping updated, but the network reload reported a warning') + ': ' + res.warning, 'ai-warn');
								else
									setMsg(bridgesMsg, _('IGMP snooping updated'), 'ai-ok');
								refresh();
							}
							else {
								setMsg(bridgesMsg, _('Updating IGMP snooping failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
							}
						});
					});

					tbody.appendChild(E('tr', {}, [
						E('td', {}, b.name),
						E('td', {}, b.kind === 'device' ? _('bridge device') : _('bridge interface')),
						E('td', {}, b.ports && b.ports.length ? b.ports.join(' ') : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
						E('td', {}, stateNode),
						E('td', {}, btn)
					]));
				})(list[i]);
			}

			fill(bridgesTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function renderFe(box) {
			if (!box || !box.ok) {
				fill(feCards, [metric(_('P2 IQ count'), null), metric(_('Total IQ count'), null), metric(_('GDMA2 RX good'), null), metric(_('GDMA2 RX dropped'), null), metric(_('QDMA0 free descriptors'), null), metric(_('QDMA1 free descriptors'), null)]);
				return;
			}

			var d = box.data;
			fill(feCards, [
				metric(_('P2 IQ count'), fmtInt(d.p2_iq_pcnt)),
				metric(_('Total IQ count'), fmtInt(d.total_iq_pcnt)),
				metric(_('GDMA2 RX good'), fmtInt(d.gdma2_rx_ok)),
				metric(_('GDMA2 RX dropped'), fmtInt(d.gdma2_rx_drop), (isNum(d.gdma2_rx_drop) && d.gdma2_rx_drop > 0) ? 'ai-bad' : null),
				metric(_('QDMA0 free descriptors'), fmtInt(d.qdma0_free_dscp)),
				metric(_('QDMA1 free descriptors'), fmtInt(d.qdma1_free_dscp))
			]);
		}

		function renderIfc(box) {
			if (!box || !box.ok) {
				fill(ifcSummary, []);
				fill(ifcTable, [E('div', { 'class': 'ai-hint ai-bad' }, _('IFC classifier counters are unavailable') + ': ' + boxErrorText(box))]);
				return;
			}

			var list = box.data || [];
			var totalHits = 0, active = 0, top = [];

			for (var i = 0; i < list.length; i++) {
				var r = list[i];
				if (isNum(r.hits)) {
					totalHits += r.hits;
					if (r.hits > 0)
						top.push(r);
				}
				if ((isNum(r.hits) && r.hits > 0) || r.active === true)
					active++;
			}

			top.sort(function(a, b) {
				return (isNum(b.hits) ? b.hits : 0) - (isNum(a.hits) ? a.hits : 0);
			});

			fill(ifcSummary, [
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Active slots') + ':'), E('span', {}, String(active))]),
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Total hits') + ':'), E('span', {}, isNum(totalHits) ? String(totalHits) : _('unavailable'))])
			]);

			if (top.length === 0) {
				fill(ifcTable, [E('div', { 'class': 'ai-hint' }, _('No active IFC classifier slots were reported.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Slot')),
				E('th', {}, _('Hits')),
				E('th', {}, _('Packets')),
				E('th', {}, _('Bytes'))
			]));

			var tbody = E('tbody', {});
			for (var j = 0; j < top.length && j < 8; j++) {
				var t = top[j];
				tbody.appendChild(E('tr', {}, [
					E('td', {}, String(t.slot)),
					E('td', {}, isNum(t.hits) ? String(t.hits) : _('unavailable')),
					E('td', {}, isNum(t.packets) ? String(t.packets) : _('unavailable')),
					E('td', {}, isNum(t.bytes) ? fmtBytes(t.bytes) : _('unavailable'))
				]));
			}

			fill(ifcTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function applyOverview(res) {
			if (!res) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('The Airoha control backend did not answer.'))]);
				fill(summary, []);
				return;
			}

			if (res.__rpcError) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('RPC request failed') + (res.__rpcError ? ': ' + res.__rpcError : ''))]);
				return;
			}

			if (!res.cli) {
				fill(alerts, [E('div', { 'class': 'ai-alert' },
					_('The SoC control CLI (airoha-soc-ctl) is not installed. NPU and forwarding-engine telemetry is unavailable.'))]);
			}
			else {
				fill(alerts, []);
			}

			var items = [];
			var caps = (res.caps && res.caps.ok) ? res.caps.data : null;
			if (caps) {
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Chip family') + ':'),
					E('span', {}, caps.chip != null ? String(caps.chip) : _('unavailable'))
				]));
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('NPU harts') + ':'),
					E('span', {}, caps.harts != null ? String(caps.harts) : _('unavailable'))
				]));
			}
			else if (res.cli) {
				items.push(E('span', { 'class': 'ai-unavailable' }, _('Capability information is unavailable') + ': ' + boxErrorText(res.caps)));
			}
			fill(summary, items);

			renderBridges(res.bridges);

			var harts = (res.harts && res.harts.ok && res.harts.data) ? res.harts.data : null;
			if (res.has_npu === false) {
				roleBtn.disabled = true;
				fill(m2uBox, []);
				m2uNote.textContent = _('This board operates in PPE standalone mode without NPU harts; hardware IGMP snooping and the IPTV MSD/FCC/RTSP hub below handle multicast delivery.');
				m2uNote.className = 'ai-hint';
				fill(hartsTable, []);
			}
			else if (res.cli && (!res.harts || !res.harts.ok)) {
				fill(m2uBox, []);
				fill(m2uNote, [E('span', { 'class': 'ai-bad' }, _('NPU status is unavailable') + ': ' + boxErrorText(res.harts))]);
				fill(hartsTable, []);
			}
			else if (harts) {
				lastHarts = harts;

				var m2u = [];
				for (var i = 0; i < harts.length; i++)
					if (isM2u(harts[i]))
						m2u.push(harts[i]);

				if (m2u.length === 0) {
					fill(m2uBox, []);
					m2uNote.textContent = _('No NPU hart currently has the IPTV M2U role assigned.');
					m2uNote.className = 'ai-hint';
				}
				else {
					var cards = [];
					for (var j = 0; j < m2u.length; j++)
						cards.push(renderM2u(m2u[j]));
					fill(m2uBox, cards);
					m2uNote.textContent = _('Heartbeat delta is computed from successive polls; a stalled heartbeat on an M2U hart indicates a wedged multicast engine.');
					m2uNote.className = 'ai-hint';
				}

				renderHarts(harts);

				var sel = hartSelect.value;
				var ids = [];
				for (var k = 0; k < harts.length; k++)
					ids.push(String(harts[k].hart));

				if (sel === '') {
					hartSelect.textContent = '';
					for (var m = 0; m < harts.length; m++)
						hartSelect.appendChild(E('option', { 'value': String(harts[m].hart) }, String(harts[m].hart)));
				}
			}

			if (res.cli)
				renderFe(res.fe);
			else
				renderFe(null);

			if (res.cli)
				renderIfc(res.ifc);
			else
				renderIfc(null);

			var msd = res.msd || {};
			var mc = msd.config || {};
			if (!msdLoaded && mc.port != null) {
				msdEnable.value = mc.enabled ? '1' : '0';
				msdPort.value = String(mc.port || 4088);
				msdIface.value = mc.iface || 'iptv';
				msdFcc.value = mc.fcc_addr || '';
				msdLoaded = true;
			}
			var mItems = [
				E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('MSD hub') + ':'),
					E('span', { 'class': mc.enabled ? 'ai-ok' : 'ai-muted' },
						mc.enabled ? _('Enabled') : _('Disabled'))
				]),
				E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Listen port') + ':'),
					E('span', {}, String(mc.port || 4088))
				])
			];
			if (msd.runtime) {
				mItems.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Active streams / clients') + ':'),
					E('span', {}, String(msd.runtime.streams ?? 0) + ' / ' + String(msd.runtime.clients ?? 0))
				]));
			}
			if (msd.lease && msd.lease.ip) {
				mItems.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('IPTV DHCP lease (table ' + (msd.lease.table || '108') + ')') + ':'),
					E('span', {}, msd.lease.ip + (msd.lease.router ? (' via ' + msd.lease.router) : ''))
				]));
			}
			fill(msdSummary, mItems);
		}

		function findHart(hart) {
			for (var i = 0; i < lastHarts.length; i++)
				if (lastHarts[i].hart === hart)
					return lastHarts[i];
			return null;
		}

		function refresh() {
			return callSafe(callOverview).then(function(res) {
				applyOverview(res);
			});
		}

		roleBtn.addEventListener('click', function() {
			var hart = parseInt(hartSelect.value, 10);
			var role = parseInt(roleSelect.value, 10);
			if (!(hart >= 0 && hart <= 7) || !(role >= 0 && role <= 8)) {
				setMsg(roleMsg, _('Select a valid hart and role first.'), 'ai-bad');
				return;
			}
			if (!confirm(_('Set Hart %d to role "%s"?').format(hart, ROLE_LABELS[role])))
				return;
			setMsg(roleMsg, _('Applying…'), 'ai-muted');
			roleBtn.disabled = true;
			callSafe(function() { return callSetRole(hart, role); }).then(function(res) {
				roleBtn.disabled = false;
				if (res && res.ok) {
					setMsg(roleMsg, _('Role applied'), 'ai-ok');
					refresh();
				}
				else {
					setMsg(roleMsg, _('Role change failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		msdSaveBtn.addEventListener('click', function() {
			var en = parseInt(msdEnable.value, 10);
			var port = parseInt(msdPort.value.trim(), 10);
			var iface = msdIface.value.trim() || 'iptv';
			var fcc = msdFcc.value.trim();

			setMsg(msdMsg, _('Applying…'), 'ai-muted');
			msdSaveBtn.disabled = true;
			callSafe(function() {
				return callSetMsdConfig(en, en ? 'msd' : 'off', isNaN(port) ? 4088 : port, iface, 1024, 256, fcc);
			}).then(function(res) {
				msdSaveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(msdMsg, _('MSD settings applied'), 'ai-ok');
					msdLoaded = false;
					refresh();
				}
				else {
					setMsg(msdMsg, _('Saving MSD settings failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		var content = E('div', { 'class': 'ai-iptv' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('NPU 0-CPU M2U fusion centre')),
				summary,
				m2uBox,
				m2uNote,
				E('div', { 'class': 'ai-row' }, [
					field(_('Hart'), hartSelect),
					field(_('Role'), roleSelect),
					E('div', { 'class': 'ai-field' }, [
						E('label', {}, ' '),
						roleBtn
					]),
					roleMsg
				]),
				E('div', { 'class': 'ai-hint' }, _('The M2U engine replicates one multicast stream to many subscribers on the NPU with zero ARM CPU involvement. Assign the IPTV M2U / FQ-CoDel role to an online hart to activate it, or set the role to Off to release the hart.'))
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('NPU harts')),
				E('div', { 'class': 'ai-card' }, hartsTable)
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('IPTV Multicast Hub (MSD / FCC / RTSP & Option 121)')),
				E('div', { 'class': 'ai-card' }, [
					msdSummary,
					E('div', { 'class': 'ai-row', 'style': 'margin-top: 8px' }, [
						field(_('Status'), msdEnable),
						field(_('HTTP Port'), msdPort),
						field(_('Uplink Interface'), msdIface),
						field(_('Default FCC (ip:port)'), msdFcc),
						E('div', { 'class': 'ai-field' }, [
							E('label', {}, ' '),
							msdSaveBtn
						]),
						msdMsg
					]),
					E('div', { 'class': 'ai-hint' }, _('Runs airoha-iptv-msd (MPEG-TS ring buffer + FCC fast channel switching + RTSP) and keeps Telecom/Unicom DHCP Option 121 static routes isolated in table 108.'))
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Hardware 1-to-N multicast')),
				E('div', { 'class': 'ai-card' }, [
					bridgesTable,
					E('div', { 'class': 'ai-row' }, [bridgesMsg]),
					E('div', { 'class': 'ai-hint' }, _('IGMP snooping on the LAN bridge decides which ports receive each multicast group. The forwarding plane replicates 1-to-N traffic in hardware through the multicast force port and the NPU M2U engine.'))
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Forwarding engine health')),
				feCards,
				E('div', { 'class': 'ai-hint' }, _('Shared datapath health for hardware multicast offload: PSE IQ occupancy, GDMA2 RX counters and QDMA free descriptors.'))
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('IFC classifier activity')),
				E('div', { 'class': 'ai-card' }, [
					ifcSummary,
					ifcTable,
					E('div', { 'class': 'ai-hint' }, _('Top active slots of the 64-entry IFC classifier, shared with multicast classification.'))
				])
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
