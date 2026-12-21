// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha IPTV — NPU 0-CPU M2U Offload:
//   - Live 4s poll.add KPIs (Hart 6 Role, Heartbeat Delta, Active Groups, Joiner Status)
//   - Toggle switch enable/disable, inline Add Multicast Group bar, one-click Delete
//   - Read-only OpenNPU M2U hart status with direct link to OpenNPU management, FE dataplane health, and IFC activity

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

var callSetM2uConfig = rpc.declare({
	object: 'luci.airoha-iptv',
	method: 'setM2uConfig',
	params: ['enabled', 'ifname', 'rejoin_sec', 'groups']
});

var ROLE_LABELS = [
	_('Off'),
	_('Supervisor'),
	_('Wi-Fi RX / WED'),
	_('Wi-Fi TX + CoDel'),
	_('xPON DBA / OAM'),
	_('Tunnel / IPv6'),
	_('IPTV M2U / FQ-CoDel'),
	_('SQM'),
	_('TR-471 / custom')
];

function isNum(v) { return typeof v === 'number' && isFinite(v); }
function fmtInt(v) { return isNum(v) ? Math.round(v).toLocaleString() : '-'; }

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function validMcastIpv4(s) {
	if (!/^([0-9]{1,3}\.){3}[0-9]{1,3}$/.test(s)) return false;
	var p = s.split('.').map(Number);
	if (p[0] < 224 || p[0] > 239 || p[1] > 255 || p[2] > 255 || p[3] > 255) return false;
	if (p[0] === 224 && p[1] === 0 && p[2] === 0) return false;
	return true;
}

