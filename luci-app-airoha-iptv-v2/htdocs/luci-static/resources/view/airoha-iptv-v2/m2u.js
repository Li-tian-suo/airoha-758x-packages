// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha IPTV v2 Full Fusion Hub — NPU 0-CPU M2U & Group Keeper tab:
//   - OpenNPU M2U role 6 status, heartbeat delta, and role 0/6 assignment
//   - airoha-iptv-m2u-joiner multicast group membership keeper
//   - Forwarding engine health & IFC classifier counters

'use strict';
'require view';
'require poll';
'require rpc';

var callOverview = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'overview',
	params: []
});

var callSetRole = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'setRole',
	params: ['hart', 'role']
});

var callSetM2uConfig = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'setM2uConfig',
	params: ['enabled', 'ifname', 'rejoin_sec', 'groups']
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
	'.ai-iptv { --ai-card-bg: rgba(127,127,127,0.08); --ai-card-border: rgba(127,127,127,0.28); --ai-ok: #1a7f37; --ai-warn: #9a6700; --ai-bad: #cf222e; --ai-accent: #0969da; --ai-muted: rgba(110,118,129,0.95); color: inherit; line-height: 1.45; max-width: 1300px; }',
	'@media (prefers-color-scheme: dark) { .ai-iptv { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); } }',
	'html.dark .ai-iptv, body.dark .ai-iptv, [data-theme="dark"] .ai-iptv, [data-bs-theme="dark"] .ai-iptv { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); }',
	'.ai-iptv h3.ai-heading { font-size: 1.02em; font-weight: 600; margin: 0 0 8px 0; color: inherit; background: none; border: 0; padding: 0; }',
	'.ai-iptv .ai-section { margin: 0 0 16px 0; }',
	'.ai-iptv .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; box-sizing: border-box; }',
	'.ai-iptv .ai-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(175px, 1fr)); gap: 8px; }',
	'.ai-iptv .ai-grid-cards { display: grid; grid-template-columns: repeat(auto-fill, minmax(290px, 1fr)); gap: 10px; }',
	'.ai-iptv .ai-form-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(180px, 1fr)); gap: 8px 12px; align-items: end; }',
	'.ai-iptv .ai-kv { display: grid; grid-template-columns: repeat(auto-fit, minmax(110px, 1fr)); gap: 6px 10px; font-variant-numeric: tabular-nums; }',
	'.ai-iptv .ai-kv-label { font-size: 0.75em; opacity: 0.8; } .ai-iptv .ai-kv-value { font-size: 0.96em; font-weight: 600; }',
	'.ai-iptv .ai-hart-head { display: flex; justify-content: space-between; align-items: center; gap: 8px; margin-bottom: 6px; }',
	'.ai-iptv .ai-metric-label { font-size: 0.78em; opacity: 0.8; } .ai-iptv .ai-metric-value { font-size: 1.12em; font-weight: 600; font-variant-numeric: tabular-nums; }',
	'.ai-iptv .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.8em; line-height: 1.5; white-space: nowrap; }',
	'.ai-iptv .ai-ok { color: var(--ai-ok); } .ai-iptv .ai-warn { color: var(--ai-warn); } .ai-iptv .ai-bad { color: var(--ai-bad); } .ai-iptv .ai-accent { color: var(--ai-accent); } .ai-iptv .ai-muted { color: var(--ai-muted); } .ai-iptv .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-iptv .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 0; } .ai-iptv .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-iptv .ai-input { width: 100%; min-width: 0; box-sizing: border-box; }',
	'.ai-iptv textarea.ai-ta { width: 100%; min-height: 110px; font-family: monospace; font-size: 12px; box-sizing: border-box; }',
	'.ai-iptv .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 8px; }',
	'.ai-iptv .ai-summary { display: flex; flex-wrap: wrap; gap: 6px 16px; font-size: 0.88em; margin-bottom: 8px; }',
	'.ai-iptv .ai-msg { font-size: 0.85em; } .ai-iptv .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-iptv .ai-alert { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-bad); color: var(--ai-bad); margin-bottom: 12px; }',
	'.ai-iptv .ai-table-wrap { overflow-x: auto; }',
	'.ai-iptv table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-iptv table.ai-table th, .ai-iptv table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-iptv table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }'
].join('\n');

