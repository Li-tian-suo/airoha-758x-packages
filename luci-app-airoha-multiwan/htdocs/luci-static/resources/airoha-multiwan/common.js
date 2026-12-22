// SPDX-License-Identifier: GPL-2.0-or-later
'use strict';
'require baseclass';
'require rpc';
'require ui';

var callStatus = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'status'
});

var callPreview = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'preview'
});

var callTelemetry = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'telemetry'
});

var callListSticky = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'list_sticky',
	params: [ 'pool_id', 'limit' ]
});

var callFlushSticky = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'flush_sticky',
	params: [ 'pool_id' ],
	reject: true
});

var callResetCounters = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'reset_counters',
	reject: true
});

var callSimulateRoute = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'simulate_route',
	params: [ 'family', 'in_port', 'src_ip', 'src_mac', 'dst_ip', 'proto', 'dst_port', 'is_p2p' ],
	reject: true
});

var callReorderRules = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'reorder_rules',
	params: [ 'order' ],
	reject: true
});

var callSaveGlobal = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'save_global',
	params: [ 'global' ],
	reject: true
});

var callSaveService = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'save_service',
	params: [ 'service' ],
	reject: true
});

var callAdoptExistingWan = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'adopt_existing_wan',
	params: [ 'iface', 'mode', 'service_id', 'name', 'weight', 'priority', 'down_mbps', 'up_mbps' ],
	reject: true
});

var callSaveExistingWan = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'save_existing_wan',
	params: [ 'iface', 'proto', 'device', 'username', 'password', 'ipaddr', 'netmask', 'gateway', 'mtu', 'ipv6' ],
	reject: true
});

var callDeleteService = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'delete_service',
	params: [ 'id' ],
	reject: true
});

var callSavePortBinds = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'save_port_binds',
	params: [ 'port_binds' ],
	reject: true
});

var callSavePool = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'save_pool',
	params: [ 'pool' ],
	reject: true
});

var callDeletePool = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'delete_pool',
	params: [ 'id' ],
	reject: true
});

var callSaveRule = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'save_rule',
	params: [ 'rule' ],
	reject: true
});

var callDeleteRule = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'delete_rule',
	params: [ 'id' ],
	reject: true
});

var callSaveIpset = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'save_ipset',
	params: [ 'ipset' ],
	reject: true
});

var callDeleteIpset = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'delete_ipset',
	params: [ 'id' ],
	reject: true
});

var callApply = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'apply',
	params: [ 'reload_network' ],
	reject: true
});

var callRollback = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'rollback',
	reject: true
});

var callFlushWan = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'flush_wan',
	params: [ 'service_id' ],
	reject: true
});

var callProbeNow = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'probe_now',
	reject: true
});

var callListAppCatalog = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'list_app_catalog'
});

var callIspStatus = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'isp_status'
});

var callUpdateIspDb = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'update_isp_db',
	params: [ 'isp' ],
	reject: true
});

var callResetIspDb = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'reset_isp_db',
	params: [ 'isp' ],
	reject: true
});

var callSaveIspCustom = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'save_isp_custom',
	params: [ 'isp', 'text' ],
	reject: true
});

var callLearnStatus = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'learn_status'
});

var callPinDiscovery = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'pin_discovery',
	params: [ 'domain', 'dst_ip', 'target', 'name', 'split_dns' ],
	reject: true
});

var callIgnoreLearned = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'ignore_learned',
	params: [ 'entry' ],
	reject: true
});

var callUnignoreLearned = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'unignore_learned',
	params: [ 'entry' ],
	reject: true
});

var callClearLearned = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'clear_learned',
	reject: true
});

var callResetTcn = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'reset_tcn',
	reject: true
});

var callAutopilotStatus = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'autopilot_status'
});

var callAutopilotProbeNow = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'autopilot_probe_now',
	params: [ 'key' ],
	reject: true
});

var callPromoteAutopilot = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'promote_autopilot',
	params: [ 'key' ],
	reject: true
});

var callResetAutopilot = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'reset_autopilot',
	reject: true
});

var callApplyScenePreset = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'apply_scene_preset',
	params: [ 'preset', 'primary_wan', 'weights', 'isp_map', 'overflow_pct', 'p2p_accel', 'recover_failback', 'auto_apply' ],
	reject: true
});

var callExportConfig = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'export_config',
	params: [ 'scope', 'format' ],
	reject: true
});

var callImportConfig = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'import_config',
	params: [ 'content', 'mode', 'auto_apply' ],
	reject: true
});

var callProInspect = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'pro_inspect'
});

function isRouteMode(mode) {
	return mode === 'pppoe' || mode === 'dhcp' || mode === 'static' || mode === 'existing';
}

function ensureMenuFresh() {
	if (!ui || !ui.menu || typeof ui.menu.load !== 'function')
		return;
	ui.menu.load().then(function(tree) {
		var adm = tree && tree.children && tree.children.admin;
		var net = adm && adm.children && adm.children.network;
		var mwNode = net && net.children && net.children.airoha_multiwan;
		var onu = adm && adm.children && adm.children.onu;
		var oldOnu = onu && onu.children && onu.children.multiwan;
		var stale = !mwNode || !mwNode.children || !mwNode.children.cockpit ||
			(oldOnu && Object.prototype.hasOwnProperty.call(oldOnu, 'title'));
		if (!stale)
			return;
		var guardKey = 'airoha_mwan_menu_sync_v240r3';
		try {
			if (window.sessionStorage && window.sessionStorage.getItem(guardKey))
				return;
			if (window.sessionStorage)
				window.sessionStorage.setItem(guardKey, '1');
		} catch (e) {}
		if (typeof ui.menu.flushCache === 'function')
			ui.menu.flushCache();
		ui.menu.menu = null;
		window.location.reload();
	}).catch(function() {});
}

