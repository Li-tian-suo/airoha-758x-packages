// SPDX-License-Identifier: GPL-2.0-only
// Airoha OpenNPU RV32 8-hart coprocessor dashboard: 3s live polling, datapath
// pipeline, offload role toggle strip, 4x2 hart telemetry grid with modal
// confirmations, and collapsible mailbox diagnostics.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require ui';
'require airoha-ui.ui as ahui';

var callOverview = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'overview',
	params: []
});

var callSetRole = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'setRole',
	params: ['hart', 'role']
});

var callResetHart = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'resetHart',
	params: ['hart']
});

var callSetPower = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'setPower',
	params: ['hart', 'on']
});

var callDpiSelftest = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'dpiSelftest',
	params: []
});

var callSetSched = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'setSched',
	params: ['mode', 'bg_budget_us', 'hot_thresh_x10', 'worker_mask']
});

var callSchedPing = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'schedPing',
	params: ['prio']
});

var callTcnSelftest = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'tcnSelftest',
	params: []
});

var callTcnReset = rpc.declare({
	object: 'luci.airoha-npu',
	method: 'tcnReset',
	params: []
});

var ROLE_LABELS = [
	_('Off'),
	_('Supervisor'),
	_('Wi-Fi RX / WED'),
	_('Wi-Fi TX + CoDel'),
	_('xPON DBA'),
	_('Tunnel Encap'),
	_('IPTV M2U'),
	_('SQM Uplink'),
	_('TR-471 Speedtest'),
	_('DPI & Audit'),
	_('SQM Downlink'),
	_('Tunnel Decap')
];

var OFFLOAD_FEATURES = [
	{ id: 'dpi', role: 9, defaultHart: 1, label: _('DPI & Audit'), desc: _('L7 SNI, HTTP, P2P classification and audit aggregation') },
	{ id: 'tunnel_decap', role: 11, defaultHart: 2, label: _('Tunnel Decap'), desc: _('VXLAN, SRv6, and MAP-T decapsulation') },
	{ id: 'sqm_dl', role: 10, defaultHart: 3, label: _('SQM Downlink'), desc: _('LAN FQ-CoDel active queue shaping offload') },
	{ id: 'dba', role: 4, defaultHart: 4, label: _('xPON DBA'), desc: _('Dynamic bandwidth allocation and OAM') },
	{ id: 'tunnel_encap', role: 5, defaultHart: 5, label: _('Tunnel Encap'), desc: _('VXLAN, SRv6, and MAP-T encapsulation') },
	{ id: 'm2u', role: 6, defaultHart: 6, label: _('IPTV M2U'), desc: _('Multicast-to-unicast replication offload') },
	{ id: 'sqm_ul', role: 7, defaultHart: 7, label: _('SQM Uplink'), desc: _('WAN FQ-CoDel active queue shaping offload') },
	{ id: 'wfo', role: 2, defaultHart: 2, label: _('Wi-Fi WFO'), desc: _('Wi-Fi hardware offload RX / WED path'), needsWifi: true }
];

