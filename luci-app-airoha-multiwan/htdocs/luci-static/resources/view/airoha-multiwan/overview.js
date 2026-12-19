// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha multi-WAN cockpit: optical and 10G copper multi-dial through netifd,
// bridge / hybrid control and hardware source-MAC binding configuration.

'use strict';
'require view';
'require poll';
'require rpc';

var callOverview = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'overview',
	params: []
});

var callAddDial = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'addDial',
	params: ['name', 'parent', 'vlan', 'proto', 'username', 'password']
});

var callDeleteDial = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'deleteDial',
	params: ['name']
});

var callAttachBridge = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'attachBridge',
	params: ['bridge', 'parent', 'vlan']
});

var callDetachBridge = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'detachBridge',
	params: ['bridge', 'port']
});

var callAddBinding = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'addBinding',
	params: ['mac', 'wan']
});

var callDelBinding = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'delBinding',
	params: ['mac']
});

var callSetTracking = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'setTracking',
	params: ['enabled', 'track_interval', 'tcn_enabled', 'probe_ip']
});

var LINE_LABELS = [
	_('Down'),
	_('Registering'),
	_('Online (O5)')
];

var CSS = [
	'.ai-mw {',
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
	'  .ai-mw {',
	'    --ai-card-bg: rgba(255,255,255,0.06);',
	'    --ai-card-border: rgba(255,255,255,0.17);',
	'    --ai-ok: #56d364;',
	'    --ai-warn: #e3b341;',
	'    --ai-bad: #ff7b72;',
	'    --ai-accent: #79c0ff;',
	'    --ai-muted: rgba(200,205,212,0.85);',
	'  }',
	'}',
	'html.dark .ai-mw, body.dark .ai-mw, [data-theme="dark"] .ai-mw, [data-bs-theme="dark"] .ai-mw {',
	'  --ai-card-bg: rgba(255,255,255,0.06);',
	'  --ai-card-border: rgba(255,255,255,0.17);',
	'  --ai-ok: #56d364;',
	'  --ai-warn: #e3b341;',
	'  --ai-bad: #ff7b72;',
	'  --ai-accent: #79c0ff;',
	'  --ai-muted: rgba(200,205,212,0.85);',
	'}',
	'.ai-mw h2, .ai-mw h3, .ai-mw h4 {',
	'  color: inherit !important;',
	'  background: none !important;',
	'  border: 0 !important;',
	'  box-shadow: none !important;',
	'  text-shadow: none !important;',
	'  padding: 0 !important;',
	'  margin: 0 0 8px 0 !important;',
	'  min-height: 0 !important;',
	'}',
	'.ai-mw h3.ai-heading { font-size: 1.02em; font-weight: 600; }',
	'.ai-mw .ai-section { margin: 0 0 16px 0; }',
	'.ai-mw .ai-card {',
	'  background: var(--ai-card-bg);',
	'  border: 1px solid var(--ai-card-border);',
	'  border-radius: 6px;',
	'  padding: 10px 12px;',
	'  box-sizing: border-box;',
	'  min-width: 0;',
	'}',
	'.ai-mw .ai-summary { display: flex; flex-wrap: wrap; gap: 6px 16px; font-size: 0.88em; }',
	'.ai-mw .ai-summary-item { display: inline-flex; align-items: center; gap: 6px; }',
	'.ai-mw .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 6px; }',
	'.ai-mw .ai-form-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr)); gap: 8px; align-items: end; }',
	'.ai-mw .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 120px; }',
	'.ai-mw .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-mw .ai-input { min-width: 0; max-width: 100%; }',
	'.ai-mw .ai-msg { font-size: 0.85em; overflow-wrap: anywhere; }',
	'.ai-mw .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-mw .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.82em; line-height: 1.5; white-space: nowrap; }',
	'.ai-mw .ai-ok { color: var(--ai-ok); }',
	'.ai-mw .ai-warn { color: var(--ai-warn); }',
	'.ai-mw .ai-bad { color: var(--ai-bad); }',
	'.ai-mw .ai-accent { color: var(--ai-accent); }',
	'.ai-mw .ai-muted { color: var(--ai-muted); }',
	'.ai-mw .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-mw .ai-alert { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-bad); color: var(--ai-bad); margin-bottom: 12px; }',
	'.ai-mw .ai-table-wrap { overflow-x: auto; }',
	'.ai-mw table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-mw table.ai-table th, .ai-mw table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; vertical-align: middle; }',
	'.ai-mw table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }',
	'.ai-mw .ai-port-chip { display: inline-flex; align-items: center; gap: 4px; margin: 2px 6px 2px 0; padding: 1px 4px 1px 6px; border: 1px solid var(--ai-card-border); border-radius: 4px; font-size: 0.85em; }',
	'.ai-mw .ai-port-chip button { font-size: 0.85em; padding: 0 4px; min-height: 0; line-height: 1.4; }',
	'.ai-mw .ai-form-title { font-size: 0.9em; font-weight: 600; margin: 12px 0 6px; }'
].join('\n');

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function fmtInt(v) {
	if (!isNum(v))
		return null;
	return String(Math.round(v));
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

function lineBadge(v) {
	if (v === 2) return badge(LINE_LABELS[2], 'ai-ok');
	if (v === 1) return badge(LINE_LABELS[1], 'ai-warn');
	if (v === 0) return badge(LINE_LABELS[0], 'ai-bad');
	return badge(_('unavailable'), 'ai-muted');
}

function parentSourceLabel(source) {
	if (source === 'pon') return _('xPON netdev');
	if (source === 'base') return _('802.1Q base device');
	if (source === 'interface') return _('interface device');
	return _('network device');
}

return view.extend({
	render: function() {
		var alerts = E('div', {});
		var opticalSummary = E('div', { 'class': 'ai-summary' });
		var pcsBox = E('div', {});
		var dialsBox = E('div', {});
		var bridgesBox = E('div', {});
		var bindingsBox = E('div', {});

		var dialMsg = E('span', { 'class': 'ai-msg' });
		var bridgeMsg = E('span', { 'class': 'ai-msg' });
		var bindMsg = E('span', { 'class': 'ai-msg' });

		var inName = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '15', 'placeholder': 'wan2', 'autocomplete': 'off' });
		var inVlan = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '4094', 'step': '1', 'value': '0' });
		var inProto = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': 'pppoe' }, _('PPPoE')),
			E('option', { 'value': 'dhcp' }, _('DHCPv4')),
			E('option', { 'value': 'dhcpv6' }, _('DHCPv6'))
		]);
		var inUser = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '64', 'autocomplete': 'off' });
		var inPass = E('input', { 'type': 'password', 'class': 'ai-input cbi-input-text', 'maxlength': '64', 'autocomplete': 'new-password' });
		var parentSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		var addDialBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Add dial'));

		var bridgeSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		var attachParentSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		var attachVlan = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '4094', 'step': '1', 'value': '0' });
		var attachBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Attach to bridge'));

		var bindMac = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '17', 'placeholder': 'aa:bb:cc:dd:ee:ff', 'autocomplete': 'off' });
		var bindWan = E('select', { 'class': 'ai-input cbi-input-select' });
		var bindBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Add binding'));

		var trackSummary = E('div', { 'class': 'ai-summary' });
		var trackEnable = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '0' }, _('Disabled')),
			E('option', { 'value': '1' }, _('Enabled'))
		]);
		var trackTcn = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '0' }, _('Off')),
			E('option', { 'value': '1' }, _('1D-TCN Forecast'))
		]);
		var trackInterval = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '2', 'max': '60', 'value': '5' });
		var trackProbeIp = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'value': '223.5.5.5' });
		var trackSaveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Apply tracking'));
		var trackMsg = E('span', { 'class': 'ai-msg' });
		var trackLoaded = false;

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function field(label, input) {
			return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]);
		}

		function syncOptions(select, values, labels, placeholder) {
			var key = values.join('\u0001');
			if (select.getAttribute('data-key') === key)
				return;

			var current = select.value;
			select.textContent = '';

			if (values.length === 0) {
				select.appendChild(E('option', { 'value': '' }, placeholder || _('unavailable')));
				select.setAttribute('data-key', key);
				return;
			}

			for (var i = 0; i < values.length; i++)
				select.appendChild(E('option', { 'value': values[i] }, labels[i]));

			if (values.indexOf(current) >= 0)
				select.value = current;

			select.setAttribute('data-key', key);
		}

		function renderOptical(res) {
			var items = [];

			if (res.__rpcError) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('RPC request failed') + (res.__rpcError ? ': ' + res.__rpcError : ''))]);
				return;
			}

			if (!res.cli) {
				items.push(E('span', { 'class': 'ai-unavailable' }, _('Optical line telemetry is unavailable because the SoC control CLI is not installed.')));
				fill(opticalSummary, items);
				renderPcs(null);
				return;
			}

			if (res.state && res.state.ok) {
				var s = res.state.data;
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Optical line') + ':'),
					lineBadge(s.line_state)
				]));
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Mode') + ':'),
					E('span', {}, s.mode != null ? String(s.mode) : _('unavailable'))
				]));
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Network device') + ':'),
					E('span', {}, s.netdev != null ? s.netdev : _('unavailable'))
				]));
			}
			else {
				items.push(E('span', { 'class': 'ai-unavailable' }, _('Optical line state is unavailable') + ': ' + boxErrorText(res.state)));
			}

			if (res.caps && res.caps.ok && res.caps.data) {
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Chip family') + ':'),
					E('span', {}, res.caps.data.chip != null ? String(res.caps.data.chip) : _('unavailable'))
				]));
			}

			fill(opticalSummary, items);
			renderPcs(res.pcs);
		}

		function renderPcs(box) {
			if (!box || !box.ok) {
				fill(pcsBox, [E('div', { 'class': 'ai-hint ai-bad' }, _('PCS port status is unavailable') + ': ' + boxErrorText(box))]);
				return;
			}

			var list = box.data || [];
			if (list.length === 0) {
				fill(pcsBox, [E('div', { 'class': 'ai-hint' }, _('No PCS ports were reported.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Port')),
				E('th', {}, _('Link')),
				E('th', {}, _('Speed (Mbps)')),
				E('th', {}, _('Rate adaptation')),
				E('th', {}, _('Global digital resets'))
			]));

			var tbody = E('tbody', {});
			for (var i = 0; i < list.length; i++) {
				var p = list[i];
				tbody.appendChild(E('tr', {}, [
					E('td', {}, p.port != null ? String(p.port) : _('unavailable')),
					E('td', {}, typeof p.link === 'boolean' ? badge(p.link ? _('link up') : _('link down'), p.link ? 'ai-ok' : 'ai-bad') : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
					E('td', {}, isNum(p.speed_mbps) ? fmtInt(p.speed_mbps) : _('unavailable')),
					E('td', {}, typeof p.rate_adaptation === 'boolean' ? (p.rate_adaptation ? _('enabled') : _('disabled')) : _('unavailable')),
					E('td', {}, isNum(p.global_reset_count) ? fmtInt(p.global_reset_count) : _('unavailable'))
				]));
			}

			fill(pcsBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function renderDials(netcfg, ifstatus) {
			if (!netcfg || !netcfg.ok) {
				fill(dialsBox, [E('div', { 'class': 'ai-hint ai-bad' }, _('Network configuration is unavailable') + ': ' + boxErrorText(netcfg))]);
				return;
			}

			var cfg = netcfg.data;
			var statusByName = {};
			var statusList = (ifstatus && ifstatus.ok) ? ifstatus.data : [];

			for (var i = 0; i < statusList.length; i++)
				if (statusList[i].name)
					statusByName[statusList[i].name] = statusList[i];

			var dials = [];
			for (var j = 0; j < cfg.interfaces.length; j++) {
				var iface = cfg.interfaces[j];
				if (iface.proto === 'pppoe' || iface.proto === 'dhcp' || iface.proto === 'dhcpv6')
					dials.push(iface);
			}

			if (dials.length === 0) {
				fill(dialsBox, [E('div', { 'class': 'ai-hint' }, _('No dial interface is configured yet.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Interface')),
				E('th', {}, _('Protocol')),
				E('th', {}, _('Device')),
				E('th', {}, _('Status')),
				E('th', {}, _('Uptime')),
				E('th', {}, _('IPv4 address')),
				E('th', {}, _('Action'))
			]));

			var tbody = E('tbody', {});
			for (var k = 0; k < dials.length; k++) {
				(function(d) {
					var st = statusByName[d.name];
					var upNode;

					if (!ifstatus || !ifstatus.ok)
						upNode = E('span', { 'class': 'ai-unavailable' }, _('unavailable'));
					else if (!st)
						upNode = badge(_('down'), 'ai-bad');
					else
						upNode = badge(st.up === true ? _('up') : _('down'), st.up === true ? 'ai-ok' : 'ai-bad');

					var delBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-remove' }, _('Delete'));
					delBtn.addEventListener('click', function() {
						if (!confirm(_('Delete interface %s and reload the network?').format(d.name)))
							return;
						delBtn.disabled = true;
						setMsg(dialMsg, _('Applying…'), 'ai-muted');
						callSafe(function() { return callDeleteDial(d.name); }).then(function(res) {
							delBtn.disabled = false;
							if (res && res.ok) {
								if (res.warning)
									setMsg(dialMsg, _('Interface deleted, but the network reload reported a warning') + ': ' + res.warning, 'ai-warn');
								else
									setMsg(dialMsg, _('Interface deleted'), 'ai-ok');
								refresh();
							}
							else {
								setMsg(dialMsg, _('Deleting the interface failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
							}
						});
					});

					tbody.appendChild(E('tr', {}, [
						E('td', {}, d.name),
						E('td', {}, d.proto),
						E('td', {}, d.device != null ? d.device : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
						E('td', {}, upNode),
						E('td', {}, st && isNum(st.uptime) ? fmtInt(st.uptime) + ' s' : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
						E('td', {}, st && st.ipv4 != null ? st.ipv4 : E('span', { 'class': 'ai-unavailable' }, _('unavailable'))),
						E('td', {}, delBtn)
					]));
				})(dials[k]);
			}

			fill(dialsBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function renderBridges(netcfg) {
			if (!netcfg || !netcfg.ok) {
				fill(bridgesBox, [E('div', { 'class': 'ai-hint ai-bad' }, _('Network configuration is unavailable') + ': ' + boxErrorText(netcfg))]);
				return;
			}

			var bridges = netcfg.data.bridges || [];
			if (bridges.length === 0) {
				fill(bridgesBox, [E('div', { 'class': 'ai-hint' }, _('No bridge is configured in /etc/config/network.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Bridge')),
				E('th', {}, _('Type')),
				E('th', {}, _('Ports'))
			]));

			var tbody = E('tbody', {});
			for (var i = 0; i < bridges.length; i++) {
				(function(b) {
					var portsCell = E('td', {});
					if (!b.ports || b.ports.length === 0) {
						portsCell.appendChild(E('span', { 'class': 'ai-unavailable' }, _('none')));
					}
					else {
						for (var j = 0; j < b.ports.length; j++) {
							(function(port) {
								var btn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-remove' }, _('×'));
								btn.setAttribute('title', _('Detach port'));
								btn.addEventListener('click', function() {
									if (!confirm(_('Detach %s from bridge %s?').format(port, b.name)))
										return;
									btn.disabled = true;
									setMsg(bridgeMsg, _('Applying…'), 'ai-muted');
									callSafe(function() { return callDetachBridge(b.name, port); }).then(function(res) {
										btn.disabled = false;
										if (res && res.ok) {
											if (res.warning)
												setMsg(bridgeMsg, _('Port detached, but the network reload reported a warning') + ': ' + res.warning, 'ai-warn');
											else
												setMsg(bridgeMsg, _('Port detached'), 'ai-ok');
											refresh();
										}
										else {
											setMsg(bridgeMsg, _('Detaching the port failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
										}
									});
								});
								portsCell.appendChild(E('span', { 'class': 'ai-port-chip' }, [E('span', {}, port), btn]));
							})(b.ports[j]);
						}
					}

					tbody.appendChild(E('tr', {}, [
						E('td', {}, b.name),
						E('td', {}, b.kind === 'device' ? _('bridge device') : _('bridge interface')),
						portsCell
					]));
				})(bridges[i]);
			}

			fill(bridgesBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function renderBindings(box) {
			if (!box || !box.ok) {
				fill(bindingsBox, [E('div', { 'class': 'ai-hint ai-bad' }, _('The source-MAC binding table is unavailable') + ': ' + boxErrorText(box))]);
				return;
			}

			var list = box.data || [];
			if (list.length === 0) {
				fill(bindingsBox, [E('div', { 'class': 'ai-hint' }, _('No source-MAC binding rule is configured.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Source MAC')),
				E('th', {}, _('WAN interface')),
				E('th', {}, _('Enabled')),
				E('th', {}, _('Action'))
			]));

			var tbody = E('tbody', {});
			for (var i = 0; i < list.length; i++) {
				(function(b) {
					var delBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-remove' }, _('Delete'));
					delBtn.addEventListener('click', function() {
						if (!confirm(_('Delete the binding for %s?').format(b.mac)))
							return;
						delBtn.disabled = true;
						setMsg(bindMsg, _('Applying…'), 'ai-muted');
						callSafe(function() { return callDelBinding(b.mac); }).then(function(res) {
							delBtn.disabled = false;
							if (res && res.ok) {
								setMsg(bindMsg, _('Binding deleted'), 'ai-ok');
								refresh();
							}
							else {
								setMsg(bindMsg, _('Deleting the binding failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
							}
						});
					});

					tbody.appendChild(E('tr', {}, [
						E('td', {}, b.mac != null ? b.mac : _('unavailable')),
						E('td', {}, b.wan != null ? b.wan : _('unavailable')),
						E('td', {}, badge(b.enabled === '1' ? _('enabled') : _('disabled'), b.enabled === '1' ? 'ai-ok' : 'ai-muted')),
						E('td', {}, delBtn)
					]));
				})(list[i]);
			}

			fill(bindingsBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function applyOverview(res) {
			if (!res) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('The Airoha control backend did not answer.'))]);
				renderOptical({ cli: null });
				return;
			}

			if (!res.cli) {
				fill(alerts, [E('div', { 'class': 'ai-alert' },
					_('The SoC control CLI (airoha-soc-ctl) is not installed. Optical and PCS telemetry is unavailable; netifd configuration and the source-MAC binding table remain available.'))]);
			}
			else {
				fill(alerts, []);
			}

			renderOptical(res);
			renderDials(res.netcfg, res.ifstatus);
			renderBridges(res.netcfg);
			renderBindings(res.bindings);

			if (res.netcfg && res.netcfg.ok) {
				var cfg = res.netcfg.data;

				var parentNames = [], parentLabels = [], wanNames = [];
				for (var i = 0; i < cfg.parents.length; i++) {
					parentNames.push(cfg.parents[i].name);
					parentLabels.push(cfg.parents[i].name + ' — ' + parentSourceLabel(cfg.parents[i].source));
				}
				for (var j = 0; j < cfg.interfaces.length; j++)
					wanNames.push(cfg.interfaces[j].name);

				syncOptions(parentSelect, parentNames, parentLabels, _('No parent device available'));
				syncOptions(attachParentSelect, parentNames, parentLabels, _('No parent device available'));

				var brNames = [], brLabels = [];
				for (var k = 0; k < cfg.bridges.length; k++) {
					brNames.push(cfg.bridges[k].name);
					brLabels.push(cfg.bridges[k].name + ' (' + (cfg.bridges[k].kind === 'device' ? _('bridge device') : _('bridge interface')) + ')');
				}
				syncOptions(bridgeSelect, brNames, brLabels, _('No bridge configured'));
				syncOptions(bindWan, wanNames, wanNames, _('No interface configured'));
			}

			var tr = res.tracking || {};
			var tc = tr.config || {};
			if (!trackLoaded && tc.track_interval != null) {
				trackEnable.value = tc.enabled ? '1' : '0';
				trackTcn.value = tc.tcn_enabled ? '1' : '0';
				trackInterval.value = String(tc.track_interval || 5);
				trackProbeIp.value = tc.probe_ip || '223.5.5.5';
				trackLoaded = true;
			}
			var tItems = [
				E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Trackd status') + ':'),
					badge(tc.enabled ? _('Enabled') : _('Disabled'), tc.enabled ? 'ai-ok' : 'ai-muted')
				])
			];
			if (tr.runtime && tr.runtime.services) {
				var svcs = tr.runtime.services;
				Object.keys(svcs).sort().forEach(function(id) {
					var s = svcs[id];
					var lbl = id + ': ' + (s.ok ? _('online') : _('offline'));
					if (s.rtt_ms != null) lbl += ' (' + Number(s.rtt_ms).toFixed(1) + ' ms)';
					tItems.push(E('span', { 'class': 'ai-summary-item' }, [
						badge(lbl, s.ok ? 'ai-ok' : 'ai-bad')
					]));
				});
			}
			fill(trackSummary, tItems);
		}

		function refresh() {
			return callSafe(callOverview).then(function(res) {
				applyOverview(res);
			});
		}

		addDialBtn.addEventListener('click', function() {
			var name = inName.value.trim();
			var vlanText = inVlan.value.trim();
			var vlan = parseInt(vlanText, 10);
			var proto = inProto.value;
			var parent = parentSelect.value;
			var username = inUser.value.trim();
			var password = inPass.value;

			if (!/^[A-Za-z0-9_]{1,15}$/.test(name)) {
				setMsg(dialMsg, _('Interface name must be 1 to 15 letters, digits or underscores.'), 'ai-bad');
				return;
			}
			if (!/^[0-9]+$/.test(vlanText) || vlan < 0 || vlan > 4094) {
				setMsg(dialMsg, _('VLAN must be an integer between 0 and 4094.'), 'ai-bad');
				return;
			}
			if (!parent) {
				setMsg(dialMsg, _('Select a parent device first.'), 'ai-bad');
				return;
			}
			if (proto === 'pppoe' && (username.length < 1 || username.length > 64)) {
				setMsg(dialMsg, _('PPPoE requires a username of 1 to 64 characters.'), 'ai-bad');
				return;
			}

			setMsg(dialMsg, _('Applying…'), 'ai-muted');
			addDialBtn.disabled = true;
			callSafe(function() { return callAddDial(name, parent, vlan, proto, username, password); }).then(function(res) {
				addDialBtn.disabled = false;
				if (res && res.ok) {
					inPass.value = '';
					if (res.warning)
						setMsg(dialMsg, _('Dial added, but the network reload reported a warning') + ': ' + res.warning, 'ai-warn');
					else
						setMsg(dialMsg, _('Dial added on %s').format(res.device || parent), 'ai-ok');
					refresh();
				}
				else {
					setMsg(dialMsg, _('Adding the dial failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		attachBtn.addEventListener('click', function() {
			var bridge = bridgeSelect.value;
			var parent = attachParentSelect.value;
			var vlanText = attachVlan.value.trim();
			var vlan = parseInt(vlanText, 10);

			if (!bridge) {
				setMsg(bridgeMsg, _('Select a bridge first.'), 'ai-bad');
				return;
			}
			if (!parent) {
				setMsg(bridgeMsg, _('Select a parent device first.'), 'ai-bad');
				return;
			}
			if (!/^[0-9]+$/.test(vlanText) || vlan < 0 || vlan > 4094) {
				setMsg(bridgeMsg, _('VLAN must be an integer between 0 and 4094.'), 'ai-bad');
				return;
			}
			if (!confirm(_('Attach the selected device to bridge %s?').format(bridge)))
				return;

			setMsg(bridgeMsg, _('Applying…'), 'ai-muted');
			attachBtn.disabled = true;
			callSafe(function() { return callAttachBridge(bridge, parent, vlan); }).then(function(res) {
				attachBtn.disabled = false;
				if (res && res.ok) {
					if (res.warning)
						setMsg(bridgeMsg, _('Port attached, but the network reload reported a warning') + ': ' + res.warning, 'ai-warn');
					else
						setMsg(bridgeMsg, _('Port %s attached to bridge %s').format(res.port || parent, bridge), 'ai-ok');
					refresh();
				}
				else {
					setMsg(bridgeMsg, _('Attaching the port failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		bindBtn.addEventListener('click', function() {
			var mac = bindMac.value.trim();
			var wan = bindWan.value;

			if (!/^([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}$/.test(mac)) {
				setMsg(bindMsg, _('Enter a MAC address in the form aa:bb:cc:dd:ee:ff.'), 'ai-bad');
				return;
			}
			if (!wan) {
				setMsg(bindMsg, _('Select a WAN interface first.'), 'ai-bad');
				return;
			}

			setMsg(bindMsg, _('Applying…'), 'ai-muted');
			bindBtn.disabled = true;
			callSafe(function() { return callAddBinding(mac, wan); }).then(function(res) {
				bindBtn.disabled = false;
				if (res && res.ok) {
					setMsg(bindMsg, res.updated ? _('Binding updated') : _('Binding added'), 'ai-ok');
					bindMac.value = '';
					refresh();
				}
				else {
					setMsg(bindMsg, _('Saving the binding failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		trackSaveBtn.addEventListener('click', function() {
			var en = parseInt(trackEnable.value, 10);
			var iv = parseInt(trackInterval.value.trim(), 10);
			var tcn = parseInt(trackTcn.value, 10);
			var ip = trackProbeIp.value.trim() || '223.5.5.5';
			setMsg(trackMsg, _('Applying…'), 'ai-muted');
			trackSaveBtn.disabled = true;
			callSafe(function() { return callSetTracking(en, isNaN(iv) ? 5 : iv, tcn, ip); }).then(function(res) {
				trackSaveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(trackMsg, _('Tracking policy updated'), 'ai-ok');
					trackLoaded = false;
					refresh();
				}
				else {
					setMsg(trackMsg, _('Updating tracking failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		var content = E('div', { 'class': 'ai-mw' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Optical and 10G copper links')),
				E('div', { 'class': 'ai-card' }, [
					opticalSummary,
					pcsBox
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Multi-dial interfaces')),
				E('div', { 'class': 'ai-card' }, [
					dialsBox,
					E('div', { 'class': 'ai-hint' }, _('Dial interfaces are standard netifd interfaces on the optical or 10G copper parent device. A VLAN above 0 creates an 802.1Q device and dials on it.'))
				]),
				E('div', { 'class': 'ai-card', 'style': 'margin-top: 10px' }, [
					E('div', { 'class': 'ai-form-title' }, _('Add a dial')),
					E('div', { 'class': 'ai-form-grid' }, [
						field(_('Interface name'), inName),
						field(_('Parent device'), parentSelect),
						field(_('VLAN (0 for untagged)'), inVlan),
						field(_('Protocol'), inProto),
						field(_('PPPoE username'), inUser),
						field(_('PPPoE password'), inPass),
						E('div', { 'class': 'ai-field' }, [
							E('label', {}, ' '),
							addDialBtn
						])
					]),
					E('div', { 'class': 'ai-row' }, [dialMsg])
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Bridge and hybrid control')),
				E('div', { 'class': 'ai-card' }, [
					bridgesBox,
					E('div', { 'class': 'ai-hint' }, _('Attach an optical or 10G VLAN device to a bridge for pure L2 bridging, or dial it directly for routed service; combining both on different VLANs gives hybrid operation.'))
				]),
				E('div', { 'class': 'ai-card', 'style': 'margin-top: 10px' }, [
					E('div', { 'class': 'ai-form-title' }, _('Attach a VLAN to a bridge')),
					E('div', { 'class': 'ai-form-grid' }, [
						field(_('Bridge'), bridgeSelect),
						field(_('Parent device'), attachParentSelect),
						field(_('VLAN (0 for untagged)'), attachVlan),
						E('div', { 'class': 'ai-field' }, [
							E('label', {}, ' '),
							attachBtn
						])
					]),
					E('div', { 'class': 'ai-row' }, [bridgeMsg])
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Link health tracking and 1D-TCN congestion engine')),
				E('div', { 'class': 'ai-card' }, [
					trackSummary,
					E('div', { 'class': 'ai-form-grid', 'style': 'margin-top: 8px' }, [
						field(_('Health tracking'), trackEnable),
						field(_('Interval (s)'), trackInterval),
						field(_('Congestion predictor'), trackTcn),
						field(_('Probe IPv4 target'), trackProbeIp),
						E('div', { 'class': 'ai-field' }, [
							E('label', {}, ' '),
							trackSaveBtn
						])
					]),
					E('div', { 'class': 'ai-row' }, [trackMsg]),
					E('div', { 'class': 'ai-hint' }, _('Monitors active WAN links via airoha-mwan-tcn probe-tcp and applies source-MAC policy steering in table inet airoha_mwan using ctmark 0x00ff0000 (isolated from kmod-airoha-dpi 0xff000000).'))
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Source-MAC binding')),
				E('div', { 'class': 'ai-card' }, [
					bindingsBox,
					E('div', { 'class': 'ai-form-grid', 'style': 'margin-top: 8px' }, [
						field(_('Source MAC'), bindMac),
						field(_('WAN interface'), bindWan),
						E('div', { 'class': 'ai-field' }, [
							E('label', {}, ' '),
							bindBtn
						])
					]),
					E('div', { 'class': 'ai-row' }, [bindMsg]),
					E('div', { 'class': 'ai-hint' }, _('Binding rules are persisted in /etc/config/airoha_multiwan and enforced live via inet airoha_mwan + per-WAN route tables when health tracking is enabled.'))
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