var MW_CSS_VER = '20261222b';

function ensureCss() {
	ensureMenuFresh();
	var href = L.resource('airoha-multiwan/common.css') + '?v=' + MW_CSS_VER;
	var existing = document.getElementById('airoha-multiwan-css');
	if (existing) {
		if (existing.getAttribute('href') !== href)
			existing.setAttribute('href', href);
		return;
	}
	var link = document.createElement('link');
	link.id = 'airoha-multiwan-css';
	link.rel = 'stylesheet';
	link.href = href;
	document.head.appendChild(link);
}

function ispLabel(id) {
	switch (id) {
	case 'ct': return _('China Telecom (CT)');
	case 'cu': return _('China Unicom (CU)');
	case 'cm': return _('China Mobile (CMCC)');
	case 'cernet': return _('CERNET');
	case 'cn': return _('Mainland China (CN)');
	default: return id || '-';
	}
}

function fmtBps(n) {
	var v = Math.max(0, Number(n) || 0);
	if (v >= 1e9)
		return (v / 1e9).toFixed(2) + ' Gbps';
	if (v >= 1e6)
		return (v / 1e6).toFixed(2) + ' Mbps';
	if (v >= 1e3)
		return (v / 1e3).toFixed(1) + ' Kbps';
	return Math.round(v) + ' bps';
}

function fmtCount(n) {
	var v = Math.max(0, Number(n) || 0);
	if (v >= 1e6)
		return (v / 1e6).toFixed(2) + 'M';
	if (v >= 1e3)
		return (v / 1e3).toFixed(1) + 'K';
	return String(Math.round(v));
}

function policyLabel(pol) {
	switch (pol) {
	case 'src_dst_sticky':
		return _('Smart Session Persistence (Src+Dst IP)');
	case 'src_sticky':
		return _('Smart Session Persistence (Src IP)');
	case 'pcc_src_dst':
		return _('PCC Stateless Hash (Src+Dst IP)');
	case 'per_conn':
	case 'balanced':
		return _('Per-Connection Weighted (P2P Aggregation)');
	case 'overflow':
		return _('Bandwidth Overflow (Primary-First)');
	case 'lowest_latency':
		return _('Lowest Latency First');
	case 'failover':
	default:
		return _('Failover (Priority Active-Standby)');
	}
}

function policyBadge(pol) {
	switch (pol) {
	case 'src_dst_sticky':
	case 'src_sticky':
		return badge(policyLabel(pol), 'good');
	case 'pcc_src_dst':
	case 'per_conn':
	case 'balanced':
		return badge(policyLabel(pol), 'info');
	case 'overflow':
		return badge(policyLabel(pol), 'warn');
	default:
		return badge(policyLabel(pol), 'accent');
	}
}

function fmtBytes(n) {
	var v = Number(n) || 0;
	if (v < 1024)
		return v + ' B';
	if (v < 1048576)
		return (v / 1024).toFixed(1) + ' KiB';
	if (v < 1073741824)
		return (v / 1048576).toFixed(2) + ' MiB';
	return (v / 1073741824).toFixed(2) + ' GiB';
}

function fmtDuration(sec) {
	var s = Math.max(0, Math.floor(Number(sec) || 0));
	var d = Math.floor(s / 86400);
	var h = Math.floor((s % 86400) / 3600);
	var m = Math.floor((s % 3600) / 60);
	var r = s % 60;
	if (d > 0)
		return d + 'd ' + h + 'h';
	if (h > 0)
		return h + 'h ' + m + 'm';
	if (m > 0)
		return m + 'm ' + r + 's';
	return r + 's';
}

function fmtTimestamp(ts) {
	var t = Number(ts) || 0;
	if (!t)
		return '-';
	var d = new Date(t * 1000);
	var pad = function(n) { return n < 10 ? ('0' + n) : String(n); };
	return pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds());
}

function badge(text, tone) {
	return E('span', { 'class': 'mw-badge' + (tone ? (' is-' + tone) : '') }, text);
}

function accelBadge(accel) {
	switch (accel) {
	case 'hw_nat':
		return badge(_('HW NAT Offload'), 'good');
	case 'hw_bridge':
		return badge(_('HW Bridge Learning'), 'good');
	case 'sw_bridge':
		return badge(_('SW Bridge Fallback'), 'warn');
	case 'iptv_v2':
		return badge(_('IPTV v2 Managed'), 'info');
	case 'sw_offload':
		return badge(_('SW Offload Fallback'), 'warn');
	default:
		return badge(_('Inactive'), '');
	}
}

function healthBadge(health) {
	switch (health) {
	case 'online':
		return badge(_('Online'), 'good');
	case 'standby':
		return badge(_('Standby'), 'info');
	case 'degraded':
		return badge(_('Degraded'), 'warn');
	case 'offline':
		return badge(_('Offline'), 'danger');
	default:
		return badge(_('Unknown'), '');
	}
}