return view.extend({
	load: function() {
		return callSafe(callOverview);
	},

	render: function(initial) {
		var lastData = (initial && !initial.__rpcError) ? initial : null;
		var prevHb = null;
		var lastHbDelta = null;
		var joinerLoaded = false;
		var joinEnabled = false;
		var groupList = [];
		var pending = null;
		var busy = false;
		var lastUpdated = lastData ? new Date() : null;

		var headerHost = E('div', {});
		var alertHost = E('div', {});
		var kpiHost = E('div', {});
		var joinSwitchHost = E('div', {});
		var groupTableHost = E('div', {});
		var feHost = E('div', {});
		var ifcHost = E('div', {});
		var joinerMsg = E('span', { 'class': 'ah-row' });
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);

		var refreshBtn = ahui.button(_('Refresh'), { icon: 'refresh', small: true });
		var openNpuLink = E('a', {
			href: L.url('admin/network/airoha_accel/npu'),
			'class': 'ah-btn ah-btn-sm'
		}, [_('Configure OpenNPU ↗')]);
		var addGroupBtn = ahui.button(_('Add Group'), { kind: 'primary', icon: 'plus', disabled: !L.hasViewPermission() });
		var joinSaveBtn = ahui.button(_('Save interface & interval'), { icon: 'check', small: true, disabled: !L.hasViewPermission() });

		var inJoinIf = E('input', { type: 'text', placeholder: _('default multicast IF') });
		var inJoinRejoin = E('input', { type: 'number', min: '0', max: '3600', value: '60' });
		var inNewGroup = E('input', { type: 'text', 'class': 'ah-mono', placeholder: '239.45.3.1' });

		function persistJoiner(nextEnabled, nextGroups, successMsg, onRollback) {
			if (busy) return;
			busy = true;
			dom.content(joinerMsg, [ahui.pill(_('Applying'), '')]);
			callSafe(function() {
				return callSetM2uConfig(
					nextEnabled ? 1 : 0,
					inJoinIf.value.trim(),
					parseInt(inJoinRejoin.value, 10) || 60,
					nextGroups
				);
			}).then(function(r) {
				busy = false;
				if (r && r.ok) {
					joinEnabled = nextEnabled;
					groupList = nextGroups.slice();
					dom.content(joinerMsg, [ahui.pill(successMsg || _('Saved %d groups').format(r.count || groupList.length), 'ok')]);
					renderJoinerSwitch();
					renderGroupTable();
					refreshLive();
				}
				else {
					if (onRollback) onRollback();
					dom.content(joinerMsg, [ahui.pill(_('Failed') + ': ' + (r && r.error ? r.error : _('no response')), 'err')]);
					renderJoinerSwitch();
					renderGroupTable();
				}
			});
		}

		function renderJoinerSwitch() {
			dom.content(joinSwitchHost, [
				ahui.toggleSwitch(joinEnabled, function(checked) {
					var prev = joinEnabled;
					joinEnabled = checked;
					persistJoiner(checked, groupList, checked ? _('Group keeper enabled') : _('Group keeper disabled'), function() {
						joinEnabled = prev;
					});
				}, {
					label: _('Enable Multicast Group Keeper (airoha-iptv-m2u-joiner)'),
					disabled: !L.hasViewPermission()
				})
			]);
		}

		function renderGroupTable() {
			var rows = groupList.map(function(g, idx) {
				return {
					idx: String(idx + 1),
					group: g,
					action: ahui.button(_('Delete'), {
						kind: 'danger',
						small: true,
						icon: 'trash',
						disabled: !L.hasViewPermission(),
						onClick: function() {
							var prev = groupList.slice();
							var next = groupList.slice();
							next.splice(idx, 1);
							groupList = next;
							renderGroupTable();
							persistJoiner(joinEnabled, next, _('Removed %s').format(g), function() {
								groupList = prev;
							});
						}
					})
				};
			});

			dom.content(groupTableHost, [ahui.table([
				{ key: 'idx', label: '#', numeric: true },
				{ key: 'group', label: _('IPv4 Multicast Group'), mono: true },
				{ key: 'action', label: _('Action') }
			], rows, { emptyText: _('No multicast groups configured.') })]);
		}

		function renderLive() {
			var res = lastData || {};
			var eng = (res.engines && res.engines['airoha-iptv-m2u-joiner']) || {};
			var harts = (res.harts && res.harts.ok && Array.isArray(res.harts.data)) ? res.harts.data : null;

			updatedBadge.textContent = lastUpdated
				? _('Updated %s · 4s refresh').format(lastUpdated.toLocaleTimeString())
				: _('Awaiting initial read');

			dom.content(headerHost, [ahui.header(_('M2U Offload'), {
				icon: 'cpu',
				subtitle: _('OpenNPU multicast-to-unicast offload, IGMP group keeper, and FE dataplane health.'),
				badges: [
					ahui.pill(res.has_npu === false ? _('PPE standalone') : _('OpenNPU'), res.has_npu === false ? '' : 'accent', { dot: false }),
					ahui.pill(eng.running ? _('Joiner running') : _('Joiner stopped'), eng.running ? 'ok' : '')
				],
				actions: [updatedBadge, openNpuLink, refreshBtn]
			})]);

			var alerts = [];
			if (!lastData)
				alerts.push(ahui.notice(_('Failed to read M2U status. Retrying automatically.'), 'warn'));
			else if (!res.cli)
				alerts.push(ahui.notice(_('airoha-soc-ctl is not installed. NPU and FE telemetry is unavailable.'), 'err'));
			else if (res.has_npu === false)
				alerts.push(ahui.notice(_('This board operates in PPE standalone mode without NPU harts. The group keeper can still hold IGMP memberships.'), ''));
			dom.content(alertHost, alerts);

			/* Find any hart dynamically assigned to role 6 (IPTV M2U) */
			var m2uHart = null;
			if (harts && harts.length) {
				m2uHart = harts.find(function(r) { return r.role === 6; }) || null;
			}
			var hbVal = (m2uHart && isNum(m2uHart.heartbeat)) ? m2uHart.heartbeat : null;
			if (hbVal != null) {
				if (prevHb != null)
					lastHbDelta = hbVal - prevHb;
				prevHb = hbVal;
			}

			var roleText = m2uHart
				? ('Hart ' + m2uHart.hart)
				: (res.has_npu === false ? _('PPE Standalone') : _('Unassigned'));

			dom.content(kpiHost, [ahui.kpiGrid([
				ahui.kpiCard({
					label: _('M2U Offload Hart'),
					value: roleText,
					badge: m2uHart ? ahui.pill(m2uHart.online ? _('Online') : _('Offline'), m2uHart.online ? 'ok' : 'err') : ahui.pill(_('Not Assigned'), ''),
					icon: 'cpu',
					sub: m2uHart
						? (((m2uHart.role != null && ROLE_LABELS[m2uHart.role]) ? ROLE_LABELS[m2uHart.role] : 'role 6') + ' · ' + _('Faults') + ': ' + fmtInt(m2uHart.faults))
						: _('Assign IPTV M2U (role 6) in OpenNPU')
				}),
				ahui.kpiCard({
					label: _('Heartbeat Delta'),
					value: lastHbDelta != null ? ((lastHbDelta > 0 ? '+' : '') + fmtInt(lastHbDelta)) : '-',
					badge: lastHbDelta != null ? ahui.pill(lastHbDelta > 0 ? _('Alive') : _('Stalled'), lastHbDelta > 0 ? 'ok' : 'warn') : '',
					icon: 'activity',
					sub: hbVal != null ? (_('Raw tick') + ': ' + fmtInt(hbVal)) : _('No heartbeat reading')
				}),
				ahui.kpiCard({
					label: _('Active Groups'),
					value: groupList.length + ' / 32',
					badge: ahui.pill(joinEnabled ? _('Enabled') : _('Off'), joinEnabled ? 'ok' : ''),
					icon: 'radio',
					sub: _('Configured IPv4 multicast groups')
				}),
				ahui.kpiCard({
					label: _('Joiner Status'),
					value: eng.running ? _('Running') : _('Stopped'),
					badge: ahui.pill(eng.installed ? _('Installed') : _('Missing'), eng.installed ? 'ok' : 'warn'),
					icon: 'server',
					sub: 'airoha-iptv-m2u-joiner'
				})
			], 4)]);

			var fe = (res.fe && res.fe.ok && res.fe.data) ? res.fe.data : null;
			dom.content(feHost, [ahui.kpiGrid([
				ahui.kpiCard({ label: _('P2 IQ Count'), value: fe ? fmtInt(fe.p2_iq_pcnt) : '-', sub: fe ? (_('Total IQ') + ': ' + fmtInt(fe.total_iq_pcnt)) : '-' }),
				ahui.kpiCard({ label: _('GDMA2 RX Good'), value: fe ? fmtInt(fe.gdma2_rx_ok) : '-', icon: 'check' }),
				ahui.kpiCard({
					label: _('GDMA2 RX Dropped'),
					value: fe ? fmtInt(fe.gdma2_rx_drop) : '-',
					badge: (fe && isNum(fe.gdma2_rx_drop)) ? ahui.pill(fe.gdma2_rx_drop > 0 ? _('Drops') : _('Clean'), fe.gdma2_rx_drop > 0 ? 'err' : 'ok') : ''
				}),
				ahui.kpiCard({ label: _('QDMA0 / QDMA1 Free'), value: fe ? (fmtInt(fe.qdma0_free_dscp) + ' / ' + fmtInt(fe.qdma1_free_dscp)) : '-', icon: 'layers' })
			], 4)]);

			var ifc = (res.ifc && res.ifc.ok && Array.isArray(res.ifc.data)) ? res.ifc.data : [];
			var top = ifc.filter(function(r) { return isNum(r.hits) && r.hits > 0; });
			top.sort(function(a, b) { return (b.hits || 0) - (a.hits || 0); });
			dom.content(ifcHost, [ahui.table([
				{ key: 'slot', label: _('Slot'), numeric: true },
				{ key: 'hits', label: _('Hits'), numeric: true },
				{ key: 'packets', label: _('Packets'), numeric: true },
				{ key: 'bytes', label: _('Bytes'), numeric: true }
			], top.slice(0, 8).map(function(t) {
				return {
					slot: String(t.slot),
					hits: fmtInt(t.hits),
					packets: fmtInt(t.packets),
					bytes: isNum(t.bytes) ? ahui.fmtBytes(t.bytes) : '-'
				};
			}), { emptyText: _('No active IFC classifier slots reported.') })]);
		}

		function hydrateJoiner() {
			var m2uCfg = (lastData && lastData.msd && lastData.msd.m2u) || {};
			joinEnabled = !!m2uCfg.enabled;
			inJoinIf.value = m2uCfg.ifname || '';
			inJoinRejoin.value = String(m2uCfg.rejoin_sec != null ? m2uCfg.rejoin_sec : 60);
			groupList = Array.isArray(m2uCfg.groups) ? m2uCfg.groups.slice() : [];
			joinerLoaded = true;
			renderJoinerSwitch();
			renderGroupTable();
		}

		function refreshLive() {
			if (pending) return pending;
			refreshBtn.disabled = true;
			pending = callSafe(callOverview).then(function(res) {
				if (res && !res.__rpcError) {
					lastData = res;
					lastUpdated = new Date();
					if (!joinerLoaded)
						hydrateJoiner();
				}
				renderLive();
			}).finally(function() {
				pending = null;
				refreshBtn.disabled = false;
			});
			return pending;
		}

		refreshBtn.addEventListener('click', refreshLive);

		addGroupBtn.addEventListener('click', function() {
			var g = inNewGroup.value.trim();
			if (!validMcastIpv4(g)) {
				dom.content(joinerMsg, [ahui.pill(_('Enter a valid IPv4 multicast address (224.0.1.0 - 239.255.255.255)'), 'err')]);
				return;
			}
			if (groupList.indexOf(g) !== -1) {
				dom.content(joinerMsg, [ahui.pill(_('Group already in list'), 'warn')]);
				return;
			}
			if (groupList.length >= 32) {
				dom.content(joinerMsg, [ahui.pill(_('Maximum 32 multicast groups reached'), 'warn')]);
				return;
			}
			var prev = groupList.slice();
			var next = groupList.slice();
			next.push(g);
			groupList = next;
			inNewGroup.value = '';
			renderGroupTable();
			persistJoiner(joinEnabled, next, _('Added %s').format(g), function() {
				groupList = prev;
			});
		});

		inNewGroup.addEventListener('keydown', function(ev) {
			if (ev.key === 'Enter') {
				ev.preventDefault();
				addGroupBtn.click();
			}
		});

		joinSaveBtn.addEventListener('click', function() {
			persistJoiner(joinEnabled, groupList, _('Group keeper settings saved'));
		});

		if (lastData)
			hydrateJoiner();
		else {
			renderJoinerSwitch();
			renderGroupTable();
		}
		renderLive();
		poll.add(refreshLive, 4);

		return ahui.page([
			headerHost,
			alertHost,
			kpiHost,
			ahui.card(_('Multicast Group Keeper'), [
				joinSwitchHost,
				E('div', { 'class': 'ah-row', style: 'align-items:flex-end;gap:12px;flex-wrap:wrap' }, [
					E('div', { style: 'flex:1 1 220px;min-width:200px' }, [ahui.field(_('Add IPv4 multicast group'), inNewGroup)]),
					addGroupBtn
				]),
				groupTableHost,
				E('div', { 'class': 'ah-form-grid', style: 'padding-top:8px;border-top:1px solid var(--ah-line)' }, [
					ahui.field(_('Uplink interface'), inJoinIf),
					ahui.field(_('Rejoin interval (s)'), inJoinRejoin)
				]),
				E('div', { 'class': 'ah-row' }, [joinSaveBtn, joinerMsg])
			], { icon: 'radio', subtitle: 'airoha-iptv-m2u-joiner · Max 32 IPv4 multicast groups' }),
			ahui.card(_('FE Dataplane Health'), feHost, { icon: 'activity', compact: true }),
			ahui.card(_('IFC Classifier Activity'), ifcHost, { icon: 'chart' })
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