var READY_MAGIC = 0x4F4E5055;

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function (err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function roleLabel(role) {
	return (role != null && ROLE_LABELS[role]) ? ROLE_LABELS[role] : _('Unknown');
}

function boxErrorText(box) {
	if (box && box.__rpcError)
		return _('RPC request failed') + (box.__rpcError ? ': ' + box.__rpcError : '');
	if (box && box.error)
		return box.error;
	return _('no data');
}

function fmtCount(v) {
	return isNum(v) ? ahui.fmtNum(v) : '-';
}

function readUtilPct(rec) {
	if (!rec || rec.online !== true || rec.clock_on === false)
		return null;
	if (isNum(rec.util_pct))
		return Math.max(0, Math.min(100, rec.util_pct));
	if (isNum(rec.busy_pct_x10))
		return Math.max(0, Math.min(100, rec.busy_pct_x10 / 10));
	return null;
}

function formatAppDetail(a) {
	if (!a) return '-';
	var app = a.app || a.role_name || '';
	var role = a.role;
	if (role === 9 || app === 'dpi') {
		return _('SNI %s · HTTP %s · P2P %s · Rules %s · Audit %s/%s').format(
			fmtCount(a.aux0), fmtCount(a.aux1), fmtCount(a.aux2),
			fmtCount(a.aux3), fmtCount(a.aux4), fmtCount(a.aux5)
		);
	}
	if (role === 7 || role === 10 || app === 'sqm_ul' || app === 'sqm_dl') {
		var dir = (a.aux3 === 1 || role === 10 || app === 'sqm_dl') ? _('DL') : _('UL');
		return _('%s · Qlen %s · Flows %s · AQM %s · Ring %s · Deq %s').format(
			dir, fmtCount(a.aux0), fmtCount(a.aux2), fmtCount(a.aux1),
			fmtCount(a.aux5), fmtCount(a.aux4)
		);
	}
	if (role === 5 || role === 11 || app === 'tunnel_encap' || app === 'tunnel_decap') {
		var tdir = (a.aux5 === 1 || role === 11 || app === 'tunnel_decap') ? _('Decap') : _('Encap');
		return _('%s · Enc %s · Dec %s · Err(MTU %s / Fmt %s / Room %s)').format(
			tdir, fmtCount(a.aux0), fmtCount(a.aux1),
			fmtCount(a.aux2), fmtCount(a.aux3), fmtCount(a.aux4)
		);
	}
	if (role === 6 || app === 'm2u') {
		return _('%s · Seq %s').format(
			a.aux0 ? _('Enabled') : _('Standby'), fmtCount(a.aux1)
		);
	}
	if (role === 4 || app === 'dba') {
		return _('Demand %s · Grant %s · LMG Free %s').format(
			fmtCount(a.aux0), fmtCount(a.aux1), fmtCount(a.aux2)
		);
	}
	return app || '-';
}

function formatChipName(caps) {
	if (!caps || typeof caps !== 'object')
		return '';
	if (caps.chip_name != null && String(caps.chip_name).trim() !== '')
		return String(caps.chip_name).trim();
	var raw = caps.chip;
	if (raw == null)
		return '';
	var s = String(raw).trim();
	var num = /^\d+$/.test(s) ? parseInt(s, 10) : (/^0x[0-9a-f]+$/i.test(s) ? parseInt(s, 16) : NaN);
	if (num === 14 || num === 0x7581)
		return 'AN7581';
	if (num === 0x7583)
		return 'AN7583';
	if (num === 0x7552)
		return 'AN7552';
	return s;
}

function classifyDpiSelftest(data) {
	if (!data || typeof data !== 'object')
		return null;
	var detail = data.selftest_detail != null ? String(data.selftest_detail).trim() : '';
	var passed = data.selftest_passed != null ? data.selftest_passed
		: (data.selftest_pass != null ? data.selftest_pass
		: (data.selftest_ok != null ? data.selftest_ok : null));
	if (passed != null) {
		var ps = String(passed).trim();
		if (passed === 1 || passed === true || /^(pass|passed|ok|true|1)$/i.test(ps))
			return { status: 'pass', tone: 'ok', label: _('PASS'), raw: ps };
		if (passed === 0 || passed === false || /^(fail|failed|err|error|false|0)$/i.test(ps)) {
			if (detail.toLowerCase() === 'not_run')
				return { status: 'not_run', tone: '', label: _('Not Run'), raw: 'not_run' };
			return { status: 'fail', tone: 'err', label: _('FAIL'), raw: ps };
		}
	}
	if (detail.toLowerCase() === 'not_run')
		return { status: 'not_run', tone: '', label: _('Not Run'), raw: 'not_run' };
	var raw = data.selftest_result != null ? data.selftest_result
		: (data.selftest != null ? data.selftest
		: (data.last_result != null ? data.last_result : null));
	if (raw == null)
		return null;
	var s = String(raw).trim();
	if (raw === 1 || raw === true || /^(pass|passed|ok|true|1)$/i.test(s))
		return { status: 'pass', tone: 'ok', label: _('PASS'), raw: s };
	if (raw === 0 || raw === false || /^(fail|failed|err|error|false|0)$/i.test(s))
		return { status: 'fail', tone: 'err', label: _('FAIL'), raw: s };
	if (s.toLowerCase() === 'not_run')
		return { status: 'not_run', tone: '', label: _('Not Run'), raw: s };
	return { status: 'other', tone: 'warn', label: s.toUpperCase(), raw: s };
}

function formatDpiOffloadDetail(data) {
	if (!data || typeof data !== 'object')
		return '';
	if (data.selftest_detail != null && String(data.selftest_detail).trim() !== '')
		return String(data.selftest_detail).trim();
	var keys = Object.keys(data);
	var parts = [];
	for (var i = 0; i < keys.length && parts.length < 8; i++) {
		var k = keys[i];
		parts.push(k + '=' + String(data[k]));
	}
	return parts.join(' · ');
}

function parseMaskInt(v) {
	if (isNum(v))
		return Math.max(0, Math.floor(v));
	if (typeof v === 'string') {
		var s = v.trim();
		if (/^0x[0-9a-f]+$/i.test(s))
			return parseInt(s, 16);
		if (/^\d+$/.test(s))
			return parseInt(s, 10);
	}
	return 0;
}

function formatRoleMask(mask) {
	var m = parseMaskInt(mask);
	if (!m)
		return _('Off');
	var names = [];
	for (var r = 1; r < ROLE_LABELS.length; r++) {
		if (m & (1 << r))
			names.push(ROLE_LABELS[r]);
	}
	return names.length ? names.join(' + ') : ('0x' + m.toString(16));
}

return view.extend({
	render: function () {
		ahui.loadCss();

		var cards = {};
		var lastKey = '';
		var lastRes = null;
		var lastHarts = [];
		var prevHartHb = {};
		var hartUnchanged = {};
		var hartUtilHistory = {};
		var wifiProfile = null;
		var lastCaps = null;
		var lastMagic = null;
		var lastAppStats = [];
		var lastDpiOffload = null;
		var lastSched = null;
		var lastTcn = null;
		var selftestBusy = false;
		var selftestOutcome = null;
		var schedBusy = false;
		var tcnBusy = false;

		var headerSlot = E('div', {});
		var alertSlot = E('div', { 'class': 'ah-stack' });
		var msgSlot = E('div', {});
		var topoSlot = E('div', {});
		var kpiSlot = E('div', {});
		var featSlot = E('div', {});
		var grid = E('div', { 'class': 'ah-grid ah-grid-4' });
		var schedSlot = E('div', {});
		var tcnSlot = E('div', {});
		var appStatsSlot = E('div', {});
		var diagSlot = E('div', {});

		function showGlobalMsg(text, tone) {
			dom.content(msgSlot, text ? ahui.notice(text, tone) : '');
		}

		function confirmModal(title, desc, confirmLabel, kind, onConfirm) {
			var okBtn = ahui.button(confirmLabel, {
				kind: kind || 'danger',
				onClick: function () {
					ui.hideModal();
					onConfirm();
				}
			});
			ui.showModal(title, [
				E('div', { 'class': 'ah-modal-body ah-page', style: 'padding:0;gap:12px' }, [
					E('p', { style: 'margin:0;font-size:13px;color:var(--ah-text-2)' }, desc),
					E('div', { 'class': 'ah-modal-actions' }, [
						ahui.button(_('Cancel'), { onClick: ui.hideModal }),
						okBtn
					])
				])
			]);
		}

		function setBusy(st, busy) {
			st.busy = busy;
			st.applyBtn.disabled = busy;
			st.resetBtn.disabled = busy;
			st.testBtn.disabled = busy;
			st.select.disabled = busy;
			st.powerBtn.disabled = busy || !st.lastRec || typeof st.lastRec.clock_on !== 'boolean';
		}

		function setCardMsg(st, text, tone) {
			if (!text) {
				st.msg.textContent = '';
				st.msg.style.display = 'none';
				return;
			}
			st.msg.style.display = 'block';
			st.msg.textContent = text;
			st.msg.style.color = tone === 'ok' ? 'var(--ah-ok)' : (tone === 'err' ? 'var(--ah-err)' : 'var(--ah-text-3)');
		}

		var sleepBtn = ahui.button(_('Sleep Idle Harts'), {
			icon: 'power',
			onClick: function () {
				var targets = [];
				Object.keys(cards).forEach(function (id) {
					var st = cards[id];
					if (st.lastRec && st.lastRec.role === 0 && st.lastRec.clock_on === true)
						targets.push(st);
				});
				if (!targets.length) {
					showGlobalMsg(_('No idle hart has its clock powered on.'), '');
					return;
				}
				confirmModal(
					_('Sleep Idle Harts'),
					_('Power off %d idle hart(s) now?').format(targets.length),
					_('Power Off'),
					'danger',
					function () {
						sleepBtn.disabled = true;
						showGlobalMsg(_('Powering off idle harts'), '');
						var failed = [];
						var chain = Promise.resolve();
						targets.forEach(function (st) {
							chain = chain.then(function () {
								return callSafe(function () { return callSetPower(st.hart, 0); }).then(function (r) {
									if (!r || !r.ok) failed.push(st.hart);
								});
							});
						});
						chain.then(function () {
							sleepBtn.disabled = false;
							if (failed.length)
								showGlobalMsg(_('Some harts could not be powered off') + ': ' + failed.join(', '), 'err');
							else
								showGlobalMsg(_('Idle harts powered off'), 'ok');
							refresh();
						});
					}
				);
			}
		});

		function renderHeader(onlineCount, totalCount) {
			var magicOk = isNum(lastMagic) && lastMagic === READY_MAGIC;
			var fwText = isNum(lastMagic)
				? ('FW 0x' + lastMagic.toString(16).toUpperCase())
				: _('FW Offline');
			var badges = [
				ahui.pill(fwText, magicOk ? 'accent' : (isNum(lastMagic) ? 'warn' : '')),
				ahui.pill(
					_('Active Harts') + ' ' + onlineCount + ' / ' + totalCount,
					onlineCount > 0 ? 'ok' : (totalCount > 0 ? 'warn' : '')
				)
			];
			var chipLabel = formatChipName(lastCaps);
			var sub = chipLabel
				? (chipLabel + (lastCaps.revision != null ? ' rev ' + lastCaps.revision : '') + ' OpenNPU RV32 Coprocessor Cluster')
				: _('OpenNPU RV32 Coprocessor Cluster');

			dom.content(headerSlot, ahui.header(_('NPU Coprocessor'), {
				icon: 'cpu',
				subtitle: sub,
				badges: badges,
				actions: [
					sleepBtn,
					ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })
				]
			}));
		}

		function updateWatchdog(rec) {
			var id = rec.hart;
			var hb = isNum(rec.heartbeat) ? rec.heartbeat : null;
			if (rec.online !== true || rec.clock_on === false || hb == null) {
				prevHartHb[id] = null;
				hartUnchanged[id] = 0;
				return 'off';
			}
			var prev = prevHartHb[id];
			if (prev == null || hb !== prev) {
				hartUnchanged[id] = 0;
			} else {
				hartUnchanged[id] = (hartUnchanged[id] || 0) + 1;
			}
			prevHartHb[id] = hb;
			return hartUnchanged[id] >= 2 ? 'stall' : 'ok';
		}

		function renderTopology(onlineCount, totalSlots, avgUtilText, totalTimeouts) {
			var ppePresent = !(lastCaps && lastCaps.ppe2 === false);
			var magicOk = isNum(lastMagic) && lastMagic === READY_MAGIC;
			var timeoutText = totalTimeouts != null ? ahui.fmtNum(totalTimeouts) : '-';
			var qdmaTone = !magicOk ? '' : (totalTimeouts > 0 ? 'warn' : 'ok');
			dom.content(topoSlot, ahui.card(_('OpenNPU Datapath Pipeline'), [
				ahui.topologyFlow([
					{
						title: _('GDM / xPON'),
						value: _('MAC Ingress'),
						sub: _('Optical and Ethernet frames'),
						tone: 'ok',
						active: true
					},
					{
						title: _('FE / PPE2'),
						value: ppePresent ? _('16K SRAM') : _('SW Path'),
						sub: _('Hardware flow classification'),
						tone: ppePresent ? 'ok' : 'warn',
						active: ppePresent
					},
					{
						title: _('OpenNPU Cluster'),
						value: onlineCount + ' / ' + totalSlots + ' ' + _('Harts'),
						sub: magicOk ? _('FW 0x4F4E5055 ready') : _('Awaiting firmware ready'),
						tone: onlineCount > 0 ? 'accent' : 'warn',
						active: onlineCount > 0
					},
					{
						title: _('QDMA / Host'),
						value: _('Load %s').format(avgUtilText),
						sub: _('Timeouts %s · 256×256 ring').format(timeoutText),
						tone: qdmaTone,
						active: magicOk
					}
				])
			], { compact: true, icon: 'layers' }));
		}

		function renderFeatureStrip(list) {
			var visibleFeatures = OFFLOAD_FEATURES.filter(function (f) {
				return !f.needsWifi || (wifiProfile != null && wifiProfile > 0);
			});
			var featCards = visibleFeatures.map(function (f) {
				var matched = null;
				for (var i = 0; i < list.length; i++) {
					if (list[i].role === f.role) {
						matched = list[i];
						break;
					}
				}
				var isOn = !!matched;
				var wifiBlocked = !!f.needsWifi && (wifiProfile == null || wifiProfile === 0);
				var targetHart = matched ? matched.hart : f.defaultHart;

				var sw = ahui.toggleSwitch(isOn, function (nextOn) {
					var nextRole = nextOn ? f.role : 0;
					showGlobalMsg(_('Applying role') + ' (' + f.label + ' → Hart ' + targetHart + ')', '');
					callSafe(function () {
						return callSetRole(targetHart, nextRole);
					}).then(function (r) {
						if (r && r.ok) {
							showGlobalMsg(f.label + ': ' + (nextOn ? _('Enabled on Hart %d').format(targetHart) : _('Disabled')), 'ok');
						} else {
							showGlobalMsg((r && r.error) || _('Role change failed'), 'err');
						}
						refresh();
					});
				}, { disabled: wifiBlocked || !list.length });

				return E('div', { 'class': 'ah-card ah-card-compact', style: 'gap:8px;padding:12px 14px' }, [
					E('div', { 'class': 'ah-between', style: 'gap:8px' }, [
						E('span', { style: 'font-size:13px;font-weight:600;color:var(--ah-text)' }, f.label),
						sw
					]),
					E('div', { style: 'font-size:11px;color:var(--ah-text-3);line-height:1.35' },
						wifiBlocked ? _('Unavailable without Wi-Fi profile') : f.desc),
					E('div', { 'class': 'ah-between', style: 'margin-top:auto' }, [
						ahui.pill(isOn ? ('Hart ' + targetHart) : _('Off'), isOn ? 'accent' : ''),
						E('span', { 'class': 'ah-mono', style: 'font-size:11px;color:var(--ah-text-3)' }, 'role ' + f.role)
					])
				]);
			});

			dom.content(featSlot, ahui.card(_('Offload Role Control'), [
				E('div', { 'class': 'ah-grid', style: 'grid-template-columns:repeat(auto-fit, minmax(190px, 1fr));gap:12px' }, featCards)
			], {
				compact: true,
				icon: 'sliders',
				subtitle: _('Toggle OpenNPU coprocessor roles across assigned RV32 harts')
			}));
		}

		function findHart(ov, hart) {
			if (!ov || !ov.harts || !ov.harts.ok || !Array.isArray(ov.harts.data))
				return null;
			for (var i = 0; i < ov.harts.data.length; i++) {
				if (ov.harts.data[i].hart === hart)
					return ov.harts.data[i];
			}
			return null;
		}

		function runSelfTest(st) {
			if (st.busy) return;
			confirmModal(
				_('Hart Self-Test'),
				_('Reset Hart %d and verify that its heartbeat advances?').format(st.hart),
				_('Run Test'),
				'primary',
				function () {
					setBusy(st, true);
					setCardMsg(st, _('Resetting hart for self-test'), '');
					callSafe(function () { return callResetHart(st.hart); }).then(function (res) {
						if (!res || !res.ok) {
							setBusy(st, false);
							setCardMsg(st, _('Self-test failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err');
							return;
						}
						prevHartHb[st.hart] = null;
						hartUnchanged[st.hart] = 0;
						var tries = 0, prev = null, done = false, inFlight = false;
						setCardMsg(st, _('Waiting for heartbeat advance'), '');
						var timer = setInterval(function () {
							if (done || inFlight) return;
							inFlight = true;
							tries++;
							callSafe(callOverview).then(function (ov) {
								inFlight = false;
								if (done) return;
								var rec = findHart(ov, st.hart);
								var hb = (rec && rec.online === true && rec.clock_on !== false && isNum(rec.heartbeat))
									? rec.heartbeat : null;
								if (hb != null) {
									if (prev != null && hb !== prev) {
										done = true;
										clearInterval(timer);
										setBusy(st, false);
										setCardMsg(st, _('Self-test passed'), 'ok');
										refresh();
										return;
									}
									prev = hb;
								}
								if (tries >= 15) {
									done = true;
									clearInterval(timer);
									setBusy(st, false);
									setCardMsg(st, _('Self-test timed out after 15 s'), 'err');
									refresh();
								}
							});
						}, 1000);
					});
				}
			);
		}

		function buildCard(rec) {
			var st = {
				hart: rec.hart,
				selectDirty: false,
				busy: false,
				lastRec: null
			};

			st.rolePillSlot = E('span', {});
			st.stateRow = E('div', { 'class': 'ah-row', style: 'gap:6px' });
			st.utilVal = E('span', { 'class': 'ah-num', style: 'font-size:20px;font-weight:600;color:var(--ah-text)' }, '-');
			st.wdogStatus = E('span', {
				'class': 'ah-row',
				style: 'gap:5px;flex-wrap:nowrap;font-size:11px;font-weight:500;white-space:nowrap;cursor:help;color:var(--ah-text-3)'
			});
			st.sparkSlot = E('div', {});
			st.kvSlot = E('div', {});
			st.msg = E('div', { style: 'font-size:12px;display:none;overflow-wrap:anywhere' });

			st.select = E('select', { style: 'flex:1 1 auto;min-width:0' });
			for (var i = 0; i < ROLE_LABELS.length; i++) {
				if ((wifiProfile == null || wifiProfile === 0) && (i === 2 || i === 3 || i === 8))
					continue;
				st.select.appendChild(E('option', { value: String(i) }, ROLE_LABELS[i]));
			}
			st.select.addEventListener('change', function () {
				st.selectDirty = true;
			});

			st.applyBtn = ahui.button(_('Apply'), {
				kind: 'primary',
				small: true,
				onClick: function () {
					if (st.busy) return;
					var role = parseInt(st.select.value, 10);
					if (!(role >= 0 && role <= 11)) return;
					setBusy(st, true);
					setCardMsg(st, _('Applying role'), '');
					callSafe(function () { return callSetRole(st.hart, role); }).then(function (r) {
						setBusy(st, false);
						if (r && r.ok) {
							st.selectDirty = false;
							setCardMsg(st, _('Role applied'), 'ok');
							refresh();
						} else {
							setCardMsg(st, (r && r.error) || _('Role change failed'), 'err');
						}
					});
				}
			});

			st.resetBtn = ahui.button(_('Reset'), {
				small: true,
				icon: 'refresh',
				onClick: function () {
					if (st.busy) return;
					confirmModal(
						_('Reset Hart %d').format(st.hart),
						_('Reset Hart %d now? Active offloaded sessions on this core will re-initialize.').format(st.hart),
						_('Reset'),
						'danger',
						function () {
							setBusy(st, true);
							setCardMsg(st, _('Resetting hart'), '');
							callSafe(function () { return callResetHart(st.hart); }).then(function (r) {
								setBusy(st, false);
								if (r && r.ok) {
									prevHartHb[st.hart] = null;
									hartUnchanged[st.hart] = 0;
									setCardMsg(st, _('Reset completed'), 'ok');
									refresh();
								} else {
									setCardMsg(st, (r && r.error) || _('Reset failed'), 'err');
								}
							});
						}
					);
				}
			});

			st.testBtn = ahui.button(_('Test'), {
				small: true,
				icon: 'activity',
				onClick: function () { runSelfTest(st); }
			});

			st.powerBtn = ahui.button(_('Power'), {
				small: true,
				icon: 'power',
				onClick: function () {
					if (st.busy || !st.lastRec || typeof st.lastRec.clock_on !== 'boolean') return;
					var on = st.lastRec.clock_on ? 0 : 1;
					var q = on ? _('Power on Hart %d now?').format(st.hart) : _('Power off Hart %d now?').format(st.hart);
					confirmModal(
						on ? _('Power On Hart %d').format(st.hart) : _('Power Off Hart %d').format(st.hart),
						q,
						on ? _('Power On') : _('Power Off'),
						on ? 'primary' : 'danger',
						function () {
							setBusy(st, true);
							setCardMsg(st, _('Applying power state'), '');
							callSafe(function () { return callSetPower(st.hart, on); }).then(function (r) {
								setBusy(st, false);
								if (r && r.ok) {
									setCardMsg(st, on ? _('Powered on') : _('Powered off'), 'ok');
									refresh();
								} else {
									setCardMsg(st, (r && r.error) || _('Power change failed'), 'err');
								}
							});
						}
					);
				}
			});

			st.root = E('section', { 'class': 'ah-card ah-card-compact' }, [
				E('div', { 'class': 'ah-card-head' }, [
					E('div', { 'class': 'ah-card-title-wrap' }, [
						E('span', { 'class': 'ah-card-icon' }, [ahui.icon('cpu', 15)]),
						E('h3', { 'class': 'ah-card-title ah-num' }, _('Hart') + ' ' + rec.hart)
					]),
					st.rolePillSlot
				]),
				st.stateRow,
				E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
					E('div', { 'class': 'ah-between', style: 'gap:6px' }, [
						E('span', { style: 'font-size:11px;color:var(--ah-text-3);text-transform:uppercase;letter-spacing:0.04em;white-space:nowrap' }, _('Core Load')),
						st.wdogStatus
					]),
					st.utilVal,
					st.sparkSlot
				]),
				st.kvSlot,
				E('div', { 'class': 'ah-row', style: 'flex-wrap:nowrap' }, [st.select, st.applyBtn]),
				E('div', { 'class': 'ah-row', style: 'gap:6px' }, [st.resetBtn, st.testBtn, st.powerBtn]),
				st.msg
			]);

			cards[rec.hart] = st;
			return st.root;
		}

		function updateCard(st, rec, meta) {
			st.lastRec = rec;
			var role = rec.role;
			dom.content(st.rolePillSlot, ahui.pill(role != null ? roleLabel(role) : _('Unknown'), role > 0 ? 'accent' : ''));

			var statePills = [];
			if (typeof rec.online === 'boolean')
				statePills.push(ahui.pill(rec.online ? _('Online') : _('Offline'), rec.online ? 'ok' : 'err'));
			if (typeof rec.clock_on === 'boolean')
				statePills.push(ahui.pill(rec.clock_on ? _('Clock On') : _('Clock Off'), rec.clock_on ? 'ok' : ''));
			dom.content(st.stateRow, statePills);

			var isActive = rec.online === true && rec.clock_on !== false;
			var utilPct = meta ? meta.utilPct : readUtilPct(rec);
			var wdogState = meta ? meta.wdogState : 'off';
			var hb = isNum(rec.heartbeat) ? rec.heartbeat : null;

			if (!isActive) {
				st.utilVal.textContent = '—';
				st.utilVal.style.color = 'var(--ah-text-3)';
			} else if (utilPct != null) {
				st.utilVal.textContent = utilPct.toFixed(1) + '%';
				st.utilVal.style.color = 'var(--ah-text)';
			} else {
				st.utilVal.textContent = '-';
				st.utilVal.style.color = 'var(--ah-text-3)';
			}

			st.wdogStatus.setAttribute('title', _('Watchdog heartbeat: %s').format(hb != null ? ahui.fmtNum(hb) : '-'));
			if (wdogState === 'ok') {
				st.wdogStatus.style.color = 'var(--ah-ok)';
				dom.content(st.wdogStatus, [ahui.dot('ok'), document.createTextNode(_('Watchdog OK'))]);
			} else if (wdogState === 'stall') {
				st.wdogStatus.style.color = 'var(--ah-err)';
				dom.content(st.wdogStatus, [ahui.dot('err'), document.createTextNode(_('Watchdog Stalled'))]);
			} else {
				st.wdogStatus.style.color = 'var(--ah-text-3)';
				dom.content(st.wdogStatus, [ahui.dot(''), document.createTextNode(_('Stopped'))]);
			}

			var hist = hartUtilHistory[rec.hart];
			if (!Array.isArray(hist)) {
				hist = [];
				hartUtilHistory[rec.hart] = hist;
			}
			hist.push(utilPct != null ? utilPct : 0);
			if (hist.length > 18) hist.shift();
			var sparkPts = hist.length >= 2 ? hist : [hist[0], hist[0]];

			var strokeColor = wdogState === 'stall'
				? 'var(--ah-err)'
				: ((isActive && role > 0) ? 'var(--ah-accent)' : 'var(--ah-text-3)');
			dom.content(st.sparkSlot, ahui.sparkline(sparkPts, { color: strokeColor, height: 44, min: 0, max: 100 }));

			var mbox = isNum(rec.mailbox_timeouts) ? Math.round(rec.mailbox_timeouts) : null;
			var faults = isNum(rec.faults) ? Math.round(rec.faults) : null;
			var kvRows = [
				[_('Faults'), faults != null ? String(faults) : '-', 'ah-num'],
				[_('App / State'), (rec.app || '-') + (rec.app_state ? (' / ' + rec.app_state) : ''), 'ah-mono']
			];
			if (mbox != null)
				kvRows.unshift([_('Mailbox Timeouts'), String(mbox), 'ah-num']);
			dom.content(st.kvSlot, ahui.kvList(kvRows));

			if (!st.selectDirty && role != null)
				st.select.value = String(role);

			dom.content(st.powerBtn, [
				ahui.icon('power', 13),
				document.createTextNode(rec.clock_on ? _('Off') : _('On'))
			]);
			st.powerBtn.disabled = st.busy || typeof rec.clock_on !== 'boolean';
		}

		function ensureCards(list, hartMeta) {
			var ids = list.map(function (h) { return String(h.hart); });
			var key = ids.join(',') + '|' + String(wifiProfile);
			if (key !== lastKey) {
				lastKey = key;
				cards = {};
				dom.content(grid, list.map(function (h) { return buildCard(h); }));
			}
			list.forEach(function (h) {
				if (cards[h.hart]) updateCard(cards[h.hart], h, hartMeta[h.hart]);
			});
		}

		function renderScheduler(sched, list) {
			if (!sched || typeof sched !== 'object' || Number(sched.online) !== 1) {
				dom.content(schedSlot, ahui.card(_('Cooperative Multi-Task Scheduler & Work-Stealing Pool'), [
					E('div', { 'class': 'ah-empty' }, _('OpenNPU scheduler interface unavailable (/proc/airoha_npu/sched).'))
				], {
					compact: true,
					icon: 'layers',
					subtitle: _('Dynamic load-aware RT/BG job dispatch and multi-role co-hosting across RV32 harts')
				}));
				return;
			}

			var isAuto = String(sched.mode || '') === 'auto' || Number(sched.mode_id) === 1;
			var wmask = parseMaskInt(sched.worker_mask);
			var amask = parseMaskInt(sched.active_workers);
			var hotThresh = isNum(sched.hot_thresh_x10) ? sched.hot_thresh_x10 : 650;
			var bgBudget = isNum(sched.bg_budget_us) ? sched.bg_budget_us : 500;

			var modeSwitch = ahui.toggleSwitch(isAuto, function (nextAuto) {
				if (schedBusy) return;
				schedBusy = true;
				showGlobalMsg(_('Updating OpenNPU scheduler policy...'), '');
				callSafe(function () {
					return callSetSched(nextAuto ? 'auto' : 'pinned', bgBudget, hotThresh, '');
				}).then(function (r) {
					schedBusy = false;
					if (r && r.ok) {
						showGlobalMsg(nextAuto ? _('Auto Work-Stealing Pool enabled') : _('Scheduler pinned to Hart 0'), 'ok');
						if (r.sched) lastSched = r.sched;
					} else {
						showGlobalMsg((r && r.error) || _('Scheduler update failed'), 'err');
					}
					refresh();
				});
			}, { disabled: schedBusy });

			function doPing(prio) {
				if (schedBusy) return;
				schedBusy = true;
				showGlobalMsg(_('Dispatching test %s job to OpenNPU work pool...').format(prio.toUpperCase()), '');
				callSafe(function () { return callSchedPing(prio); }).then(function (r) {
					schedBusy = false;
					if (r && r.ok && r.sched) {
						lastSched = r.sched;
						showGlobalMsg(_('Dispatched %s job -> Hart %s (%s µs)').format(
							String(r.sched.last_ping_prio || prio).toUpperCase(),
							String(r.sched.last_ping_hart != null ? r.sched.last_ping_hart : '-'),
							String(r.sched.last_ping_us != null ? r.sched.last_ping_us : 0)
						), 'ok');
					} else {
						showGlobalMsg((r && r.error) || _('Job dispatch failed'), 'err');
					}
					refresh();
				});
			}

			var pingDetail = Number(sched.last_ping_ran) === 1
				? ahui.pill(_('Last Ping: %s · Hart %s · %s µs').format(
					String(sched.last_ping_prio || 'rt').toUpperCase(),
					String(sched.last_ping_hart != null ? sched.last_ping_hart : '-'),
					String(sched.last_ping_us != null ? sched.last_ping_us : 0)
				), 'ok')
				: ahui.pill(_('No ping job yet'), '');

			var budgetSel = E('select', { style: 'width:auto;min-width:96px' }, [
				E('option', { value: '200', selected: bgBudget === 200 ? 'selected' : null }, '200 µs'),
				E('option', { value: '500', selected: bgBudget === 500 ? 'selected' : null }, '500 µs'),
				E('option', { value: '1000', selected: bgBudget === 1000 ? 'selected' : null }, '1000 µs'),
				E('option', { value: '2000', selected: bgBudget === 2000 ? 'selected' : null }, '2000 µs')
			]);
			if ([200, 500, 1000, 2000].indexOf(bgBudget) < 0)
				budgetSel.appendChild(E('option', { value: String(bgBudget), selected: 'selected' }, bgBudget + ' µs'));

			var hotSel = E('select', { style: 'width:auto;min-width:86px' }, [
				E('option', { value: '500', selected: hotThresh === 500 ? 'selected' : null }, '50%'),
				E('option', { value: '650', selected: hotThresh === 650 ? 'selected' : null }, '65%'),
				E('option', { value: '750', selected: hotThresh === 750 ? 'selected' : null }, '75%'),
				E('option', { value: '850', selected: hotThresh === 850 ? 'selected' : null }, '85%')
			]);
			if ([500, 650, 750, 850].indexOf(hotThresh) < 0)
				hotSel.appendChild(E('option', { value: String(hotThresh), selected: 'selected' }, (hotThresh / 10).toFixed(0) + '%'));

			var applyTuneBtn = ahui.button(_('Apply'), {
				small: true,
				kind: 'primary',
				disabled: schedBusy,
				onClick: function () {
					if (schedBusy) return;
					schedBusy = true;
					callSafe(function () {
						return callSetSched(isAuto ? 'auto' : 'pinned', parseInt(budgetSel.value, 10), parseInt(hotSel.value, 10), '');
					}).then(function (r) {
						schedBusy = false;
						if (r && r.ok)
							showGlobalMsg(_('Scheduler tuning applied'), 'ok');
						else
							showGlobalMsg((r && r.error) || _('Scheduler update failed'), 'err');
						refresh();
					});
				}
			});

			var hartCount = list.length || 8;
			var rows = [];
			for (var h = 0; h < hartCount; h++) {
				var rmask = sched['hart' + h + '_role_mask'];
				var hjobs = sched['hart' + h + '_jobs'];
				var hslices = sched['hart' + h + '_bg_slices'];
				var hbusy = sched['hart' + h + '_busy_x10'];
				var eligible = (wmask & (1 << h)) !== 0 && (amask & (1 << h)) !== 0;
				var statePill;
				if (h === 0)
					statePill = ahui.pill(_('Dispatcher'), 'accent');
				else if (!isAuto)
					statePill = ahui.pill(_('Pinned'), '');
				else if (!eligible)
					statePill = ahui.pill(_('Excluded'), '');
				else if (isNum(hbusy) && hbusy >= hotThresh)
					statePill = ahui.pill(_('Hot Skipped'), 'warn');
				else
					statePill = ahui.pill(_('Pool Ready'), 'ok');

				rows.push([
					'Hart ' + h,
					E('span', { 'class': 'ah-mono', style: 'font-size:11.5px;color:var(--ah-text-2)' }, formatRoleMask(rmask)),
					isNum(hbusy) ? ((hbusy / 10).toFixed(1) + '%') : '-',
					fmtCount(hjobs),
					fmtCount(hslices),
					statePill
				]);
			}

			var ctrlBar = E('div', {
				'class': 'ah-between',
				style: 'flex-wrap:wrap;gap:10px;padding:10px 12px;border-radius:8px;background:var(--ah-elevated)'
			}, [
				E('div', { 'class': 'ah-row', style: 'gap:10px;flex-wrap:wrap' }, [
					E('span', { style: 'font-size:12.5px;font-weight:600;color:var(--ah-text)' }, _('Auto Work-Stealing Pool')),
					modeSwitch,
					ahui.pill(isAuto ? _('AUTO') : _('PINNED'), isAuto ? 'ok' : 'warn'),
					pingDetail
				]),
				E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap' }, [
					E('span', { style: 'font-size:11.5px;color:var(--ah-text-3)' }, _('BG Slice')),
					budgetSel,
					E('span', { style: 'font-size:11.5px;color:var(--ah-text-3)' }, _('Hot Cutoff')),
					hotSel,
					applyTuneBtn,
					ahui.button(_('Ping RT Job'), { small: true, icon: 'activity', disabled: schedBusy, onClick: function () { doPing('rt'); } }),
					ahui.button(_('Ping BG Job'), { small: true, disabled: schedBusy, onClick: function () { doPing('bg'); } })
				])
			]);

			var summaryStrip = ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Pooled Jobs Done'),
					value: fmtCount(sched.jobs_completed),
					icon: 'activity',
					sub: _('RT %s · Enqueued %s').format(fmtCount(sched.rt_jobs), fmtCount(sched.jobs_enqueued))
				}),
				ahui.kpiCard({
					label: _('Work-Stealing Offloads'),
					value: fmtCount(sched.jobs_stolen),
					icon: 'layers',
					sub: _('Last Worker: Hart %s').format(sched.last_worker_hart != null ? String(sched.last_worker_hart) : '-')
				}),
				ahui.kpiCard({
					label: _('BG Time-Slices'),
					value: fmtCount(sched.bg_slices),
					icon: 'cpu',
					sub: _('Budget %s µs · Pending %s').format(String(bgBudget), fmtCount(sched.bg_pending))
				}),
				ahui.kpiCard({
					label: _('Hot Hart Cutoff'),
					value: (hotThresh / 10).toFixed(0) + '%',
					icon: 'sliders',
					sub: _('Workers %s / Active %s').format(String(sched.worker_mask || '-'), String(sched.active_workers || '-'))
				})
			], 4);

			dom.content(schedSlot, ahui.card(_('Cooperative Multi-Task Scheduler & Work-Stealing Pool'), [
				ctrlBar,
				summaryStrip,
				ahui.table([
					{ label: _('Hart'), mono: true },
					{ label: _('Co-Hosted Roles') },
					{ label: _('Core Load'), numeric: true },
					{ label: _('Pooled Jobs'), numeric: true },
					{ label: _('BG Slices'), numeric: true },
					{ label: _('Pool Status') }
				], rows, { emptyText: _('No scheduler telemetry available.') })
			], {
				compact: true,
				icon: 'layers',
				subtitle: _('Lock-free SPSC RT/BG work queues in Main SRAM; automatically avoids overloaded harts')
			}));
		}

		function renderTcnEngine(tcn) {
			if (!tcn || typeof tcn !== 'object' || Number(tcn.enabled) !== 1) {
				dom.content(tcnSlot, ahui.card(_('OpenNPU Q16 1D-TCN Neural Engine'), [
					E('div', { 'class': 'ah-empty' }, _('OpenNPU 1D-TCN engine interface unavailable (/proc/airoha_npu/tcn).'))
				], {
					compact: true,
					icon: 'cpu',
					subtitle: _('Zero-FPU Q16/Q15 Multi-WAN congestion forecaster & background online SGD fine-tuning')
				}));
				return;
			}

			var tripped = Number(tcn.breaker_tripped) === 1;
			var maeVal = isNum(tcn.rolling_mae_milli) ? (tcn.rolling_mae_milli / 1000).toFixed(3) : '0.000';

			var stBadge, stDetail;
			if (tcnBusy) {
				stBadge = ahui.pill(_('Running'), 'warn');
				stDetail = _('Running OpenNPU Q16 1D-TCN self-test...');
			} else if (Number(tcn.selftest_ran) === 1) {
				var ok = Number(tcn.selftest_passed) === 1;
				stBadge = ahui.pill(ok ? _('PASS') : _('FAIL'), ok ? 'ok' : 'err');
				var idleR = isNum(tcn.selftest_idle_risk_milli) ? (tcn.selftest_idle_risk_milli / 1000).toFixed(3) : '-';
				var congR = isNum(tcn.selftest_cong_risk_milli) ? (tcn.selftest_cong_risk_milli / 1000).toFixed(3) : '-';
				stDetail = _('Idle Risk %s vs Congested %s · Infer Hart %s (%s µs) · BG Train Hart %s (+%s SGD)').format(
					idleR, congR,
					String(tcn.selftest_exec_hart != null ? tcn.selftest_exec_hart : '-'),
					String(tcn.selftest_infer_us != null ? tcn.selftest_infer_us : 0),
					String(tcn.selftest_train_hart != null ? tcn.selftest_train_hart : '-'),
					String(tcn.selftest_train_delta != null ? tcn.selftest_train_delta : 0)
				);
			} else {
				stBadge = ahui.pill(_('Not Run'), '');
				stDetail = _('Click Run 1D-TCN Self-Test to verify Q16 inference & BG SGD on idle worker harts.');
			}

			var runTcnTestBtn = ahui.button(tcnBusy ? _('Running') : _('Run 1D-TCN Self-Test'), {
				small: true,
				kind: 'primary',
				icon: 'activity',
				disabled: tcnBusy,
				onClick: function () {
					if (tcnBusy) return;
					tcnBusy = true;
					renderTcnEngine(lastTcn);
					callSafe(callTcnSelftest).then(function (r) {
						tcnBusy = false;
						if (r && r.ok && r.tcn) {
							lastTcn = r.tcn;
							showGlobalMsg(Number(r.tcn.selftest_passed) === 1
								? _('OpenNPU 1D-TCN self-test passed')
								: _('OpenNPU 1D-TCN self-test failed'),
								Number(r.tcn.selftest_passed) === 1 ? 'ok' : 'err');
						} else {
							showGlobalMsg((r && r.error) || _('OpenNPU 1D-TCN self-test failed'), 'err');
						}
						refresh();
					});
				}
			});

			var resetTcnBtn = ahui.button(_('Reset Weights'), {
				small: true,
				disabled: tcnBusy,
				onClick: function () {
					confirmModal(
						_('Reset 1D-TCN Weights'),
						_('Restore the 362 pretrained Q16 base weights and clear the 512-sample SRAM training ring?'),
						_('Reset'),
						'danger',
						function () {
							tcnBusy = true;
							callSafe(callTcnReset).then(function (r) {
								tcnBusy = false;
								if (r && r.ok)
									showGlobalMsg(_('1D-TCN weights restored to pretrained baseline'), 'ok');
								else
									showGlobalMsg((r && r.error) || _('1D-TCN reset failed'), 'err');
								refresh();
							});
						}
					);
				}
			});

			var tcnBar = E('div', {
				'class': 'ah-between',
				style: 'flex-wrap:wrap;gap:10px;padding:10px 12px;border-radius:8px;background:var(--ah-elevated)'
			}, [
				E('div', { style: 'min-width:0;flex:1 1 260px;display:flex;flex-direction:column;gap:4px' }, [
					E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap' }, [
						ahui.pill(_('RV32 Q16 Active'), 'ok'),
						ahui.pill((tcn.params || 362) + ' params · 1.4 KB', 'accent'),
						tripped
							? ahui.pill(_('CBF Fallback'), 'warn')
							: ahui.pill(_('CBF Shield Active'), 'ok'),
						stBadge
					]),
					E('span', { 'class': 'ah-mono', style: 'font-size:11.5px;color:var(--ah-text-2);overflow-wrap:anywhere' }, stDetail)
				]),
				E('div', { 'class': 'ah-row', style: 'gap:8px' }, [runTcnTestBtn, resetTcnBtn])
			]);

			var tcnKpis = ahui.kpiGrid([
				ahui.kpiCard({
					label: _('NPU Inferences'),
					value: fmtCount(tcn.inferences),
					icon: 'activity',
					sub: _('Last: Hart %s · %s µs').format(
						String(tcn.last_exec_hart != null ? tcn.last_exec_hart : '-'),
						String(tcn.last_infer_us != null ? tcn.last_infer_us : 0)
					)
				}),
				ahui.kpiCard({
					label: _('BG Online SGD Steps'),
					value: fmtCount(tcn.train_steps),
					icon: 'cpu',
					sub: _('Batches %s · Last Hart %s (%s µs)').format(
						fmtCount(tcn.train_batches),
						String(tcn.last_train_hart != null ? tcn.last_train_hart : '-'),
						String(tcn.last_train_slice_us != null ? tcn.last_train_slice_us : 0)
					)
				}),
				ahui.kpiCard({
					label: _('SRAM Sample Ring'),
					value: fmtCount(tcn.ring_count),
					unit: '/ ' + String(tcn.ring_cap || 512),
					icon: 'server',
					sub: _('Weight Bank %s · Pending %s').format(
						String(tcn.active_w_bank != null ? tcn.active_w_bank : 0),
						fmtCount(tcn.pending_train_steps)
					)
				}),
				ahui.kpiCard({
					label: _('Rolling MAE'),
					value: maeVal,
					icon: 'sliders',
					sub: _('Observations %s · Trip > 0.280').format(fmtCount(tcn.mae_count))
				})
			], 4);

			dom.content(tcnSlot, ahui.card(_('OpenNPU Q16 1D-TCN Neural Engine'), [
				tcnBar,
				tcnKpis
			], {
				compact: true,
				icon: 'cpu',
				subtitle: _('Zero-fork Multi-WAN congestion forecasting & background double-buffered SGD on idle RV32 harts')
			}));
		}

		function runDpiSelftest() {
			if (selftestBusy) return;
			selftestBusy = true;
			renderAppStats(lastAppStats, lastDpiOffload);
			callSafe(callDpiSelftest).then(function (r) {
				selftestBusy = false;
				if (!r || !r.ok) {
					selftestOutcome = {
						tone: 'err',
						label: _('FAIL'),
						detail: (r && r.error) ? r.error : (r && r.__rpcError ? r.__rpcError : _('Self-test trigger failed'))
					};
					if (r && r.dpi_offload !== undefined)
						lastDpiOffload = r.dpi_offload;
				} else {
					lastDpiOffload = r.dpi_offload != null ? r.dpi_offload : lastDpiOffload;
					var cls = classifyDpiSelftest(r.dpi_offload);
					selftestOutcome = {
						tone: cls ? cls.tone : '',
						label: cls ? cls.label : _('Not Run'),
						detail: formatDpiOffloadDetail(r.dpi_offload) || _('DPI self-test completed')
					};
				}
				renderAppStats(lastAppStats, lastDpiOffload);
			});
		}

		function renderAppStats(apps, dpiOffload) {
			var list = Array.isArray(apps) ? apps : [];
			var rows = list.map(function (a) {
				var stPill;
				if (a.state === 1)
					stPill = ahui.pill(_('Active'), 'ok');
				else if (a.state === 0)
					stPill = ahui.pill(_('Idle'), '');
				else if (a.state != null)
					stPill = ahui.pill(_('State %s').format(String(a.state)), 'warn');
				else
					stPill = '-';

				var rText = a.role != null ? roleLabel(a.role) : (a.role_name || a.app || '-');
				return [
					a.hart != null ? ('Hart ' + a.hart) : '-',
					rText,
					stPill,
					fmtCount(a.processed),
					fmtCount(a.secondary),
					fmtCount(a.drops),
					E('span', { 'class': 'ah-mono', style: 'font-size:11.5px;color:var(--ah-text-2);overflow-wrap:anywhere' }, formatAppDetail(a))
				];
			});

			var selftestBadge = null;
			var selftestDetail = '';
			if (selftestBusy) {
				selftestBadge = ahui.pill(_('Running'), 'warn');
				selftestDetail = _('Running DPI self-test...');
			} else if (selftestOutcome) {
				selftestBadge = ahui.pill(selftestOutcome.label, selftestOutcome.tone);
				selftestDetail = selftestOutcome.detail;
			} else if (dpiOffload && typeof dpiOffload === 'object') {
				var passive = classifyDpiSelftest(dpiOffload);
				selftestBadge = passive
					? ahui.pill(passive.label, passive.tone)
					: ahui.pill(_('Not Run'), '');
				selftestDetail = formatDpiOffloadDetail(dpiOffload);
			} else {
				selftestBadge = ahui.pill(_('OFFLINE'), '');
				selftestDetail = _('DPI offload proc interface not detected (/proc/airoha_dpi/npu_offload).');
			}

			var selftestBtn = ahui.button(selftestBusy ? _('Running DPI self-test...') : _('Run DPI Self-Test'), {
				small: true,
				icon: 'activity',
				disabled: selftestBusy,
				onClick: runDpiSelftest
			});

			var selftestBar = E('div', {
				'class': 'ah-between',
				style: 'flex-wrap:wrap;gap:10px;padding:10px 12px;border-radius:8px;background:var(--ah-elevated);margin-top:10px'
			}, [
				E('div', { style: 'min-width:0;flex:1 1 260px;display:flex;flex-direction:column;gap:4px' }, [
					E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap' }, [
						E('span', { style: 'font-size:12.5px;font-weight:600;color:var(--ah-text)' }, _('DPI Offload Self-Test')),
						selftestBadge
					]),
					selftestDetail ? E('span', { 'class': 'ah-mono', style: 'font-size:11.5px;color:var(--ah-text-2);overflow-wrap:anywhere' }, selftestDetail) : ''
				]),
				selftestBtn
			]);

			dom.content(appStatsSlot, ahui.card(_('RV32 Micro-App Live Counters'), [
				ahui.table([
					{ label: _('Hart'), mono: true },
					{ label: _('Role') },
					{ label: _('Status') },
					{ label: _('Processed'), numeric: true },
					{ label: _('Secondary'), numeric: true },
					{ label: _('Drops / Errors'), numeric: true },
					{ label: _('Live Detail') }
				], rows, { emptyText: _('No RV32 micro-app counters reported.') }),
				selftestBar
			], {
				compact: true,
				icon: 'activity',
				subtitle: _('Live per-hart offload telemetry from airoha-soc-ctl npu app-stats')
			}));
		}

		function renderDiagnostics(res, list) {
			var hasPerHartMbox = list.some(function (h) { return isNum(h.mailbox_timeouts); });
			var rows = list.map(function (h) {
				var u = readUtilPct(h);
				var row = [
					'Hart ' + h.hart,
					roleLabel(h.role),
					ahui.pill(h.online ? _('Online') : _('Offline'), h.online ? 'ok' : 'err'),
					u != null ? (u.toFixed(1) + '%') : '—',
					isNum(h.heartbeat) ? ahui.fmtNum(h.heartbeat) : '-'
				];
				if (hasPerHartMbox)
					row.push(isNum(h.mailbox_timeouts) ? String(Math.round(h.mailbox_timeouts)) : '-');
				row.push(isNum(h.faults) ? String(Math.round(h.faults)) : '-');
				return row;
			});
			var cols = [
				{ label: _('Hart'), mono: true },
				{ label: _('Role') },
				{ label: _('State') },
				{ label: _('Core Load'), numeric: true },
				{ label: _('Heartbeat'), numeric: true }
			];
			if (hasPerHartMbox)
				cols.push({ label: _('Timeouts'), numeric: true });
			cols.push({ label: _('Faults'), numeric: true });

			dom.content(diagSlot, ahui.fold(_('OpenNPU Mailbox & Diagnostic Telemetry'), 'npu_diag', [
				E('div', { 'class': 'ah-stack' }, [
					ahui.table(cols, rows, { emptyText: _('No hart records were reported.') }),
					E('pre', {
						'class': 'ah-mono',
						style: 'margin:0;max-height:260px;overflow:auto;font-size:12px;line-height:1.45;background:var(--ah-elevated);padding:12px;border-radius:8px;color:var(--ah-text-2)'
					}, JSON.stringify(res, null, 2))
				])
			], { icon: 'terminal', defaultOpen: false }));
		}

		function apply(res) {
			if (!res || res.__rpcError) {
				renderHeader(0, 0);
				dom.content(alertSlot, ahui.notice(boxErrorText(res), 'err'));
				return;
			}

			lastRes = res;
			if (!res.cli) {
				lastCaps = null;
				lastMagic = null;
				prevHartHb = {};
				hartUnchanged = {};
				hartUtilHistory = {};
				renderHeader(0, 0);
				dom.content(alertSlot, ahui.notice(_('SoC control CLI (airoha-soc-ctl) is not installed. NPU telemetry and controls are unavailable.'), 'warn'));
				dom.content(topoSlot, '');
				dom.content(kpiSlot, '');
				dom.content(featSlot, '');
				dom.content(grid, '');
				dom.content(schedSlot, '');
				dom.content(tcnSlot, '');
				dom.content(appStatsSlot, '');
				dom.content(diagSlot, '');
				return;
			}

			dom.content(alertSlot, '');
			wifiProfile = (res.wifi_profile == null) ? null : res.wifi_profile;
			lastCaps = (res.caps && res.caps.ok) ? res.caps.data : null;
			lastMagic = isNum(res.ready_magic) ? res.ready_magic : null;
			lastAppStats = Array.isArray(res.app_stats) ? res.app_stats : [];
			lastDpiOffload = (res.dpi_offload && typeof res.dpi_offload === 'object') ? res.dpi_offload : null;
			lastSched = (res.sched && typeof res.sched === 'object') ? res.sched : null;
			lastTcn = (res.tcn && typeof res.tcn === 'object') ? res.tcn : null;
			var magicOk = isNum(lastMagic) && lastMagic === READY_MAGIC;

			var list = (res.harts && res.harts.ok && Array.isArray(res.harts.data)) ? res.harts.data : [];
			lastHarts = list;
			var onlineCount = 0;
			var activeClockCount = 0;
			var wdogOkCount = 0;
			var utilSum = 0;
			var utilCount = 0;
			var hartMeta = {};
			var fwBytes = (isNum(res.firmware_bytes) && res.firmware_bytes > 0) ? res.firmware_bytes : null;
			var sumMbox = 0;
			var sawMbox = false;

			list.forEach(function (h) {
				var isActive = h.online === true && h.clock_on !== false;
				if (h.online === true) onlineCount++;
				if (isActive) activeClockCount++;

				var wdogState = updateWatchdog(h);
				if (wdogState === 'ok') wdogOkCount++;

				var utilPct = readUtilPct(h);
				if (utilPct != null) {
					utilSum += utilPct;
					utilCount++;
				}
				hartMeta[h.hart] = { wdogState: wdogState, utilPct: utilPct };

				if (isNum(h.mailbox_timeouts)) {
					sumMbox += Math.round(h.mailbox_timeouts);
					sawMbox = true;
				}
				if (fwBytes == null && isNum(h.firmware_bytes) && h.firmware_bytes > 0)
					fwBytes = h.firmware_bytes;
			});

			var totalTimeouts = null;
			if (isNum(res.mailbox_timeouts))
				totalTimeouts = Math.max(0, Math.round(res.mailbox_timeouts));
			else if (sawMbox)
				totalTimeouts = Math.max(0, sumMbox);
			else if (res.has_npu && magicOk)
				totalTimeouts = 0;

			var avgUtilText = utilCount > 0 ? ((utilSum / utilCount).toFixed(1) + '%') : '-';
			var totalSlots = (lastCaps && isNum(lastCaps.harts) && lastCaps.harts > 0) ? lastCaps.harts : (list.length || 8);
			var wdogDenom = activeClockCount > 0 ? activeClockCount : totalSlots;

			renderHeader(onlineCount, totalSlots);
			renderTopology(onlineCount, totalSlots, avgUtilText, totalTimeouts);

			dom.content(kpiSlot, ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Online Harts'),
					value: onlineCount,
					unit: '/ ' + totalSlots,
					icon: 'cpu',
					sub: _('Active RV32 coprocessor cores')
				}),
				ahui.kpiCard({
					label: _('Clean-Room Firmware'),
					value: fwBytes != null ? ahui.fmtBytes(fwBytes) : '-',
					icon: 'layers',
					sub: magicOk ? _('Magic 0x4F4E5055 verified') : _('Awaiting ready magic')
				}),
				ahui.kpiCard({
					label: _('Mailbox Slot Pool'),
					value: '256 × 256',
					icon: 'server',
					sub: _('Timeouts') + ': ' + (totalTimeouts != null ? ahui.fmtNum(totalTimeouts) : '-')
				}),
				ahui.kpiCard({
					label: _('Cluster Load'),
					value: avgUtilText,
					icon: 'activity',
					sub: _('%d/%d watchdogs active').format(wdogOkCount, wdogDenom)
				})
			], 4));

			renderFeatureStrip(list);
			renderScheduler(lastSched, list);
			renderTcnEngine(lastTcn);
			renderAppStats(lastAppStats, lastDpiOffload);
			renderDiagnostics(res, list);

			if (res.has_npu === false) {
				dom.content(alertSlot, ahui.notice(_('NPU harts are disabled on this board profile. Forwarding runs in standalone PPE mode.'), ''));
				dom.content(grid, '');
				lastKey = '';
				cards = {};
				prevHartHb = {};
				hartUnchanged = {};
				hartUtilHistory = {};
				return;
			}

			if (res.harts && res.harts.ok) {
				if (list.length > 0) {
					ensureCards(list, hartMeta);
				} else {
					dom.content(grid, E('div', { 'class': 'ah-empty' }, _('No hart records were reported.')));
					lastKey = '';
					cards = {};
				}
			} else {
				dom.content(alertSlot, ahui.notice(_('NPU status is unavailable') + ': ' + boxErrorText(res.harts), 'err'));
			}
		}

		function refresh() {
			return callSafe(callOverview).then(apply);
		}

		renderHeader(0, 8);
		refresh();
		poll.add(refresh, 3);

		return ahui.page([
			headerSlot,
			alertSlot,
			msgSlot,
			topoSlot,
			kpiSlot,
			featSlot,
			grid,
			schedSlot,
			tcnSlot,
			appStatsSlot,
			diagSlot
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