function showPreviewModal() {
	ui.showModal(_('Topology & Ruleset Preview'), [
		E('p', { 'class': 'spinning' }, _('Compiling topology and nftables preview...'))
	]);
	return callPreview().then(function(res) {
		var body = [];
		if (res.errors && res.errors.length) {
			res.errors.forEach(function(err) {
				body.push(E('div', { 'class': 'mw-alert is-danger' }, err.message));
			});
		}
		if (res.warnings && res.warnings.length) {
			res.warnings.forEach(function(w) {
				body.push(E('div', { 'class': 'mw-alert is-warn' }, w.message));
			});
		}
		if (res.plan) {
			body.push(E('h4', {}, _('Planned netifd Devices & Interfaces')));
			body.push(E('pre', { 'class': 'mw-code' }, JSON.stringify({
				lan_ports: res.plan.lan_ports,
				isolated_ports: res.plan.isolated_ports,
				devices: res.plan.devices,
				interfaces: res.plan.interfaces,
				ip_rules: res.ip_rules
			}, null, 2)));
		}
		if (res.dnsmasq_preview) {
			body.push(E('h4', { 'style': 'margin-top:12px' }, _('Generated dnsmasq nftset & Per-WAN Split DNS (90-airoha-multiwan.conf)')));
			body.push(E('pre', { 'class': 'mw-code' }, res.dnsmasq_preview));
		}
		if (res.nft_preview) {
			body.push(E('h4', { 'style': 'margin-top:12px' }, _('Generated nftables (table inet airoha_mwan)')));
			body.push(E('pre', { 'class': 'mw-code' }, res.nft_preview));
		}
		body.push(E('div', { 'class': 'right', 'style': 'margin-top:14px' }, [
			E('button', {
				'class': 'btn cbi-button',
				'click': ui.hideModal
			}, _('Close'))
		]));
		ui.showModal(_('Topology & Ruleset Preview'), body);
	}, function(err) {
		ui.showModal(_('Topology & Ruleset Preview'), [
			E('div', { 'class': 'mw-alert is-danger' }, String(err && err.message ? err.message : err)),
			E('div', { 'class': 'right' }, [
				E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Close'))
			])
		]);
	});
}

function getUiMode(st) {
	var cfgMode = st && st.config && st.config.global && st.config.global.ui_mode;
	if (cfgMode === 'pro' || cfgMode === 'scene') {
		try { window.localStorage.setItem('airoha_mwan_ui_mode', cfgMode); } catch (e) {}
		return cfgMode;
	}
	try {
		var saved = window.localStorage.getItem('airoha_mwan_ui_mode');
		if (saved === 'pro' || saved === 'scene')
			return saved;
	} catch (e) {}
	return 'scene';
}

function buildModeToggle(curMode, onChange) {
	function pick(next) {
		if (next === curMode)
			return;
		try { window.localStorage.setItem('airoha_mwan_ui_mode', next); } catch (e) {}
		callSaveGlobal({ ui_mode: next }).then(function() {
			if (onChange)
				onChange(next);
		}, function() {
			if (onChange)
				onChange(next);
		});
	}
	return E('div', { 'class': 'mw-mode-switch', 'role': 'group', 'aria-label': _('Interface Mode') }, [
		E('button', {
			'type': 'button',
			'class': 'mw-mode-btn' + (curMode === 'scene' ? ' is-active' : ''),
			'click': function() { pick('scene'); }
		}, _('Scene Mode')),
		E('button', {
			'type': 'button',
			'class': 'mw-mode-btn' + (curMode === 'pro' ? ' is-active' : ''),
			'click': function() { pick('pro'); }
		}, _('Pro Mode'))
	]);
}

function scenePresetLabel(id) {
	switch (id) {
	case 'smart_agg': return _('Smart Balanced + Aggregation');
	case 'isp_direct': return _('ISP-Aware Direct Routing');
	case 'gaming_lowlat': return _('Gaming & Low-Latency First');
	case 'active_standby': return _('Active-Standby Failover');
	case 'overflow_auto': return _('Primary Bandwidth Overflow');
	default: return _('Custom Pro Topology');
	}
}

function downloadTextFile(filename, text) {
	var blob = new Blob([ text || '' ], { type: 'text/plain;charset=utf-8' });
	var url = URL.createObjectURL(blob);
	var a = document.createElement('a');
	a.href = url;
	a.download = filename || 'airoha-multiwan-export.json';
	document.body.appendChild(a);
	a.click();
	setTimeout(function() {
		document.body.removeChild(a);
		URL.revokeObjectURL(url);
	}, 150);
}

