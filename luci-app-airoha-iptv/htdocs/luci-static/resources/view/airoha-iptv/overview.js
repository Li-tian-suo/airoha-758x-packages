// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha IPTV — Overview & Topology.
// Live poll.add updates only telemetry containers so unsaved form edits stay intact.
// Interactive topologyFlow updates immediately on every mode/VLAN/toggle edit.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require ui';
'require airoha-ui.ui as ahui';

var callOverview = rpc.declare({
	object: 'luci.airoha-iptv',
	method: 'overview',
	params: []
});

var callSetIgmp = rpc.declare({
	object: 'luci.airoha-iptv',
	method: 'setIgmpSnooping',
	params: ['bridge', 'enabled']
});

var callSetFusionConfig = rpc.declare({
	object: 'luci.airoha-iptv',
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

var MODE_CARDS = [
	{ id: 'off', title: _('Off'), desc: _('Disable IPTV routing, bridge guard, and proxy services.') },
	{ id: 'routed', title: _('Routed'), desc: _('L3 DHCP Option 121/249 into isolated table with unicast proxy.') },
	{ id: 'bridge', title: _('Bridge'), desc: _('L2 passthrough with Error-1302 anti-MAC-flap port isolation.') },
	{ id: 'single_wire', title: _('Single-Wire'), desc: _('Hybrid L2 multicast and L3 service over a single trunk.') }
];

var ISP_PRESETS = [
	{
		id: 'ct_single',
		label: _('Telecom VLAN 43'),
		apply: { mode: 'routed', service_vlan: '43', mcast_vlan: '', dhcp_opt60: '', dhcp_opt121: true, dhcp_opt249: true, omcproxy_enabled: false, ip4table: 108 }
	},
	{
		id: 'ct_dual',
		label: _('Telecom Dual 45+51'),
		apply: { mode: 'routed', service_vlan: '45', mcast_vlan: '51', dhcp_opt60: 'CTCIPTV', dhcp_opt121: true, dhcp_opt249: true, omcproxy_enabled: true, ip4table: 108 }
	},
	{
		id: 'cu_dual',
		label: _('Unicom Dual 3964+4000'),
		apply: { mode: 'single_wire', service_vlan: '3964', mcast_vlan: '4000', dhcp_opt60: 'CUIPTV', dhcp_opt121: true, dhcp_opt249: true, omcproxy_enabled: true, ip4table: 108 }
	},
	{
		id: 'cm_single',
		label: _('Mobile VLAN 42'),
		apply: { mode: 'routed', service_vlan: '42', mcast_vlan: '', dhcp_opt60: '', dhcp_opt121: true, dhcp_opt249: true, omcproxy_enabled: false, ip4table: 108 }
	}
];

var ENGINE_LIST = [
	{ name: 'airoha-iptv-msd', role: _('Unicast proxy (built-in)') },
	{ name: 'rtp2httpd', role: _('Unicast proxy (FCC/RTSP)') },
	{ name: 'msd_lite', role: _('Unicast proxy (UDP relay)') },
	{ name: 'udpxy', role: _('Unicast proxy (legacy)') },
	{ name: 'omcproxy', role: _('IGMP/MLD proxy') },
	{ name: 'airoha-iptv-m2u-joiner', role: _('IGMP group keeper') }
];

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function boxErrorText(box) {
	if (box && box.__rpcError)
		return _('RPC request failed') + (box.__rpcError ? ': ' + box.__rpcError : '');
	if (box && box.error)
		return box.error;
	return _('no data');
}

function modeTitle(id) {
	for (var i = 0; i < MODE_CARDS.length; i++) {
		if (MODE_CARDS[i].id === id) return MODE_CARDS[i].title;
	}
	return _('Off');
}

function navLink(label, route, iconName) {
	var kids = [];
	if (iconName) kids.push(ahui.icon(iconName, 14));
	kids.push(document.createTextNode(label));
	return E('a', {
		'class': 'ah-btn ah-btn-sm',
		href: L.url.apply(L, route.split('/'))
	}, kids);
}

var IPTV_OV_CACHE_KEY = 'ah_iptv_ov_v1';

return view.extend({
	load: function() {
		var cached = ahui.cacheGet(IPTV_OV_CACHE_KEY, 300000);
		if (cached && !cached.__rpcError)
			return Promise.resolve({ data: cached, fromCache: true });
		return callSafe(callOverview).then(function(res) {
			if (res && !res.__rpcError)
				ahui.cacheSet(IPTV_OV_CACHE_KEY, res);
			return { data: res, fromCache: false };
		});
	},

	render: function(loaded) {
		var fromCache = !!(loaded && loaded.fromCache);
		var initial = (loaded && loaded.data !== undefined) ? loaded.data : loaded;
		var lastData = (initial && !initial.__rpcError) ? initial : null;
		var formLoaded = false;
		var lastPreset = '';
		var pending = null;
		var lastUpdated = lastData ? new Date() : null;

		var draft = {
			enabled: false,
			mode: 'off',
			iface: 'iptv',
			mcast_iface: 'iptv_mcast',
			service_vlan: '',
			mcast_vlan: '',
			service_port: '',
			mcast_port: '',
			ip4table: 108,
			sync_opt121_main: true,
			anti_mac_flap: true,
			static_fdb_mac: '',
			omcproxy_enabled: false,
			dhcp_opt60: '',
			dhcp_opt61: '',
			dhcp_opt121: true,
			dhcp_opt249: true
		};

		var headerHost = E('div', {});
		var alertHost = E('div', {});
		var kpiHost = E('div', {});
		var topoHost = E('div', {});
		var enableSwitchHost = E('div', {});
		var modeGridHost = E('div', {});
		var presetHost = E('div', {});
		var togglesHost = E('div', {});
		var guardHost = E('div', {});
		var engineHost = E('div', {});
		var dhcpHost = E('div', {});
		var bridgesHost = E('div', {});
		var bridgesMsg = E('span', { 'class': 'ah-row' });
		var formMsg = E('span', { 'class': 'ah-row' });
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);

		var refreshBtn = ahui.button(_('Refresh'), { icon: 'refresh', small: true });
		var saveBtn = ahui.button(_('Save and apply'), { kind: 'primary', icon: 'check', disabled: !L.hasViewPermission() });

		var inIface = E('input', { type: 'text', placeholder: 'iptv' });
		var inMcastIface = E('input', { type: 'text', placeholder: 'iptv_mcast' });
		var inSvcVlan = E('input', { type: 'text', 'class': 'ah-num', placeholder: '43' });
		var inMcastVlan = E('input', { type: 'text', 'class': 'ah-num', placeholder: '51' });
		var inSvcPort = E('input', { type: 'text', 'class': 'ah-mono', placeholder: 'pon0.43' });
		var inMcastPort = E('input', { type: 'text', 'class': 'ah-mono', placeholder: 'pon0.51' });
		var inTable = E('input', { type: 'number', min: '1', max: '252', value: '108' });
		var inStaticFdb = E('input', { type: 'text', 'class': 'ah-mono', placeholder: 'aa:bb:cc:dd:ee:ff' });
		var inOpt60 = E('input', { type: 'text', placeholder: 'CTCIPTV' });
		var inOpt61 = E('input', { type: 'text', placeholder: _('Optional client ID') });

		function syncInputsFromDraft() {
			inIface.value = draft.iface || 'iptv';
			inMcastIface.value = draft.mcast_iface || 'iptv_mcast';
			inSvcVlan.value = draft.service_vlan || '';
			inMcastVlan.value = draft.mcast_vlan || '';
			inSvcPort.value = draft.service_port || '';
			inMcastPort.value = draft.mcast_port || '';
			inTable.value = String(draft.ip4table != null ? draft.ip4table : 108);
			inStaticFdb.value = draft.static_fdb_mac || '';
			inOpt60.value = draft.dhcp_opt60 || '';
			inOpt61.value = draft.dhcp_opt61 || '';
		}

		function readInputsIntoDraft() {
			draft.iface = inIface.value.trim() || 'iptv';
			draft.mcast_iface = inMcastIface.value.trim();
			draft.service_vlan = inSvcVlan.value.trim();
			draft.mcast_vlan = inMcastVlan.value.trim();
			draft.service_port = inSvcPort.value.trim();
			draft.mcast_port = inMcastPort.value.trim();
			var t = parseInt(inTable.value, 10);
			draft.ip4table = isNaN(t) ? 108 : t;
			draft.static_fdb_mac = inStaticFdb.value.trim();
			draft.dhcp_opt60 = inOpt60.value.trim();
			draft.dhcp_opt61 = inOpt61.value.trim();
		}

		function renderHeader() {
			var msd = (lastData && lastData.msd) || {};
			var g = msd.global || {};
			var mc = msd.config || {};
			var mode = g.mode || 'off';
			updatedBadge.textContent = lastUpdated
				? _('Updated %s · 5s refresh').format(lastUpdated.toLocaleTimeString())
				: _('Awaiting initial read');

			dom.content(headerHost, [ahui.header(_('IPTV'), {
				icon: 'tv',
				subtitle: _('VLAN topology, DHCP Option 60/61/121/249, Error-1302 bridge guard, and IGMP snooping.'),
				badges: [
					ahui.pill(_('Mode') + ': ' + modeTitle(mode), mode === 'off' ? '' : 'accent'),
					ahui.pill(mc.enabled ? (mc.engine || 'airoha-iptv-msd') : _('Proxy off'), mc.enabled ? 'ok' : '')
				],
				actions: [updatedBadge, refreshBtn]
			})]);
		}

		function renderKpis() {
			var msd = (lastData && lastData.msd) || {};
			var g = msd.global || {};
			var mc = msd.config || {};
			var rt = msd.runtime || null;
			var m2 = msd.m2u || {};
			var lease = msd.lease || {};
			var opt121 = msd.opt121 || [];
			var engs = (lastData && lastData.engines) || {};
			var activeEng = mc.engine || 'airoha-iptv-msd';
			var engRunning = !!(engs[activeEng] && engs[activeEng].running);
			var joinRunning = !!(engs['airoha-iptv-m2u-joiner'] && engs['airoha-iptv-m2u-joiner'].running);
			var mode = g.mode || 'off';

			dom.content(kpiHost, [ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Operating Mode'),
					value: modeTitle(mode),
					badge: ahui.pill(g.enabled ? _('Enabled') : _('Off'), g.enabled ? 'ok' : ''),
					icon: 'layers',
					sub: g.service_vlan ? ('VLAN ' + g.service_vlan + (g.mcast_vlan ? (' + ' + g.mcast_vlan) : '')) : _('No VLAN assigned')
				}),
				ahui.kpiCard({
					label: _('HTTP Unicast Proxy'),
					value: engRunning ? ahui.fmtKbps(rt ? (Number(rt.total_kbps) || 0) : 0) : (':' + (mc.port || 4088)),
					badge: ahui.pill(engRunning ? _('Running') : (mc.enabled ? _('Configured') : _('Off')), engRunning ? 'ok' : (mc.enabled ? 'warn' : '')),
					icon: 'globe',
					sub: (rt && engRunning)
						? (_('%d ch · %d clients').format(rt.active_channels || 0, rt.active_clients || 0))
						: activeEng
				}),
				ahui.kpiCard({
					label: _('NPU 0-CPU M2U'),
					value: joinRunning ? _('%d groups').format((m2.groups && m2.groups.length) || 0) : (m2.enabled ? _('Standby') : _('Off')),
					badge: ahui.pill(joinRunning ? _('Active') : _('Idle'), joinRunning ? 'ok' : ''),
					icon: 'cpu',
					sub: lastData && lastData.has_npu === false ? _('PPE standalone mode') : _('Hart 6 offload and group keeper')
				}),
				ahui.kpiCard({
					label: _('DHCP Lease & Routes'),
					value: lease.ip || _('No lease'),
					badge: ahui.pill(opt121.length + ' ' + _('routes'), opt121.length ? 'accent' : '', { dot: false }),
					icon: 'network',
					sub: _('Table %s').format(String(lease.table || draft.ip4table || 108))
				})
			], 4)]);
		}

		function renderTopology() {
			var active = draft.enabled && draft.mode !== 'off';
			var svcTag = draft.service_vlan ? ('pon0.' + draft.service_vlan) : (draft.service_port || 'pon0');
			var mcastTag = draft.mcast_vlan ? ('pon0.' + draft.mcast_vlan) : (draft.mcast_port || '');
			var vlanVal = mcastTag ? (svcTag + ' + ' + mcastTag) : svcTag;
			var vlanSub = draft.mode === 'routed'
				? (_('L3 Table %s').format(String(draft.ip4table || 108)) + (draft.dhcp_opt60 ? (' · Opt60') : ''))
				: draft.mode === 'bridge'
					? _('L2 Transparent Passthrough')
					: draft.mode === 'single_wire'
						? _('Hybrid L2 + L3 Trunk')
						: _('Idle');

			var midTitle = draft.omcproxy_enabled ? _('Bridge Guard & omcproxy') : _('Bridge Guard');
			var midVal = (draft.anti_mac_flap ? _('Error-1302 On') : _('Guard Off')) +
				(draft.omcproxy_enabled ? ' · IGMP Proxy' : '');
			var midSub = draft.static_fdb_mac
				? (_('Pinned FDB: %s').format(draft.static_fdb_mac))
				: (draft.service_port || draft.mcast_port
					? [draft.service_port, draft.mcast_port].filter(Boolean).join(' / ')
					: _('Port isolation ready'));

			var msdCfg = (lastData && lastData.msd && lastData.msd.config) || {};
			var lanVal = msdCfg.enabled
				? ((msdCfg.engine || 'airoha-iptv-msd') + ':' + (msdCfg.port || 4088))
				: (draft.mode === 'bridge' ? _('Dedicated STB') : _('LAN / Proxy Off'));
			var lanSub = (draft.dhcp_opt121 || draft.dhcp_opt249)
				? (_('Opt121/249') + (draft.sync_opt121_main ? _(' synced to main') : _(' isolated')))
				: _('Standard routing');

			dom.content(topoHost, [
				ahui.topologyFlow([
					{
						title: _('PON Uplink'),
						value: 'pon0',
						sub: active ? _('Optical ingress active') : _('Pipeline disabled'),
						active: active,
						tone: active ? 'ok' : ''
					},
					{
						title: mcastTag ? _('Service & Mcast VLAN') : _('Service VLAN'),
						value: vlanVal,
						sub: vlanSub,
						active: active,
						tone: active ? 'accent' : ''
					},
					{
						title: midTitle,
						value: midVal,
						sub: midSub,
						active: active && (draft.anti_mac_flap || draft.omcproxy_enabled),
						tone: active && draft.anti_mac_flap ? 'ok' : (active && draft.omcproxy_enabled ? 'accent' : '')
					},
					{
						title: _('LAN / Unicast Proxy'),
						value: lanVal,
						sub: lanSub,
						active: active && (msdCfg.enabled || draft.mode === 'bridge'),
						tone: active && msdCfg.enabled ? 'ok' : ''
					}
				])
			]);
		}

		function renderControls() {
			dom.content(enableSwitchHost, [
				ahui.toggleSwitch(draft.enabled, function(on) {
					draft.enabled = on;
					if (!on)
						draft.mode = 'off';
					else if (draft.mode === 'off')
						draft.mode = 'routed';
					renderControls();
					renderTopology();
				}, {
					label: _('Enable IPTV'),
					disabled: !L.hasViewPermission()
				})
			]);

			dom.content(modeGridHost, [
				E('div', { 'class': 'ah-grid ah-grid-4' }, MODE_CARDS.map(function(m) {
					var sel = (draft.mode === m.id);
					var el = E('div', {
						'class': 'ah-choice-card' + (sel ? ' is-selected' : ''),
						role: 'button',
						tabindex: '0'
					}, [
						E('div', { 'class': 'ah-between' }, [
							E('strong', { style: 'font-size:14px' }, m.title),
							sel ? ahui.pill(_('Selected'), 'accent', { dot: false }) : ''
						]),
						E('div', { 'class': 'ah-field-help' }, m.desc)
					]);
					el.addEventListener('click', function() {
						draft.mode = m.id;
						draft.enabled = (m.id !== 'off');
						lastPreset = '';
						renderControls();
						renderTopology();
					});
					return el;
				}))
			]);

			dom.content(presetHost, [
				E('div', { 'class': 'ah-row', style: 'gap:10px;flex-wrap:wrap' }, [
					E('span', { 'class': 'ah-field-label' }, _('ISP Quick Presets')),
					ahui.presetPills(ISP_PRESETS.map(function(p) {
						return { value: p.id, label: p.label };
					}), lastPreset, function(id) {
						var found = ISP_PRESETS.find(function(p) { return p.id === id; });
						if (!found) return;
						Object.assign(draft, found.apply);
						draft.enabled = true;
						lastPreset = id;
						syncInputsFromDraft();
						renderControls();
						renderTopology();
						ui.addNotification(null, E('p', _('Preset loaded. Review VLAN IDs and click Save and apply.')), 'info');
					})
				])
			]);

			dom.content(togglesHost, [
				E('div', { 'class': 'ah-grid ah-grid-3', style: 'gap:12px' }, [
					ahui.toggleSwitch(draft.anti_mac_flap, function(on) {
						draft.anti_mac_flap = on;
						renderTopology();
					}, { label: _('Error-1302 anti-MAC-flap guard'), disabled: !L.hasViewPermission() }),
					ahui.toggleSwitch(draft.omcproxy_enabled, function(on) {
						draft.omcproxy_enabled = on;
						renderTopology();
					}, { label: _('omcproxy IGMP proxy'), disabled: !L.hasViewPermission() }),
					ahui.toggleSwitch(draft.sync_opt121_main, function(on) {
						draft.sync_opt121_main = on;
						renderTopology();
					}, { label: _('Sync Option 121 to main table'), disabled: !L.hasViewPermission() }),
					ahui.toggleSwitch(draft.dhcp_opt121, function(on) {
						draft.dhcp_opt121 = on;
						renderTopology();
					}, { label: _('DHCP Option 121'), disabled: !L.hasViewPermission() }),
					ahui.toggleSwitch(draft.dhcp_opt249, function(on) {
						draft.dhcp_opt249 = on;
						renderTopology();
					}, { label: _('DHCP Option 249'), disabled: !L.hasViewPermission() })
				])
			]);
		}

		function renderEngines() {
			var engines = (lastData && lastData.engines) || {};
			var activeEngine = (lastData && lastData.msd && lastData.msd.config && lastData.msd.config.engine) || 'airoha-iptv-msd';
			dom.content(engineHost, [ahui.table([
				{ key: 'name', label: _('Engine'), mono: true },
				{ key: 'role', label: _('Role') },
				{ key: 'status', label: _('Status') },
				{ key: 'path', label: _('Path'), mono: true }
			], ENGINE_LIST.map(function(item) {
				var st = engines[item.name] || {};
				var statusNode = st.running
					? ahui.pill(_('Running'), 'ok')
					: (st.installed ? ahui.pill(_('Installed'), 'accent') : ahui.pill(_('Missing'), ''));
				return {
					name: E('span', { 'class': 'ah-row', style: 'gap:8px' }, [
						E('span', {}, item.name),
						item.name === activeEngine ? ahui.pill(_('Active'), 'accent', { dot: false }) : ''
					]),
					role: item.role,
					status: statusNode,
					path: st.path || '-'
				};
			}))]);
		}

		function renderGuard() {
			var guard = (lastData && lastData.bridge_guard) || {};
			var rows = [];
			['service_port', 'mcast_port'].forEach(function(key) {
				var g = guard[key];
				if (!g) return;
				rows.push({
					port: g.port,
					role: key === 'service_port' ? _('Service') : _('Multicast'),
					learning: g.learning === '0' ? ahui.pill(_('Off'), 'ok') : (g.learning === '1' ? ahui.pill(_('On'), 'warn') : '-'),
					isolated: g.isolated === '1' ? ahui.pill(_('On'), 'ok') : (g.isolated === '0' ? ahui.pill(_('Off'), '') : '-'),
					ucast: g.unicast_flood != null ? g.unicast_flood : '-',
					bcast: g.broadcast_flood != null ? g.broadcast_flood : '-',
					mrouter: g.multicast_router != null ? g.multicast_router : '-'
				});
			});
			dom.content(guardHost, [ahui.table([
				{ key: 'port', label: _('Port'), mono: true },
				{ key: 'role', label: _('Role') },
				{ key: 'learning', label: _('Learning') },
				{ key: 'isolated', label: _('Isolated') },
				{ key: 'ucast', label: _('Unicast Flood'), numeric: true },
				{ key: 'bcast', label: _('Broadcast Flood'), numeric: true },
				{ key: 'mrouter', label: _('Mcast Router'), numeric: true }
			], rows, { emptyText: _('No active bridge port guard sysfs nodes detected.') })]);
		}

		function renderDhcp() {
			var msd = (lastData && lastData.msd) || {};
			var lease = msd.lease;
			var routes = msd.opt121 || [];

			var leaseNode = (lease && lease.ip)
				? ahui.kvList([
					[_('Lease IP'), lease.ip, 'ah-mono'],
					[_('Gateway'), lease.router || '-', 'ah-mono'],
					[_('Route table'), lease.table || '108', 'ah-num'],
					[_('Option 121 routes'), String(lease.opt121_count || routes.length), 'ah-num'],
					[_('Updated'), lease.updated || '-', 'ah-num']
				])
				: E('div', { 'class': 'ah-empty' }, _('No active DHCP lease recorded in /var/run/airoha-iptv/lease.env.'));

			var routesNode = ahui.table([
				{ key: 'dest', label: _('Destination CIDR'), mono: true },
				{ key: 'gw', label: _('Gateway'), mono: true }
			], routes, { emptyText: _('No Option 121/249 routes installed.') });

			dom.content(dhcpHost, [E('div', { 'class': 'ah-stack', style: 'gap:12px' }, [leaseNode, routesNode])]);
		}

		function renderBridges() {
			var box = lastData && lastData.bridges;
			if (!box || !box.ok) {
				dom.content(bridgesHost, [ahui.notice(_('Bridge configuration unavailable') + ': ' + boxErrorText(box), 'err')]);
				return;
			}
			var list = box.data || [];
			if (!list.length) {
				dom.content(bridgesHost, [E('div', { 'class': 'ah-empty' }, _('No bridge device configured in /etc/config/network.'))]);
				return;
			}

			var rows = list.map(function(b) {
				var on = (b.igmp_snooping === '1');
				var isLan = (b.name === 'br-lan' || b.section === 'lan');
				var sw = ahui.toggleSwitch(on, function(targetBool, btnEl) {
					var target = targetBool ? 1 : 0;
					if (isLan && target === 1 && !confirm(_('Enabling IGMP snooping on %s may disrupt mDNS/HomeKit. Continue?').format(b.name))) {
						renderBridges();
						return;
					}
					btnEl.disabled = true;
					dom.content(bridgesMsg, [ahui.pill(_('Applying'), '')]);
					callSafe(function() { return callSetIgmp(b.name, target); }).then(function(res) {
						btnEl.disabled = false;
						if (res && res.ok) {
							dom.content(bridgesMsg, [ahui.pill(res.warning ? (_('Updated with warning') + ': ' + res.warning) : _('IGMP snooping updated'), res.warning ? 'warn' : 'ok')]);
							refreshLive();
						}
						else {
							dom.content(bridgesMsg, [ahui.pill(_('Failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err')]);
							renderBridges();
						}
					});
				}, {
					label: on ? _('On') : _('Off'),
					disabled: !L.hasViewPermission()
				});

				return {
					name: b.name,
					type: b.kind === 'device' ? _('Device') : _('Interface'),
					ports: (b.ports && b.ports.length) ? b.ports.join(' ') : '-',
					snooping: on ? ahui.pill(_('Enabled'), isLan ? 'warn' : 'ok') : ahui.pill(_('Disabled'), ''),
					toggle: sw
				};
			});

			dom.content(bridgesHost, [ahui.table([
				{ key: 'name', label: _('Bridge'), mono: true },
				{ key: 'type', label: _('Type') },
				{ key: 'ports', label: _('Ports'), mono: true },
				{ key: 'snooping', label: _('IGMP Snooping') },
				{ key: 'toggle', label: _('Toggle') }
			], rows)]);
		}

		function hydrateDraft() {
			var msd = (lastData && lastData.msd) || {};
			var g = msd.global || {};
			var up = msd.uplink || {};
			draft.mode = g.mode || 'off';
			draft.enabled = !!g.enabled && draft.mode !== 'off';
			draft.iface = up.iface || 'iptv';
			draft.mcast_iface = up.mcast_iface || 'iptv_mcast';
			draft.service_vlan = g.service_vlan || '';
			draft.mcast_vlan = g.mcast_vlan || '';
			draft.service_port = g.service_port || '';
			draft.mcast_port = g.mcast_port || '';
			draft.ip4table = up.ip4table != null ? up.ip4table : 108;
			draft.sync_opt121_main = up.sync_opt121_main !== false;
			draft.anti_mac_flap = up.anti_mac_flap !== false;
			draft.static_fdb_mac = up.static_fdb_mac || '';
			draft.omcproxy_enabled = !!up.omcproxy_enabled;
			draft.dhcp_opt60 = up.dhcp_opt60 || '';
			draft.dhcp_opt61 = up.dhcp_opt61 || '';
			draft.dhcp_opt121 = up.dhcp_opt121 !== false;
			draft.dhcp_opt249 = up.dhcp_opt249 !== false;
			syncInputsFromDraft();
			formLoaded = true;
		}

		function refreshLiveContainers() {
			dom.content(alertHost, lastData ? [] : [ahui.notice(_('Failed to read IPTV status. Retrying automatically.'), 'warn')]);
			renderHeader();
			renderKpis();
			renderTopology();
			renderEngines();
			renderGuard();
			renderDhcp();
			renderBridges();
		}

		function refreshLive() {
			if (pending) return pending;
			refreshBtn.disabled = true;
			pending = callSafe(callOverview).then(function(res) {
				if (res && !res.__rpcError) {
					ahui.cacheSet(IPTV_OV_CACHE_KEY, res);
					lastData = res;
					lastUpdated = new Date();
					if (!formLoaded) {
						hydrateDraft();
						renderControls();
					}
				}
				refreshLiveContainers();
			}).finally(function() {
				pending = null;
				refreshBtn.disabled = false;
			});
			return pending;
		}

		/* Wire instant live topology preview on text/number edits */
		[inIface, inMcastIface, inSvcVlan, inMcastVlan, inSvcPort, inMcastPort, inTable, inStaticFdb, inOpt60, inOpt61].forEach(function(inp) {
			inp.addEventListener('input', function() {
				readInputsIntoDraft();
				renderTopology();
			});
		});

		refreshBtn.addEventListener('click', refreshLive);

		saveBtn.addEventListener('click', function() {
			readInputsIntoDraft();
			var modeToSave = draft.enabled ? (draft.mode === 'off' ? 'routed' : draft.mode) : 'off';
			saveBtn.disabled = true;
			dom.content(formMsg, [ahui.pill(_('Applying'), '')]);
			callSafe(function() {
				return callSetFusionConfig(
					modeToSave === 'off' ? 0 : 1,
					modeToSave,
					draft.service_vlan,
					draft.mcast_vlan,
					draft.service_port,
					draft.mcast_port,
					draft.iface || 'iptv',
					draft.mcast_iface,
					draft.ip4table,
					draft.sync_opt121_main ? 1 : 0,
					draft.anti_mac_flap ? 1 : 0,
					draft.static_fdb_mac,
					draft.omcproxy_enabled ? 1 : 0,
					draft.dhcp_opt60,
					draft.dhcp_opt61,
					draft.dhcp_opt121 ? 1 : 0,
					draft.dhcp_opt249 ? 1 : 0
				);
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					dom.content(formMsg, [ahui.pill(_('Saved and applied'), 'ok')]);
					ui.addNotification(null, E('p', _('IPTV topology configuration saved and applied.')), 'info');
					formLoaded = false;
					refreshLive();
				}
				else {
					dom.content(formMsg, [ahui.pill(_('Failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err')]);
				}
			});
		});

		if (lastData)
			hydrateDraft();
		renderControls();
		refreshLiveContainers();
		if (fromCache)
			refreshLive();
		poll.add(function() {
			if (typeof document !== 'undefined' && document.hidden)
				return;
			return refreshLive();
		}, 5);
		ahui.onVisible(function() { refreshLive(); });

		return ahui.page([
			headerHost,
			alertHost,
			kpiHost,
			ahui.card(_('Live Data-Plane Topology'), [
				topoHost,
				E('div', { 'class': 'ah-field-help' }, _('Updates immediately as you change mode, VLANs, ports, or toggles below before saving.'))
			], {
				icon: 'network',
				actions: [
					navLink(_('Unicast Proxy'), 'admin/onu/iptv/proxy', 'globe'),
					navLink(_('M2U Offload'), 'admin/onu/iptv/m2u', 'cpu')
				]
			}),
			ahui.card(_('Operating Mode & Quick Presets'), [
				enableSwitchHost,
				modeGridHost,
				presetHost
			], { icon: 'layers' }),
			ahui.card(_('VLANs, DHCP Options & Guard Controls'), [
				togglesHost,
				E('div', { 'class': 'ah-form-grid ah-form-grid-3' }, [
					ahui.field(_('Uplink L3 interface'), inIface),
					ahui.field(_('Multicast interface'), inMcastIface),
					ahui.field(_('Service VLAN ID'), inSvcVlan),
					ahui.field(_('Multicast VLAN ID'), inMcastVlan),
					ahui.field(_('Isolated route table ID'), inTable),
					ahui.field(_('Service bridge port'), inSvcPort),
					ahui.field(_('Multicast bridge port'), inMcastPort),
					ahui.field(_('DHCP Option 60 (Vendor)'), inOpt60),
					ahui.field(_('DHCP Option 61 (Client ID)'), inOpt61)
				]),
				ahui.field(_('Static FDB MAC (optional)'), inStaticFdb, _('Pins service MAC on the service port to prevent Error-1302 flapping.')),
				E('div', { 'class': 'ah-row' }, [saveBtn, formMsg])
			], { icon: 'shield' }),
			E('div', { 'class': 'ah-grid ah-grid-2' }, [
				ahui.card(_('Live Bridge Port Guard'), guardHost, { icon: 'lock' }),
				ahui.card(_('Engine Availability'), engineHost, { icon: 'server' })
			]),
			E('div', { 'class': 'ah-grid ah-grid-2' }, [
				ahui.card(_('DHCP Lease and Option 121 Routes'), dhcpHost, { icon: 'network' }),
				ahui.card(_('Bridge IGMP Snooping'), [
					ahui.notice(_('Keep br-lan IGMP snooping disabled (0) so mDNS and HomeKit discovery remain intact. Enable only on dedicated IPTV bridges.'), '', { icon: 'alert' }),
					bridgesHost,
					bridgesMsg
				], { icon: 'layers' })
			])
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
