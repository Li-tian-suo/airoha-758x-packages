// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha IPTV v2 Full Fusion Hub — Overview & Mode tab:
//   - IPTV mode selector (off / routed / bridge / single_wire)
//   - VLAN & DHCP Option 60/61/121/249 settings
//   - Error-1302 bridge anti-MAC-flap protection & static FDB pin
//   - omcproxy dual-VLAN IGMP proxy orchestration
//   - Live proxy engine status matrix, DHCP lease, and bridge IGMP snooping table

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

var callSetFusionConfig = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'setFusionConfig',
	params: [
		'enabled', 'mode',
		'service_vlan', 'mcast_vlan', 'service_port', 'mcast_port',
		'iface', 'mcast_iface', 'ip4table',
		'sync_opt121_main', 'anti_mac_flap', 'static_fdb_mac',
		'omcproxy_enabled',
		'dhcp_opt60', 'dhcp_opt61', 'dhcp_opt121', 'dhcp_opt249'
	]
});

var MODE_LABELS = {
	'off': _('Off'),
	'routed': _('Routed (L3 Option 121 + Proxy)'),
	'bridge': _('Bridge (L2 Passthrough + Anti-Flap)'),
	'single_wire': _('Single-Wire Fusion (L2 + L3 Hybrid)')
};

var ENGINE_LIST = [
	'airoha-iptv-msd',
	'rtp2httpd',
	'msd_lite',
	'udpxy',
	'omcproxy',
	'airoha-iptv-m2u-joiner'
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
	'.ai-iptv h2, .ai-iptv h3, .ai-iptv h4 { color: inherit !important; background: none !important; border: 0 !important; box-shadow: none !important; padding: 0 !important; margin: 0 0 8px 0 !important; }',
	'.ai-iptv h3.ai-heading { font-size: 1.02em; font-weight: 600; }',
	'.ai-iptv .ai-section { margin: 0 0 16px 0; }',
	'.ai-iptv .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; box-sizing: border-box; min-width: 0; }',
	'.ai-iptv .ai-summary { display: flex; flex-wrap: wrap; gap: 6px 16px; font-size: 0.88em; margin-bottom: 8px; }',
	'.ai-iptv .ai-summary-item { display: inline-flex; align-items: center; gap: 6px; }',
	'.ai-iptv .ai-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(175px, 1fr)); gap: 8px; }',
	'.ai-iptv .ai-form-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(185px, 1fr)); gap: 8px 12px; align-items: end; }',
	'.ai-iptv .ai-metric-label { font-size: 0.78em; opacity: 0.8; margin-bottom: 2px; }',
	'.ai-iptv .ai-metric-value { font-size: 1.05em; font-weight: 600; font-variant-numeric: tabular-nums; overflow-wrap: anywhere; }',
	'.ai-iptv .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.82em; line-height: 1.5; white-space: nowrap; }',
	'.ai-iptv .ai-ok { color: var(--ai-ok); }',
	'.ai-iptv .ai-warn { color: var(--ai-warn); }',
	'.ai-iptv .ai-bad { color: var(--ai-bad); }',
	'.ai-iptv .ai-accent { color: var(--ai-accent); }',
	'.ai-iptv .ai-muted { color: var(--ai-muted); }',
	'.ai-iptv .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-iptv .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 8px; }',
	'.ai-iptv .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 0; }',
	'.ai-iptv .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-iptv .ai-input { width: 100%; min-width: 0; box-sizing: border-box; }',
	'.ai-iptv .ai-msg { font-size: 0.85em; overflow-wrap: anywhere; }',
	'.ai-iptv .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-iptv .ai-alert { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-bad); color: var(--ai-bad); margin-bottom: 12px; }',
	'.ai-iptv .ai-table-wrap { overflow-x: auto; }',
	'.ai-iptv table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-iptv table.ai-table th, .ai-iptv table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-iptv table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }'
].join('\n');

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

function field(label, input) {
	return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]);
}