function openExportModal(defaultScope, defaultFmt) {
	var fScope = E('select', {}, [
		E('option', { 'value': 'autopilot', 'selected': (defaultScope !== 'full') ? 'selected' : null }, _('Auto-Pilot Trial Rules (Editable Fine-Tune)')),
		E('option', { 'value': 'full', 'selected': (defaultScope === 'full') ? 'selected' : null }, _('Full Multi-WAN Policy (Pools, Rules, IP-Sets & Auto-Pilot)'))
	]);
	var fFmt = E('select', {}, [
		E('option', { 'value': 'json', 'selected': (defaultFmt !== 'uci') ? 'selected' : null }, _('JSON (Editable & Re-Importable)')),
		E('option', { 'value': 'uci', 'selected': (defaultFmt === 'uci') ? 'selected' : null }, _('OpenWrt UCI Config Snippet'))
	]);
	var fOut = E('textarea', { 'class': 'mw-code', 'style': 'width:100%;min-height:280px;max-height:420px;resize:vertical' });
	var metaBar = E('div', { 'class': 'mw-kpi-sub', 'style': 'margin:4px 0 8px' }, _('Loading export...'));
	var lastFile = 'airoha-multiwan-export.json';

	function refresh() {
		metaBar.textContent = _('Generating export...');
		callExportConfig(fScope.value, fFmt.value).then(function(res) {
			if (!res || !res.ok) {
				metaBar.textContent = (res && res.error) || _('Export failed');
				return;
			}
			lastFile = res.filename || lastFile;
			fOut.value = res.content || '';
			metaBar.textContent = _('Ready:') + ' ' + lastFile + ' · ' + (res.count || 0) + ' ' + _('items');
		}, function(err) {
			metaBar.textContent = String(err && err.message ? err.message : err);
		});
	}
	fScope.addEventListener('change', refresh);
	fFmt.addEventListener('change', refresh);

	ui.showModal(_('Export Configuration & Auto-Pilot Rules'), [
		E('div', { 'class': 'rtlmw' }, [
			E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:10px' },
				_('Even when Auto-Pilot is turned off, all persisted trial classifications remain exportable here. Edit targets, domains, or failover behavior freely and re-import as explicit rules.')),
			E('div', { 'class': 'mw-form-grid', 'style': 'margin-bottom:8px' }, [
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Export Scope')), fScope ]),
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Format')), fFmt ])
			]),
			metaBar,
			fOut,
			E('div', { 'class': 'right', 'style': 'margin-top:12px;display:flex;gap:8px;justify-content:flex-end;flex-wrap:wrap' }, [
				E('button', {
					'class': 'btn cbi-button',
					'click': function() {
						fOut.select();
						try {
							if (navigator.clipboard && navigator.clipboard.writeText)
								navigator.clipboard.writeText(fOut.value);
							else
								document.execCommand('copy');
							ui.addNotification(null, E('p', _('Copied to clipboard.')), 'info');
						} catch (e) {}
					}
				}, _('Copy')),
				E('button', {
					'class': 'btn cbi-button cbi-button-positive',
					'click': function() { downloadTextFile(lastFile, fOut.value); }
				}, _('Download File')),
				E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Close'))
			])
		])
	]);
	refresh();
}

function openImportModal(onDone) {
	var fMode = E('select', {}, [
		E('option', { 'value': 'merge_rules', 'selected': 'selected' }, _('Merge Rules Only (Fine-Tuned Auto-Pilot / Custom Rules)')),
		E('option', { 'value': 'replace_policy' }, _('Replace All Pools, Rules & IP-Sets (Full Policy Restore)'))
	]);
	var fAutoApply = E('input', { 'type': 'checkbox', 'checked': 'checked' });
	var fFile = E('input', { 'type': 'file', 'accept': '.json,application/json,text/plain' });
	var fText = E('textarea', {
		'class': 'mw-code',
		'style': 'width:100%;min-height:240px;resize:vertical',
		'placeholder': '{"schema":"airoha-multiwan-export/v2.3","rules":[...]}'
	});
	fFile.addEventListener('change', function() {
		if (!fFile.files || !fFile.files[0])
			return;
		var reader = new FileReader();
		reader.onload = function(ev) {
			fText.value = String((ev && ev.target && ev.target.result) || '');
		};
		reader.readAsText(fFile.files[0]);
	});

	ui.showModal(_('Import Fine-Tuned JSON Configuration'), [
		E('div', { 'class': 'rtlmw' }, [
			E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:10px' },
				_('Paste an exported JSON configuration (or pick a .json file) after fine-tuning targets, domains, or pools. Every rule is strictly validated before touching UCI.')),
			E('div', { 'class': 'mw-form-grid', 'style': 'margin-bottom:8px' }, [
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Import Mode')), fMode ]),
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Load Local JSON File')), fFile ])
			]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('JSON Content')), fText ]),
			E('label', { 'class': 'mw-check', 'style': 'margin-top:8px' }, [ fAutoApply, _('Apply immediately after import (when orchestrator is enabled)') ]),
			E('div', { 'class': 'right', 'style': 'margin-top:14px;display:flex;gap:8px;justify-content:flex-end' }, [
				E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
				E('button', {
					'class': 'btn cbi-button cbi-button-positive',
					'click': function() {
						callImportConfig(fText.value, fMode.value, !!fAutoApply.checked).then(function(res) {
							if (!res || !res.ok) {
								var errs = (res && res.errors) ? res.errors.join('; ') : _('Import failed');
								ui.addNotification(null, E('p', errs), 'error');
								return;
							}
							ui.hideModal();
							ui.addNotification(null, E('p',
								_('Imported') + ' ' + (res.imported_rules || 0) + ' ' + _('rules') +
								(res.imported_pools ? (', ' + res.imported_pools + ' ' + _('pools')) : '') +
								(res.imported_ipsets ? (', ' + res.imported_ipsets + ' ' + _('IP-sets')) : '') + '.'), 'info');
							if (onDone)
								onDone();
						}, function(err) {
							ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
						});
					}
				}, _('Validate & Import'))
			])
		])
	]);
}

function buildToggleSwitch(checked, onChange, ariaLabel) {
	var inp = E('input', {
		'type': 'checkbox',
		'checked': checked ? 'checked' : null,
		'aria-label': ariaLabel || ''
	});
	if (onChange) {
		inp.addEventListener('change', function() {
			onChange(!!inp.checked, inp);
		});
	}
	return E('label', { 'class': 'mw-switch' }, [
		inp,
		E('span', { 'class': 'mw-switch-track' })
	]);
}