function isNum(v) { return typeof v === 'number' && isFinite(v); }
function fmtInt(v) { return isNum(v) ? String(Math.round(v)) : null; }
function fmtBytes(v) {
	if (!isNum(v)) return null;
	var u = ['B', 'KiB', 'MiB', 'GiB', 'TiB'], i = 0, n = v;
	while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
	return (i === 0 ? String(Math.round(n)) : n.toFixed(1)) + ' ' + u[i];
}
function fill(node, children) { node.textContent = ''; for (var i = 0; i < children.length; i++) node.appendChild(children[i]); }
function badge(text, cls) { return E('span', { 'class': 'ai-badge ' + (cls || '') }, text); }
function field(label, input) { return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]); }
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

return view.extend({
	render: function() {
		var prevHb = {};
		var joinerLoaded = false;

		var alerts = E('div', {});
		var m2uBox = E('div', { 'class': 'ai-grid-cards' });
		var m2uNote = E('div', { 'class': 'ai-hint' });
		var hartsTable = E('div', {});
		var roleMsg = E('span', { 'class': 'ai-msg' });
		var joinerSummary = E('div', { 'class': 'ai-summary' });
		var joinerMsg = E('span', { 'class': 'ai-msg' });
		var feCards = E('div', { 'class': 'ai-grid' });
		var ifcSummary = E('div', { 'class': 'ai-summary' });
		var ifcTable = E('div', {});

		var hartSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		var roleSelect = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '0' }, ROLE_LABELS[0]),
			E('option', { 'value': '6' }, ROLE_LABELS[6])
		]);
		var roleBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Apply role'));

		var inJoinEn = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '0' }, _('Disabled')),
			E('option', { 'value': '1' }, _('Enabled'))
		]);
		var inJoinIf = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'auto (uplink multicast IF)' });
		var inJoinRejoin = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '3600', 'value': '60' });
		var inJoinGroups = E('textarea', { 'class': 'ai-ta cbi-input-textarea', 'placeholder': '239.45.3.1\n239.45.3.2\n...' });
		var joinSaveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Save & apply group keeper'));

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function renderM2uCard(rec) {
			var hb = isNum(rec.heartbeat) ? rec.heartbeat : null;
			var delta = null;
			if (hb != null) {
				if (prevHb[rec.hart] != null) delta = hb - prevHb[rec.hart];
				prevHb[rec.hart] = hb;
			}
			else {
				prevHb[rec.hart] = null;
			}
			var role = (rec.role != null && ROLE_LABELS[rec.role]) ? ROLE_LABELS[rec.role] : null;
			return E('div', { 'class': 'ai-card' }, [
				E('div', { 'class': 'ai-hart-head' }, [
					E('strong', {}, _('Hart') + ' ' + rec.hart),
					badge(role || _('unavailable'), role ? 'ai-accent' : 'ai-muted')
				]),
				E('div', { 'class': 'ai-kv' }, [
					E('div', {}, [E('div', { 'class': 'ai-kv-label' }, _('Online')), E('div', { 'class': 'ai-kv-value' }, [badge(rec.online ? _('online') : _('offline'), rec.online ? 'ai-ok' : 'ai-bad')])]),
					E('div', {}, [E('div', { 'class': 'ai-kv-label' }, _('Heartbeat')), E('div', { 'class': 'ai-kv-value' }, hb != null ? fmtInt(hb) : _('unavailable'))]),
					E('div', {}, [E('div', { 'class': 'ai-kv-label' }, _('Delta')), E('div', { 'class': 'ai-kv-value' }, delta != null ? ((delta > 0 ? '+' : '') + fmtInt(delta)) : _('unavailable'))]),
					E('div', {}, [E('div', { 'class': 'ai-kv-label' }, _('Faults')), E('div', { 'class': 'ai-kv-value' + (rec.faults > 0 ? ' ai-bad' : '') }, isNum(rec.faults) ? fmtInt(rec.faults) : _('unavailable'))]),
					E('div', {}, [E('div', { 'class': 'ai-kv-label' }, _('Mbox timeouts')), E('div', { 'class': 'ai-kv-value' + (rec.mailbox_timeouts > 0 ? ' ai-bad' : '') }, isNum(rec.mailbox_timeouts) ? fmtInt(rec.mailbox_timeouts) : _('unavailable'))])
				])
			]);
		}

		function applyOverview(res) {
			if (!res || res.__rpcError) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('RPC request failed'))]);
				return;
			}
			if (!res.cli)
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('airoha-soc-ctl is not installed. NPU & FE telemetry is unavailable.'))]);
			else
				fill(alerts, []);

			var m2uCfg = (res.msd && res.msd.m2u) || {};
			var eng = (res.engines && res.engines['airoha-iptv-m2u-joiner']) || {};
			if (!joinerLoaded) {
				inJoinEn.value = m2uCfg.enabled ? '1' : '0';
				inJoinIf.value = m2uCfg.ifname || '';
				inJoinRejoin.value = String(m2uCfg.rejoin_sec != null ? m2uCfg.rejoin_sec : 60);
				inJoinGroups.value = Array.isArray(m2uCfg.groups) ? m2uCfg.groups.join('\n') : '';
				joinerLoaded = true;
			}
			fill(joinerSummary, [
				E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Helper binary') + ': '), eng.installed ? badge(_('installed'), 'ai-ok') : badge(_('missing'), 'ai-warn')]),
				E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Daemon') + ': '), eng.running ? badge(_('running'), 'ai-ok') : badge(_('stopped'), 'ai-muted')]),
				E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Configured groups') + ': '), E('strong', {}, String(Array.isArray(m2uCfg.groups) ? m2uCfg.groups.length : 0))])
			]);

			var harts = (res.harts && res.harts.ok && Array.isArray(res.harts.data)) ? res.harts.data : null;
			if (res.has_npu === false) {
				roleBtn.disabled = true;
				fill(m2uBox, []);
				m2uNote.textContent = _('This board operates in PPE standalone mode without NPU harts; airoha-iptv-m2u-joiner can still hold IGMP group memberships for upstream OLT forwarding.');
				fill(hartsTable, []);
			}
			else if (harts) {
				var m2u = harts.filter(function(r) { return r.role === 6 || (typeof r.app === 'string' && /m2u/i.test(r.app)); });
				fill(m2uBox, m2u.map(renderM2uCard));
				m2uNote.textContent = m2u.length ? _('Heartbeat delta is measured across 5 s polls; stalled heartbeats indicate a wedged M2U hart.') : _('No NPU hart currently has the IPTV M2U role (6) assigned.');
				if (hartSelect.value === '') {
					hartSelect.textContent = '';
					harts.forEach(function(r) { hartSelect.appendChild(E('option', { 'value': String(r.hart) }, String(r.hart))); });
				}
				fill(hartsTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
					E('thead', {}, E('tr', {}, [E('th', {}, _('Hart')), E('th', {}, _('Role')), E('th', {}, _('Online')), E('th', {}, _('Heartbeat')), E('th', {}, _('Faults')), E('th', {}, _('App'))])),
					E('tbody', {}, harts.map(function(r) {
						return E('tr', {}, [
							E('td', {}, String(r.hart)),
							E('td', {}, (r.role != null && ROLE_LABELS[r.role]) ? ROLE_LABELS[r.role] : _('unavailable')),
							E('td', {}, typeof r.online === 'boolean' ? badge(r.online ? _('online') : _('offline'), r.online ? 'ai-ok' : 'ai-bad') : _('unavailable')),
							E('td', {}, isNum(r.heartbeat) ? fmtInt(r.heartbeat) : _('unavailable')),
							E('td', {}, isNum(r.faults) ? fmtInt(r.faults) : _('unavailable')),
							E('td', {}, r.app || _('unavailable'))
						]);
					}))
				]))]);
			}
			else {
				fill(m2uBox, []);
				fill(hartsTable, []);
			}

			var fe = (res.fe && res.fe.ok && res.fe.data) ? res.fe.data : null;
			fill(feCards, fe ? [
				metric(_('P2 IQ count'), fmtInt(fe.p2_iq_pcnt)),
				metric(_('Total IQ count'), fmtInt(fe.total_iq_pcnt)),
				metric(_('GDMA2 RX good'), fmtInt(fe.gdma2_rx_ok)),
				metric(_('GDMA2 RX dropped'), fmtInt(fe.gdma2_rx_drop), fe.gdma2_rx_drop > 0 ? 'ai-bad' : null),
				metric(_('QDMA0 free dscp'), fmtInt(fe.qdma0_free_dscp)),
				metric(_('QDMA1 free dscp'), fmtInt(fe.qdma1_free_dscp))
			] : [metric(_('FE telemetry'), null)]);

			var ifc = (res.ifc && res.ifc.ok && Array.isArray(res.ifc.data)) ? res.ifc.data : null;
			if (ifc) {
				var totalHits = 0, active = 0, top = [];
				ifc.forEach(function(r) {
					if (isNum(r.hits)) { totalHits += r.hits; if (r.hits > 0) top.push(r); }
					if ((isNum(r.hits) && r.hits > 0) || r.active) active++;
				});
				top.sort(function(a, b) { return (b.hits || 0) - (a.hits || 0); });
				fill(ifcSummary, [
					E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Active slots') + ': '), E('strong', {}, String(active))]),
					E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Total hits') + ': '), E('strong', {}, String(totalHits))])
				]);
				fill(ifcTable, top.length ? [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
					E('thead', {}, E('tr', {}, [E('th', {}, _('Slot')), E('th', {}, _('Hits')), E('th', {}, _('Packets')), E('th', {}, _('Bytes'))])),
					E('tbody', {}, top.slice(0, 8).map(function(t) {
						return E('tr', {}, [E('td', {}, String(t.slot)), E('td', {}, fmtInt(t.hits) ?? '-'), E('td', {}, fmtInt(t.packets) ?? '-'), E('td', {}, fmtBytes(t.bytes) ?? '-')]);
					}))
				]))] : [E('div', { 'class': 'ai-hint' }, _('No active IFC classifier slots reported.'))]);
			}
			else {
				fill(ifcSummary, []);
				fill(ifcTable, [E('div', { 'class': 'ai-hint' }, _('IFC classifier counters unavailable.'))]);
			}
		}

		function refresh() {
			return callSafe(callOverview).then(applyOverview);
		}

		roleBtn.addEventListener('click', function() {
			var hart = parseInt(hartSelect.value, 10);
			var role = parseInt(roleSelect.value, 10);
			if (!(hart >= 0 && hart <= 7) || (role !== 0 && role !== 6)) {
				setMsg(roleMsg, _('Select a valid hart and role (0 or 6).'), 'ai-bad');
				return;
			}
			if (!confirm(_('Set Hart %d to role "%s"?').format(hart, ROLE_LABELS[role])))
				return;
			roleBtn.disabled = true;
			setMsg(roleMsg, _('Applying…'), 'ai-muted');
			callSafe(function() { return callSetRole(hart, role); }).then(function(r) {
				roleBtn.disabled = false;
				setMsg(roleMsg, (r && r.ok) ? _('Role applied') : (_('Failed') + ': ' + (r && r.error ? r.error : _('no response'))), (r && r.ok) ? 'ai-ok' : 'ai-bad');
				if (r && r.ok) refresh();
			});
		});

		joinSaveBtn.addEventListener('click', function() {
			var groups = inJoinGroups.value.split(/[\s,;]+/).map(function(s) { return s.trim(); }).filter(Boolean);
			joinSaveBtn.disabled = true;
			setMsg(joinerMsg, _('Applying…'), 'ai-muted');
			callSafe(function() {
				return callSetM2uConfig(parseInt(inJoinEn.value, 10), inJoinIf.value.trim(), parseInt(inJoinRejoin.value, 10) || 60, groups);
			}).then(function(r) {
				joinSaveBtn.disabled = false;
				if (r && r.ok) {
					setMsg(joinerMsg, _('Saved %d multicast groups and reloaded service').format(r.count || 0), 'ai-ok');
					joinerLoaded = false;
					refresh();
				}
				else {
					setMsg(joinerMsg, _('Failed') + ': ' + (r && r.error ? r.error : _('no response')), 'ai-bad');
				}
			});
		});

		var content = E('div', { 'class': 'ai-iptv' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('OpenNPU 0-CPU M2U (Role 6)')),
				m2uBox,
				m2uNote,
				E('div', { 'class': 'ai-row' }, [
					field(_('Hart'), hartSelect),
					field(_('Role'), roleSelect),
					E('div', { 'class': 'ai-field' }, [E('label', {}, ' '), roleBtn]),
					roleMsg
				])
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Multicast Group Membership Keeper (airoha-iptv-m2u-joiner)')),
				joinerSummary,
				E('div', { 'class': 'ai-form-grid' }, [
					field(_('Status'), inJoinEn),
					field(_('Uplink interface'), inJoinIf),
					field(_('IGMP rejoin interval (s)'), inJoinRejoin)
				]),
				E('div', { 'style': 'margin-top:8px' }, [field(_('Multicast groups (one IPv4 group per line, max 32)'), inJoinGroups)]),
				E('div', { 'class': 'ai-row' }, [joinSaveBtn, joinerMsg])
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('NPU Harts')),
				hartsTable
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Forwarding Engine Health')),
				feCards
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('IFC Classifier Activity')),
				ifcSummary,
				ifcTable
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