return view.extend({
	render: function() {
		var formLoaded = false;

		var alerts = E('div', {});
		var engineGrid = E('div', { 'class': 'ai-grid' });
		var leaseSummary = E('div', { 'class': 'ai-summary' });
		var opt121Box = E('div', {});
		var guardBox = E('div', {});
		var bridgesTable = E('div', {});
		var bridgesMsg = E('span', { 'class': 'ai-msg' });
		var formMsg = E('span', { 'class': 'ai-msg' });

		var inMode = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': 'off' }, MODE_LABELS.off),
			E('option', { 'value': 'routed' }, MODE_LABELS.routed),
			E('option', { 'value': 'bridge' }, MODE_LABELS.bridge),
			E('option', { 'value': 'single_wire' }, MODE_LABELS.single_wire)
		]);
		var inIface = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'iptv' });
		var inMcastIface = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'iptv_mcast' });
		var inSvcVlan = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'e.g. 43' });
		var inMcastVlan = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'e.g. 45' });
		var inSvcPort = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'e.g. pon0.43' });
		var inMcastPort = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'e.g. pon0.45' });
		var inTable = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '1', 'max': '252', 'value': '108' });
		var inSyncMain = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '1' }, _('Enabled')),
			E('option', { 'value': '0' }, _('Disabled'))
		]);
		var inAntiFlap = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '1' }, _('Enabled (Error-1302 guard)')),
			E('option', { 'value': '0' }, _('Disabled'))
		]);
		var inStaticFdb = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'aa:bb:cc:dd:ee:ff' });
		var inOmcproxy = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '0' }, _('Disabled')),
			E('option', { 'value': '1' }, _('Enabled (dual-VLAN IGMP proxy)'))
		]);
		var inOpt60 = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'e.g. CTCIPTV' });
		var inOpt61 = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'optional client ID' });
		var inOpt121 = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '1' }, _('Request & install')),
			E('option', { 'value': '0' }, _('Ignore'))
		]);
		var inOpt249 = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '1' }, _('Request & install')),
			E('option', { 'value': '0' }, _('Ignore'))
		]);
		var saveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Save & apply IPTV mode'));

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function renderEngines(engines, activeEngine) {
			var cards = [];
			for (var i = 0; i < ENGINE_LIST.length; i++) {
				var name = ENGINE_LIST[i];
				var st = (engines && engines[name]) ? engines[name] : {};
				var label = st.running ? _('running') : (st.installed ? _('installed') : _('missing'));
				var cls = st.running ? 'ai-ok' : (st.installed ? 'ai-accent' : 'ai-muted');
				cards.push(E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-metric-label' }, name + (name === activeEngine ? ' ★' : '')),
					E('div', { 'class': 'ai-metric-value' }, [badge(label, cls)])
				]));
			}
			fill(engineGrid, cards);
		}

		function renderGuard(guard) {
			var rows = [];
			['service_port', 'mcast_port'].forEach(function(key) {
				var g = guard && guard[key];
				if (!g)
					return;
				rows.push(E('tr', {}, [
					E('td', {}, g.port),
					E('td', {}, key === 'service_port' ? _('Service port') : _('Multicast port')),
					E('td', {}, g.learning === '0' ? badge(_('off'), 'ai-ok') : (g.learning === '1' ? badge(_('on'), 'ai-warn') : _('unavailable'))),
					E('td', {}, g.isolated === '1' ? badge(_('on'), 'ai-ok') : (g.isolated === '0' ? badge(_('off'), 'ai-muted') : _('unavailable'))),
					E('td', {}, g.unicast_flood ?? _('unavailable')),
					E('td', {}, g.broadcast_flood ?? _('unavailable')),
					E('td', {}, g.multicast_router ?? _('unavailable'))
				]));
			});
			if (rows.length === 0) {
				fill(guardBox, [E('div', { 'class': 'ai-hint' }, _('No active bridge port guard sysfs nodes detected yet. Configure service/multicast ports in Bridge or Single-Wire mode.'))]);
				return;
			}
			fill(guardBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
				E('thead', {}, E('tr', {}, [
					E('th', {}, _('Port')),
					E('th', {}, _('Role')),
					E('th', {}, _('Learning')),
					E('th', {}, _('Isolated')),
					E('th', {}, _('Unicast flood')),
					E('th', {}, _('Bcast flood')),
					E('th', {}, _('MCast router'))
				])),
				E('tbody', {}, rows)
			]))]);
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
			var tbody = E('tbody', {});
			for (var i = 0; i < list.length; i++) {
				(function(b) {
					var on = b.igmp_snooping === '1';
					var isLan = (b.name === 'br-lan' || b.section === 'lan');
					var btn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' },
						on ? _('Disable snooping') : _('Enable snooping'));
					btn.addEventListener('click', function() {
						var target = on ? 0 : 1;
						var warn = (isLan && target === 1)
							? _('Enabling IGMP snooping on %s may disrupt mDNS/HomeKit. Continue?').format(b.name)
							: _('Change IGMP snooping on bridge %s?').format(b.name);
						if (!confirm(warn))
							return;
						btn.disabled = true;
						setMsg(bridgesMsg, _('Applying…'), 'ai-muted');
						callSafe(function() { return callSetIgmp(b.name, target); }).then(function(res) {
							btn.disabled = false;
							if (res && res.ok) {
								setMsg(bridgesMsg, res.warning ? (_('IGMP snooping updated, warning') + ': ' + res.warning) : _('IGMP snooping updated'), res.warning ? 'ai-warn' : 'ai-ok');
								refresh();
							}
							else {
								setMsg(bridgesMsg, _('Updating IGMP snooping failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
							}
						});
					});
					tbody.appendChild(E('tr', {}, [
						E('td', {}, b.name + (isLan ? ' ' : '')),
						E('td', {}, b.kind === 'device' ? _('bridge device') : _('bridge interface')),
						E('td', {}, b.ports && b.ports.length ? b.ports.join(' ') : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
						E('td', {}, on ? badge(_('enabled'), isLan ? 'ai-warn' : 'ai-ok') : badge(_('disabled'), 'ai-muted')),
						E('td', {}, btn)
					]));
				})(list[i]);
			}
			fill(bridgesTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
				E('thead', {}, E('tr', {}, [
					E('th', {}, _('Bridge')),
					E('th', {}, _('Type')),
					E('th', {}, _('Ports')),
					E('th', {}, _('IGMP snooping')),
					E('th', {}, _('Action'))
				])),
				tbody
			]))]);
		}

		function applyOverview(res) {
			if (!res || res.__rpcError) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('RPC request failed') + ': ' + boxErrorText(res))]);
				return;
			}
			fill(alerts, []);

			var msd = res.msd || {};
			var g = msd.global || {};
			var up = msd.uplink || {};
			var mc = msd.config || {};

			if (!formLoaded) {
				inMode.value = g.mode || 'off';
				inIface.value = up.iface || 'iptv';
				inMcastIface.value = up.mcast_iface || 'iptv_mcast';
				inSvcVlan.value = g.service_vlan || '';
				inMcastVlan.value = g.mcast_vlan || '';
				inSvcPort.value = g.service_port || '';
				inMcastPort.value = g.mcast_port || '';
				inTable.value = String(up.ip4table != null ? up.ip4table : 108);
				inSyncMain.value = up.sync_opt121_main === false ? '0' : '1';
				inAntiFlap.value = up.anti_mac_flap === false ? '0' : '1';
				inStaticFdb.value = up.static_fdb_mac || '';
				inOmcproxy.value = up.omcproxy_enabled ? '1' : '0';
				inOpt60.value = up.dhcp_opt60 || '';
				inOpt61.value = up.dhcp_opt61 || '';
				inOpt121.value = up.dhcp_opt121 === false ? '0' : '1';
				inOpt249.value = up.dhcp_opt249 === false ? '0' : '1';
				formLoaded = true;
			}

			renderEngines(res.engines, mc.engine || 'airoha-iptv-msd');
			renderGuard(res.bridge_guard);
			renderBridges(res.bridges);

			var lease = msd.lease;
			var lItems = [];
			if (lease && lease.ip) {
				lItems.push(E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Lease IP') + ':'), E('span', {}, lease.ip)]));
				if (lease.router)
					lItems.push(E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Gateway') + ':'), E('span', {}, lease.router)]));
				lItems.push(E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Table') + ':'), E('span', {}, lease.table || '108')]));
				lItems.push(E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Option 121 routes') + ':'), E('span', {}, String(lease.opt121_count || (msd.opt121 ? msd.opt121.length : 0)))]));
			}
			else {
				lItems.push(E('span', { 'class': 'ai-muted' }, _('No active IPTV DHCP lease recorded in /var/run/airoha-iptv-v2/lease.env.')));
			}
			fill(leaseSummary, lItems);

			var routes = msd.opt121 || [];
			if (routes.length > 0) {
				var rRows = routes.map(function(r) {
					return E('tr', {}, [E('td', {}, r.dest), E('td', {}, r.gw)]);
				});
				fill(opt121Box, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
					E('thead', {}, E('tr', {}, [E('th', {}, _('Destination CIDR')), E('th', {}, _('Gateway'))])),
					E('tbody', {}, rRows)
				]))]);
			}
			else {
				fill(opt121Box, []);
			}
		}

		function refresh() {
			return callSafe(callOverview).then(applyOverview);
		}

		saveBtn.addEventListener('click', function() {
			var mode = inMode.value;
			var tbl = parseInt(inTable.value, 10);
			saveBtn.disabled = true;
			setMsg(formMsg, _('Applying…'), 'ai-muted');
			callSafe(function() {
				return callSetFusionConfig(
					mode === 'off' ? 0 : 1, mode,
					inSvcVlan.value.trim(), inMcastVlan.value.trim(),
					inSvcPort.value.trim(), inMcastPort.value.trim(),
					inIface.value.trim() || 'iptv', inMcastIface.value.trim(),
					isNaN(tbl) ? 108 : tbl,
					parseInt(inSyncMain.value, 10),
					parseInt(inAntiFlap.value, 10),
					inStaticFdb.value.trim(),
					parseInt(inOmcproxy.value, 10),
					inOpt60.value.trim(),
					inOpt61.value.trim(),
					parseInt(inOpt121.value, 10),
					parseInt(inOpt249.value, 10)
				);
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(formMsg, _('IPTV mode saved and applied'), 'ai-ok');
					formLoaded = false;
					refresh();
				}
				else {
					setMsg(formMsg, _('Saving failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		var content = E('div', { 'class': 'ai-iptv' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Engine & Helper Status')),
				engineGrid
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('IPTV Mode, VLANs & DHCP Options')),
				E('div', { 'class': 'ai-form-grid' }, [
					field(_('IPTV mode'), inMode),
					field(_('Uplink L3 interface'), inIface),
					field(_('Multicast interface'), inMcastIface),
					field(_('Service VLAN ID'), inSvcVlan),
					field(_('Multicast VLAN ID'), inMcastVlan),
					field(_('Service bridge port'), inSvcPort),
					field(_('Multicast bridge port'), inMcastPort),
					field(_('Isolated route table ID'), inTable),
					field(_('Sync Option 121 to main'), inSyncMain),
					field(_('Anti-MAC-flap protection'), inAntiFlap),
					field(_('Static FDB MAC (optional)'), inStaticFdb),
					field(_('omcproxy IGMP proxy'), inOmcproxy),
					field(_('DHCP Option 60 (Vendor Class)'), inOpt60),
					field(_('DHCP Option 61 (Client ID)'), inOpt61),
					field(_('DHCP Option 121 (Classless routes)'), inOpt121),
					field(_('DHCP Option 249 (MS routes)'), inOpt249)
				]),
				E('div', { 'class': 'ai-row' }, [saveBtn, formMsg]),
				E('div', { 'class': 'ai-hint' }, _('Bridge & Single-Wire modes apply Error-1302 anti-MAC-flap protection (learning off + isolated on on multicast port, optional static FDB on service port) while keeping br-lan igmp_snooping=0 so mDNS/HomeKit stays intact.'))
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Active IPTV DHCP Lease & Option 121 Routes')),
				leaseSummary,
				opt121Box
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Bridge Port Anti-MAC-Flap State')),
				guardBox
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Bridge IGMP Snooping')),
				bridgesTable,
				E('div', { 'class': 'ai-row' }, [bridgesMsg]),
				E('div', { 'class': 'ai-hint' }, _('Keep br-lan IGMP snooping disabled (0) for mDNS/HomeKit discovery. Enable snooping only on dedicated IPTV bridges (e.g. br-iptv).'))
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