function buildAutopilotCard(apData, st, opts) {
	var o = opts || {};
	var mode = o.mode || 'scene';
	var onRefresh = o.onRefresh || function() { window.location.reload(); };
	var ap = (apData && apData.ok) ? apData : { enabled: false, mode: 'auto', trial_hours: 72, progress_pct: 0, summary: {}, items: [] };
	var g = (st && st.config && st.config.global) || {};
	var svcNameMap = {};
	((st && st.config && st.config.services) || []).forEach(function(s) { svcNameMap[s.id] = s.name || s.id; });
	var sum = ap.summary || {};
	var items = ap.items || [];
	var isOn = !!(ap.enabled !== undefined ? ap.enabled : g.autopilot_enabled);
	var trialH = (ap.trial_hours !== undefined && ap.trial_hours !== null) ? ap.trial_hours : (g.autopilot_trial_hours || 72);

	var toggleEl = buildToggleSwitch(isOn, function(next) {
		callSaveGlobal({ autopilot_enabled: next ? '1' : '0' }).then(function() {
			ui.addNotification(null, E('p', next
				? _('Auto-Pilot smart trial & auto-classification enabled.')
				: _('Auto-Pilot turned off. Saved trial results remain available for export and manual fine-tuning.')), 'info');
			onRefresh();
		}, function(err) {
			ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
		});
	}, _('Toggle Auto-Pilot'));

	var selHours = E('select', { 'style': 'max-width:155px' }, [
		E('option', { 'value': '24', 'selected': trialH === 24 ? 'selected' : null }, _('24 Hours Trial')),
		E('option', { 'value': '72', 'selected': trialH === 72 ? 'selected' : null }, _('3 Days Trial (Rec.)')),
		E('option', { 'value': '168', 'selected': trialH === 168 ? 'selected' : null }, _('7 Days Trial')),
		E('option', { 'value': '0', 'selected': trialH === 0 ? 'selected' : null }, _('Continuous Auto'))
	]);
	selHours.addEventListener('change', function() {
		callSaveGlobal({ autopilot_trial_hours: selHours.value }).then(function() {
			ui.addNotification(null, E('p', _('Auto-Pilot trial window updated.')), 'info');
			onRefresh();
		});
	});

	var apStatusBadge = isOn
		? badge(ap.mode === 'suggest' ? _('Trialing (Suggest Only)') : _('Active · Auto-Classify'), 'good')
		: badge((sum.exportable > 0) ? _('Paused · Exportable') : _('Disabled'), (sum.exportable > 0) ? 'warn' : '');

	var progText = '';
	if (trialH === 0) {
		progText = _('Continuous optimization mode') + ' · ' + _('Probes') + ': ' + (ap.probe_rounds || 0);
	} else {
		var elapsedH = Math.floor((ap.elapsed_sec || 0) / 3600);
		var remH = Math.ceil((ap.remaining_sec || 0) / 3600);
		progText = _('Trial Progress') + ': ' + (ap.progress_pct || 0) + '% (' + elapsedH + 'h / ' + trialH + 'h' +
			(remH > 0 ? (', ' + remH + 'h ' + _('left')) : (', ' + _('window complete'))) + ')';
	}

	var progBanner = E('div', { 'class': 'mw-ap-banner' }, [
		E('div', { 'style': 'flex:1 1 260px;min-width:220px' }, [
			E('div', { 'style': 'display:flex;align-items:center;justify-content:space-between;gap:8px;font-size:12px' }, [
				E('strong', {}, progText),
				E('span', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted)' },
					_('Tracked') + ': ' + (sum.total_candidates || 0) + ' · ' +
					_('Auto-Routed') + ': ' + (sum.classified || 0) +
					(sum.avg_gain_ms > 0 ? (' · ' + _('Avg Saved') + ' -' + sum.avg_gain_ms + 'ms') : ''))
			]),
			E('div', { 'class': 'mw-bar', 'style': 'margin-top:6px' }, [
				E('div', { 'class': 'mw-bar-fill ' + (isOn ? 'is-good' : 'is-warn'), 'style': 'width:' + (ap.progress_pct || 0) + '%' })
			])
		]),
		E('div', { 'class': 'mw-actions' }, [
			selHours,
			E('button', {
				'class': 'btn cbi-button',
				'click': function() {
					callAutopilotProbeNow('').then(function(r) {
						if (!r || !r.ok) {
							ui.addNotification(null, E('p', (r && r.error) || _('Probe requires >= 2 online WANs')), 'warn');
							return;
						}
						ui.addNotification(null, E('p', _('Completed multi-WAN TCP probe round (') + (r.probed || 0) + ' ' + _('targets') + ').'), 'info');
						onRefresh();
					}, function(err) {
						ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
					});
				}
			}, _('Probe Now')),
			E('button', {
				'class': 'btn cbi-button',
				'click': function() { openExportModal('autopilot', 'json'); }
			}, _('Export for Fine-Tune')),
			E('button', {
				'class': 'btn cbi-button',
				'click': function() { openImportModal(onRefresh); }
			}, _('Import Rules')),
			(sum.exportable > 0) ? E('button', {
				'class': 'btn cbi-button cbi-button-positive',
				'click': function() {
					callPromoteAutopilot('all').then(function(r) {
						if (!r || !r.ok) {
							ui.addNotification(null, E('p', (r && r.error) || _('Promote failed')), 'error');
							return;
						}
						ui.addNotification(null, E('p', _('Promoted') + ' ' + (r.count || 0) + ' ' + _('entries into editable explicit rules.')), 'info');
						onRefresh();
					});
				}
			}, _('Promote All to Rules')) : '',
			(mode === 'pro') ? E('button', {
				'class': 'btn cbi-button cbi-button-negative',
				'click': function() {
					callResetAutopilot().then(function() {
						ui.addNotification(null, E('p', _('Reset Auto-Pilot trial history.')), 'info');
						onRefresh();
					});
				}
			}, _('Reset Trial')) : ''
		])
	]);

	function statusPill(stCode) {
		switch (stCode) {
		case 'classified': return badge(_('Auto-Routed'), 'good');
		case 'suggested': return badge(_('Recommended'), 'info');
		case 'shared_cdn_skip': return badge(_('Shared CDN Guarded'), 'warn');
		case 'pinned_override': return badge(_('Manual Rule'), 'accent');
		case 'ignored': return badge(_('Excluded'), 'danger');
		default: return badge(_('Trialing'), '');
		}
	}

	var bodyEl;
	if (!items.length) {
		bodyEl = E('div', { 'class': 'mw-empty' }, isOn
			? _('Auto-Pilot is actively observing DPI apps & domains. As traffic runs across your WANs, multi-line TCP handshake RTT comparisons will appear here automatically.')
			: _('Enable Auto-Pilot to trial-run your frequent apps & domains across WANs and automatically steer each one to the faster, lower-latency line. Even if you turn it off later, results remain exportable for manual fine-tuning.'));
	} else if (mode === 'scene') {
		var rows = items.slice(0, 12).map(function(it) {
			var wKeys = Object.keys(it.wans || {});
			var maxRtt = 1;
			wKeys.forEach(function(wk) {
				var rv = it.wans[wk] && it.wans[wk].rtt_ema;
				if (rv && rv > maxRtt)
					maxRtt = rv;
			});
			var barEls = wKeys.length ? wKeys.map(function(wk) {
				var w = it.wans[wk] || {};
				var isWin = (it.recommended_wan && it.recommended_wan === wk);
				var pct = w.rtt_ema ? Math.max(10, Math.min(100, Math.round((w.rtt_ema * 100) / maxRtt))) : 100;
				return E('div', { 'class': 'mw-ap-bar-item' }, [
					E('span', { 'style': 'overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-weight:' + (isWin ? '700' : '500') }, svcNameMap[wk] || wk),
					E('div', { 'class': 'mw-ap-bar-track' }, [
						E('div', { 'class': 'mw-ap-bar-fill' + (isWin ? ' is-win' : ''), 'style': 'width:' + pct + '%' })
					]),
					E('span', { 'class': 'mw-mono', 'style': 'text-align:right;color:' + (isWin ? 'var(--mw-good)' : 'var(--mw-muted)') },
						w.rtt_ema != null ? (w.rtt_ema + 'ms') : _('Fail'))
				]);
			}) : [ E('span', { 'class': 'mw-kpi-sub', 'style': 'margin:0' }, _('Awaiting multi-WAN TCP RTT samples...')) ];

			var actBtns = [];
			if (it.recommended_wan && it.status !== 'pinned_override') {
				actBtns.push(E('button', {
					'class': 'btn cbi-button',
					'click': function() {
						callPromoteAutopilot(it.key).then(function(r) {
							if (r && r.ok) {
								ui.addNotification(null, E('p', _('Promoted to permanent rule:') + ' ' + it.label), 'info');
								onRefresh();
							}
						});
					}
				}, _('Pin Rule')));
			}
			var igTok = (it.domains && it.domains[0]) || it.sample_ip;
			if (igTok && it.status !== 'ignored') {
				actBtns.push(E('button', {
					'class': 'btn cbi-button cbi-button-negative',
					'click': function() {
						callIgnoreLearned(igTok).then(function() {
							ui.addNotification(null, E('p', _('Excluded from Auto-Pilot:') + ' ' + igTok), 'info');
							onRefresh();
						});
					}
				}, _('Ignore')));
			}

			return E('div', { 'class': 'mw-ap-row' }, [
				E('div', {}, [
					E('div', { 'style': 'display:flex;align-items:center;gap:6px;flex-wrap:wrap' }, [
						E('strong', {}, it.label || it.key),
						statusPill(it.status)
					]),
					E('div', { 'class': 'mw-mono', 'style': 'font-size:11px;color:var(--mw-muted);margin-top:3px' },
						(it.recommended_wan ? ('→ ' + (svcNameMap[it.recommended_wan] || it.recommended_wan)) : '') +
						(it.gain_ms > 0 ? (' · -' + it.gain_ms + 'ms') : '') +
						(it.confidence > 0 ? (' · ' + it.confidence + '%') : ''))
				]),
				E('div', { 'class': 'mw-ap-bars' }, barEls),
				E('div', { 'class': 'mw-actions' }, actBtns)
			]);
		});
		bodyEl = E('div', { 'class': 'mw-ap-list' }, rows);
	} else {
		/* CCIE Pro Mode full evaluation matrix */
		var proRows = items.slice(0, 40).map(function(it) {
			var wanCells = Object.keys(it.wans || {}).map(function(wk) {
				var w = it.wans[wk] || {};
				var tot = (w.ok || 0) + (w.fail || 0);
				var isWin = (it.recommended_wan === wk);
				return E('div', { 'class': 'mw-mono', 'style': 'font-size:11px;color:' + (isWin ? 'var(--mw-good)' : 'var(--mw-muted)') },
					(isWin ? '★ ' : '') + (svcNameMap[wk] || wk) + ': ' +
					(w.rtt_ema != null ? (w.rtt_ema + 'ms') : 'N/A') +
					' ±' + (w.jitter_ema || 0) + 'ms · ' + (w.ok || 0) + '/' + tot + ' · sc=' + (w.score || '-'));
			});
			return E('tr', {}, [
				E('td', {}, [
					E('strong', {}, it.label || it.key),
					E('div', { 'class': 'mw-mono', 'style': 'font-size:11px;color:var(--mw-muted)' },
						(it.domains || []).slice(0, 3).join(', ') + ' · ' + (it.sample_ip || '-') + ':' + (it.sample_port || 443))
				]),
				E('td', {}, statusPill(it.status)),
				E('td', {}, wanCells.length ? E('div', {}, wanCells) : E('span', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted)' }, _('Pending'))),
				E('td', {}, it.recommended_wan
					? E('div', {}, [
						badge(svcNameMap[it.recommended_wan] || it.recommended_wan, 'good'),
						it.gain_ms > 0 ? E('div', { 'class': 'mw-mono', 'style': 'font-size:11px;color:var(--mw-good);margin-top:2px' }, '-' + it.gain_ms + ' ms') : ''
					]) : '-'),
				E('td', { 'class': 'mw-mono' }, it.confidence ? (it.confidence + '% (' + (it.win_streak || 0) + 'x)') : '-'),
				E('td', {}, E('div', { 'class': 'mw-actions' }, [
					E('button', {
						'class': 'btn cbi-button',
						'click': function() {
							callAutopilotProbeNow(it.key).then(function(r) {
								if (r && r.ok) onRefresh();
								else ui.addNotification(null, E('p', (r && r.error) || _('Probe failed')), 'warn');
							});
						}
					}, _('Probe')),
					it.recommended_wan ? E('button', {
						'class': 'btn cbi-button',
						'click': function() {
							callPromoteAutopilot(it.key).then(function(r) {
								if (r && r.ok) {
									ui.addNotification(null, E('p', _('Promoted rule:') + ' ' + it.label), 'info');
									onRefresh();
								}
							});
						}
					}, _('Promote')) : ''
				]))
			]);
		});
		bodyEl = E('div', { 'class': 'mw-table-wrap', 'style': 'max-height:360px;overflow-y:auto' }, [
			E('table', { 'class': 'mw-table' }, [
				E('thead', {}, E('tr', {}, [
					E('th', {}, _('Application / Domain & Probe Target')),
					E('th', {}, _('Status')),
					E('th', {}, _('Multi-WAN TCP RTT · Jitter · OK/Total · Score')),
					E('th', {}, _('Winner / Gain')),
					E('th', {}, _('Confidence')),
					E('th', {}, _('Actions'))
				])),
				E('tbody', {}, proRows)
			])
		]);
	}

	return E('div', { 'class': 'mw-card' }, [
		E('div', { 'class': 'mw-card-head' }, [
			E('div', { 'style': 'display:flex;align-items:center;gap:10px;flex-wrap:wrap' }, [
				toggleEl,
				E('h3', { 'class': 'mw-card-title' }, _('Auto-Pilot Smart Trial & Auto-Classification')),
				apStatusBadge
			]),
			mode === 'pro'
				? badge(_('Tier 3a · @mwan_ap_<wan> + Split DNS · Subordinated to Explicit Rules'), 'info')
				: ''
		]),
		E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:10px' },
			_('Measures real multi-WAN TCP handshake RTT & reliability for your frequent apps/domains (works even when ICMP ping is blocked), skips Shared CDN collisions, and automatically classifies winners to the optimal WAN. Turning it off preserves all trial results for export & manual fine-tuning.')),
		progBanner,
		bodyEl
	]);
}

function runApply(onDone) {
	ui.showModal(_('Applying Multi-WAN Configuration'), [
		E('p', { 'class': 'spinning' }, _('Reconciling network, firewall, ip rules and nftables...'))
	]);
	return callApply(true).then(function(res) {
		ui.hideModal();
		if (res && res.ok) {
			var msg = (res.enabled === false)
				? _('Configuration saved, but Orchestrator is still in Standby (disabled). Click Enable & Apply in Cockpit or Settings to activate.')
				: (res.network_changed === false
					? _('Multi-WAN configuration applied (zero-disruption, existing WANs stayed online).')
					: _('Multi-WAN configuration applied successfully.'));
			ui.addNotification(null, E('p', msg), 'info');
			if (onDone)
				onDone();
		} else {
			var msgs = (res && res.errors) ? res.errors.map(function(e) { return e.message; }).join('; ') : _('Apply failed');
			ui.addNotification(null, E('p', msgs), 'error');
		}
	}, function(err) {
		ui.hideModal();
		ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
	});
}

function buildCopyButton(getText, label) {
	return E('button', {
		'type': 'button',
		'class': 'btn cbi-button',
		'style': 'padding:2px 9px;font-size:11px;min-height:0;height:auto',
		'click': function() {
			var txt = typeof getText === 'function' ? String(getText() || '') : String(getText || '');
			if (navigator.clipboard && navigator.clipboard.writeText) {
				navigator.clipboard.writeText(txt).then(function() {
					ui.addNotification(null, E('p', _('Copied to clipboard.')), 'info');
				});
			} else {
				var ta = document.createElement('textarea');
				ta.value = txt;
				document.body.appendChild(ta);
				ta.select();
				try { document.execCommand('copy'); } catch (e) {}
				document.body.removeChild(ta);
				ui.addNotification(null, E('p', _('Copied to clipboard.')), 'info');
			}
		}
	}, label || _('Copy'));
}

function buildBitmaskBar(st) {
	var cfg = (st && st.config) || {};
	var g = cfg.global || {};
	var qos = (st && st.qos_synergy) || {};
	var proxy = (st && st.proxy_compat) || {};
	var proxyNames = (proxy.detected || []).map(function(p) { return p.name; }).join(', ');
	return E('div', { 'class': 'mw-bitbar-wrap' }, [
		E('div', { 'class': 'mw-bitbar-head' }, [
			E('span', {}, _('32-bit Conntrack / Fwmark Isolation Register')),
			E('span', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted);font-weight:400' },
				_('mangle+5 · Zero-Conflict Plane'))
		]),
		E('div', { 'class': 'mw-bitbar' }, [
			E('div', { 'class': 'mw-bitseg is-qos' }, [
				E('div', { 'class': 'mw-bitseg-bits' }, [
					E('span', {}, 'Bits [31..24]'),
					E('span', {}, '0xFF000000')
				]),
				E('div', { 'class': 'mw-bitseg-name' }, 'QoS v2 / DPI'),
				E('div', { 'class': 'mw-bitseg-desc' },
					qos.installed
						? (_('Active') + ' · CoS/DPI/BT · ' + _('untouched'))
						: (_('Reserved') + ' · CoS/DPI/BT'))
			]),
			E('div', { 'class': 'mw-bitseg is-mwan' }, [
				E('div', { 'class': 'mw-bitseg-bits' }, [
					E('span', {}, 'Bits [23..16]'),
					E('span', {}, '0x00FF0000')
				]),
				E('div', { 'class': 'mw-bitseg-name' }, 'Multi-WAN Policy'),
				E('div', { 'class': 'mw-bitseg-desc' },
					_('Tables 120–149') + ' · ' + (g.enabled ? _('Active') : _('Standby')))
			]),
			E('div', { 'class': 'mw-bitseg is-proxy' }, [
				E('div', { 'class': 'mw-bitseg-bits' }, [
					E('span', {}, 'Bits [15..0]'),
					E('span', {}, '0x0000FFFF')
				]),
				E('div', { 'class': 'mw-bitseg-name' }, _('Transparent Proxy / Fake-IP')),
				E('div', { 'class': 'mw-bitseg-desc' },
					(g.proxy_compat !== false ? _('Bypassed') : _('Manual')) +
					(proxyNames ? (' · ' + proxyNames) : ' · 198.18.0.0/15') +
					(g.proxy_outbound_mark ? (' · pin ' + g.proxy_outbound_mark) : ''))
			])
		])
	]);
}

return baseclass.extend({
	callStatus: callStatus,
	callPreview: callPreview,
	callTelemetry: callTelemetry,
	callListSticky: callListSticky,
	callFlushSticky: callFlushSticky,
	callResetCounters: callResetCounters,
	callSimulateRoute: callSimulateRoute,
	callReorderRules: callReorderRules,
	callSaveGlobal: callSaveGlobal,
	callSaveService: callSaveService,
	callAdoptExistingWan: callAdoptExistingWan,
	callSaveExistingWan: callSaveExistingWan,
	callDeleteService: callDeleteService,
	callSavePortBinds: callSavePortBinds,
	callSavePool: callSavePool,
	callDeletePool: callDeletePool,
	callSaveRule: callSaveRule,
	callDeleteRule: callDeleteRule,
	callSaveIpset: callSaveIpset,
	callDeleteIpset: callDeleteIpset,
	callApply: callApply,
	callRollback: callRollback,
	callFlushWan: callFlushWan,
	callProbeNow: callProbeNow,
	callListAppCatalog: callListAppCatalog,
	callIspStatus: callIspStatus,
	callUpdateIspDb: callUpdateIspDb,
	callResetIspDb: callResetIspDb,
	callSaveIspCustom: callSaveIspCustom,
	callLearnStatus: callLearnStatus,
	callPinDiscovery: callPinDiscovery,
	callIgnoreLearned: callIgnoreLearned,
	callUnignoreLearned: callUnignoreLearned,
	callClearLearned: callClearLearned,
	callResetTcn: callResetTcn,
	callAutopilotStatus: callAutopilotStatus,
	callAutopilotProbeNow: callAutopilotProbeNow,
	callPromoteAutopilot: callPromoteAutopilot,
	callResetAutopilot: callResetAutopilot,
	callApplyScenePreset: callApplyScenePreset,
	callExportConfig: callExportConfig,
	callImportConfig: callImportConfig,
	callProInspect: callProInspect,
	isRouteMode: isRouteMode,
	ensureCss: ensureCss,
	getUiMode: getUiMode,
	buildModeToggle: buildModeToggle,
	scenePresetLabel: scenePresetLabel,
	openExportModal: openExportModal,
	openImportModal: openImportModal,
	buildToggleSwitch: buildToggleSwitch,
	buildAutopilotCard: buildAutopilotCard,
	buildCopyButton: buildCopyButton,
	buildBitmaskBar: buildBitmaskBar,
	ispLabel: ispLabel,
	fmtBytes: fmtBytes,
	fmtBps: fmtBps,
	fmtCount: fmtCount,
	fmtDuration: fmtDuration,
	fmtTimestamp: fmtTimestamp,
	badge: badge,
	policyLabel: policyLabel,
	policyBadge: policyBadge,
	accelBadge: accelBadge,
	healthBadge: healthBadge,
	showPreviewModal: showPreviewModal,
	runApply: runApply
});
