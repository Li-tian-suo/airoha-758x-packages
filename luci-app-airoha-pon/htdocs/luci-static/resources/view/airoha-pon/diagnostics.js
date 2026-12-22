// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha xPON — ONU -> Optical Diagnostics.
// Focused purely on PON optical link health: PON summary, BOSA DDMI telemetry,
// carrier recovery counters, PCS link state, 80-bit Central ToD/PTP OLT sync
// probe, and collapsible raw optical/protocol snapshot.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require airoha-ui.ui as ahui';

var callDiagnostics = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'diagnostics',
	params: []
});

var callOptical = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'optical',
	params: []
});

var callPtpControl = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'ptpControl',
	params: ['action', 'source', 'pps_width']
});

var MODE_LABELS = {
	0: _('Off'),
	1: 'GPON',
	2: 'XG-PON',
	3: 'XGS-PON',
	4: 'EPON 1G',
	5: '10G-EPON Asym',
	6: '10G-EPON Sym'
};

function isNum(v) { return typeof v === 'number' && isFinite(v); }
function fmtInt(v) { return isNum(v) ? Math.round(v).toLocaleString() : '-'; }

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function renderKvObject(obj) {
	if (!obj || typeof obj !== 'object')
		return E('div', { 'class': 'ah-empty' }, _('Unavailable'));
	var keys = Object.keys(obj);
	if (!keys.length)
		return E('div', { 'class': 'ah-empty' }, _('No data'));
	return ahui.kvList(keys.map(function(k) {
		var v = obj[k];
		var text = (v !== null && typeof v === 'object') ? JSON.stringify(v) : String(v != null ? v : '-');
		return [k, text, 'ah-mono ah-num'];
	}));
}

var PON_DIAG_CACHE_KEY = 'ah_pon_diag_v1';

return view.extend({
	load: function() {
		var cached = ahui.cacheGet(PON_DIAG_CACHE_KEY, 300000);
		if (cached && cached.diag)
			return Promise.resolve([cached.diag, cached.opt || null, true]);
		return Promise.all([
			callSafe(callDiagnostics),
			callSafe(callOptical),
			Promise.resolve(false)
		]);
	},

	render: function(loaded) {
		var lastDiag = (loaded && loaded[0] && !loaded[0].__rpcError) ? loaded[0] : null;
		var lastOpt = (loaded && loaded[1] && !loaded[1].__rpcError) ? loaded[1] : null;
		var fromCache = !!(loaded && loaded[2]);
		if (!fromCache && lastDiag)
			ahui.cacheSet(PON_DIAG_CACHE_KEY, { diag: lastDiag, opt: lastOpt });
		var lastUpdated = (lastDiag || lastOpt) ? new Date() : null;
		var pending = null;

		var headerHost = E('div', {});
		var liveTopHost = E('div', {});
		var liveBottomHost = E('div', {});
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);
		var refreshBtn = ahui.button(_('Refresh'), { icon: 'refresh', small: true });
		var downloadBtn = ahui.button(_('Download Snapshot'), { icon: 'download', kind: 'primary', small: true });

		/* 80-bit Central ToD PTP & OLT Time Probe */
		var ptpState = { busy: false, probeResult: null, error: null };
		var pcsHost = E('div', {});
		var ptpLiveHost = E('div', {});
		var ptpProbeHost = E('div', {});
		var ptpActionPill = E('span', { 'class': 'ah-row' });
		var btnPtpSw = ahui.button(_('Software Free-Run (sw)'), { small: true, disabled: !L.hasViewPermission() });
		var btnPtpPon = ahui.button(_('PON OLT Sync (pon)'), { small: true, disabled: !L.hasViewPermission() });
		var btnPtpProbe = ahui.button(_('Probe OLT ToD (2s)'), { small: true, kind: 'primary', icon: 'radio', disabled: !L.hasViewPermission() });

		function renderPtpProbeResult() {
			var kids = [];
			if (ptpState.error)
				kids.push(ahui.notice(ptpState.error, 'err'));
			if (ptpState.probeResult) {
				var pr = ptpState.probeResult;
				if (pr.action === 'probe_olt_tod') {
					var locked = !!pr.olt_tod_detected;
					kids.push(ahui.notice(
						locked
							? _('OLT ToD / 1PPS pulses detected! Delta PPS=%d, Delta IRQ=%d (previous source "%s" restored).').format(pr.delta_pps_irqs || 0, pr.delta_irqs || 0, pr.prev_source || 'sw')
							: _('No OLT ToD / 1PPS pulse detected during 2s probe (Delta PPS=%d, Delta IRQ=%d; restored to "%s"). Your OLT likely does not broadcast GPON/XG-PON ToD synchronization.').format(pr.delta_pps_irqs || 0, pr.delta_irqs || 0, pr.prev_source || 'sw'),
						locked ? 'ok' : 'warn'
					));
				} else if (pr.action === 'source') {
					kids.push(ahui.notice(_('PTP clock source switched to "%s".').format(pr.source || '-'), 'ok'));
				}
			}
			dom.content(ptpProbeHost, kids.length ? [E('div', { 'class': 'ah-stack', style: 'gap:8px;margin-top:8px' }, kids)] : []);
		}

		function triggerPtp(action, source) {
			if (ptpState.busy) return;
			ptpState.busy = true;
			ptpState.error = null;
			btnPtpSw.disabled = true;
			btnPtpPon.disabled = true;
			btnPtpProbe.disabled = true;
			dom.content(ptpActionPill, [ahui.pill(action === 'probe_olt_tod' ? _('Probing OLT ToD (2s)…') : _('Applying…'), 'accent')]);
			callSafe(function() {
				return callPtpControl(action, source || '', 0);
			}).then(function(res) {
				ptpState.busy = false;
				btnPtpSw.disabled = !L.hasViewPermission();
				btnPtpPon.disabled = !L.hasViewPermission();
				btnPtpProbe.disabled = !L.hasViewPermission();
				dom.content(ptpActionPill, []);
				if (!res || res.__rpcError || res.ok === false) {
					ptpState.error = (res && (res.error || res.__rpcError)) || _('PTP RPC failed');
				} else {
					ptpState.probeResult = res;
					refresh();
				}
				renderPtpProbeResult();
			});
		}

		btnPtpSw.addEventListener('click', function() { triggerPtp('source', 'sw'); });
		btnPtpPon.addEventListener('click', function() { triggerPtp('source', 'pon'); });
		btnPtpProbe.addEventListener('click', function() { triggerPtp('probe_olt_tod', ''); });

		var pcsCard = ahui.card(_('PCS Status'), [pcsHost], { icon: 'network' });

		var ptpCard = ahui.card(_('80-bit Central ToD PTP & OLT Time Probe'), [
			ptpLiveHost,
			E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap;align-items:center;margin-top:10px' }, [
				btnPtpSw,
				btnPtpPon,
				btnPtpProbe,
				ptpActionPill
			]),
			ptpProbeHost,
			E('div', { 'class': 'ah-field-help' }, _('Probing temporarily switches 1fbe2300.tod to pon for 2 seconds to check for OLT 1PPS/ToD pulses, then restores the previous source.'))
		], { icon: 'clock', subtitle: '/dev/ptp0 · /dev/pps0' });

		downloadBtn.addEventListener('click', function() {
			var payload = JSON.stringify({ diagnostics: lastDiag || {}, optical: lastOpt || {} }, null, 2);
			var url = URL.createObjectURL(new Blob([payload], { type: 'application/json;charset=utf-8' }));
			var anchor = document.createElement('a');
			anchor.href = url;
			anchor.download = 'airoha-pon-diagnostics.json';
			document.body.appendChild(anchor);
			anchor.click();
			document.body.removeChild(anchor);
			setTimeout(function() { URL.revokeObjectURL(url); }, 1000);
		});

		function renderAll() {
			var res = lastDiag || {};
			var opt = lastOpt || {};
			var st = (opt.state && opt.state.ok && opt.state.data) ? opt.state.data : null;
			var b = (res.bosa && res.bosa.ok && res.bosa.data)
				? res.bosa.data
				: (opt.bosa && opt.bosa.ok && opt.bosa.data ? opt.bosa.data : null);
			var rv = (res.recovery && res.recovery.ok && res.recovery.data) ? res.recovery.data : null;
			var hwp = res.hw_peripherals || {};

			var faultTotal = 0;
			if (rv) {
				['epon_strikes', 'epon_fifo_ovrn', 'xg_mbi_overruns', 'tx_timeouts'].forEach(function(k) {
					if (isNum(Number(rv[k]))) faultTotal += Number(rv[k]);
				});
			}

			var badges = [];
			if (res.cli) badges.push(ahui.pill(_('CLI ready'), 'ok'));
			else if (lastDiag) badges.push(ahui.pill(_('CLI missing'), 'err'));

			updatedBadge.textContent = lastUpdated
				? _('Updated %s · 5s refresh').format(lastUpdated.toLocaleTimeString())
				: _('Awaiting initial read');

			dom.content(headerHost, [ahui.header(_('Optical Diagnostics'), {
				icon: 'radio',
				subtitle: _('PON optical telemetry, BOSA DDMI readings, carrier recovery counters, PCS link state, and OLT ToD/PTP sync diagnostics.'),
				badges: badges,
				actions: [updatedBadge, refreshBtn, downloadBtn]
			})]);

			var ponCard = ahui.card(_('PON Link Summary'), [
				E('div', { 'class': 'ah-grid ah-grid-4' }, [
					E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
						E('span', { 'class': 'ah-field-label' }, _('Active Protocol')),
						E('span', { 'class': 'ah-num', style: 'font-weight:600;font-size:15px' }, st ? (MODE_LABELS[st.mode] || '-') : '-')
					]),
					E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
						E('span', { 'class': 'ah-field-label' }, _('RX / TX Power')),
						E('span', { 'class': 'ah-num', style: 'font-weight:600;font-size:15px' }, b ? (ahui.fmtDbm(b.rx_dbm) + ' / ' + ahui.fmtDbm(b.tx_dbm)) : '-')
					]),
					E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
						E('span', { 'class': 'ah-field-label' }, _('Module Temperature')),
						E('span', { 'class': 'ah-num', style: 'font-weight:600;font-size:15px' }, (b && isNum(b.temperature_c)) ? b.temperature_c.toFixed(1) + ' °C' : '-')
					]),
					E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
						E('span', { 'class': 'ah-field-label' }, _('xPON Recovery State')),
						E('div', {}, [rv
							? ahui.pill(faultTotal === 0 ? _('Clean') : _('%d events').format(faultTotal), faultTotal === 0 ? 'ok' : 'warn')
							: ahui.pill(_('Unavailable'), '')])
					])
				])
			], { icon: 'radio', compact: true });

			var toolsCard = ahui.card(_('Diagnostic Tools'), [
				E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap' }, [
					ahui.button(_('Download Snapshot'), {
						icon: 'download',
						kind: 'primary',
						small: true,
						onClick: function() { downloadBtn.click(); }
					}),
					E('a', { 'class': 'ah-btn ah-btn-sm', href: L.url('admin/system/airoha-hw') }, [
						ahui.icon('shield', 14),
						document.createTextNode(_('Hardware Health & Protection'))
					]),
					E('a', { 'class': 'ah-btn ah-btn-sm', href: L.url('admin/network/airoha_accel/offload') }, [
						ahui.icon('zap', 14),
						document.createTextNode(_('Hardware Acceleration'))
					]),
					E('a', { 'class': 'ah-btn ah-btn-sm', href: L.url('admin/status/logs') }, [
						ahui.icon('terminal', 14),
						document.createTextNode(_('System Log'))
					]),
					E('a', { 'class': 'ah-btn ah-btn-sm', href: L.url('admin/network/diagnostics') }, [
						ahui.icon('globe', 14),
						document.createTextNode(_('Ping / Traceroute / DNS'))
					])
				]),
				E('div', { 'class': 'ah-field-help' }, _('The snapshot contains only runtime telemetry read by this page and excludes LOID, passwords, and factory secrets.'))
			], { icon: 'sliders', compact: true });

			/* 80-bit Central ToD PTP live details */
			var ptp = hwp.ptp || {};
			var ptpKids = [];
			if (ptp.available) {
				var devText = [ptp.dev_ptp0 ? '/dev/ptp0' : null, ptp.dev_pps0 ? '/dev/pps0' : null].filter(Boolean).join(' · ') || '-';
				ptpKids.push(ahui.kvList([
					[_('PTP Hardware Clock'), ptp.clock_name || '-', 'ah-mono'],
					[_('Kernel Devices'), E('span', { 'class': 'ah-row', style: 'gap:6px' }, [
						ahui.pill(ptp.dev_ptp0 && ptp.dev_pps0 ? _('PTP + 1PPS Ready') : _('Partial'), (ptp.dev_ptp0 && ptp.dev_pps0) ? 'ok' : 'warn'),
						E('span', { 'class': 'ah-mono' }, [devText])
					])],
					[_('Active Clock Source'), ahui.pill(ptp.source === 'pon' ? _('PON OLT Sync (pon)') : _('Software Free-Run (sw)'), ptp.source === 'pon' ? 'ok' : 'accent')],
					[_('Max Frequency Adjust'), isNum(ptp.max_adjustment) ? ('±' + ahui.fmtNum(ptp.max_adjustment) + ' ppb') : '-', 'ah-num'],
					[_('1PPS Pulse Width / IRQs'), (isNum(ptp.pps_width) ? (ptp.pps_width / 1e6).toFixed(1) + ' ms' : '-') + ' · PPS ' + (isNum(ptp.pps_irqs) ? ptp.pps_irqs : '-') + ' · IRQ ' + (isNum(ptp.irq_count) ? ptp.irq_count : '-'), 'ah-num ah-mono']
				]));
				var slvs = Array.isArray(ptp.slaves) ? ptp.slaves : [];
				if (slvs.length) {
					ptpKids.push(E('div', { style: 'margin-top:10px' }, [
						ahui.table([
							{ key: 'name', label: _('Slave Domain'), mono: true },
							{ key: 'rx', label: _('RX Offset'), numeric: true },
							{ key: 'tx', label: _('TX Offset'), numeric: true },
							{ key: 'raw', label: _('Raw Reg'), mono: true }
						], slvs.map(function(s) {
							return {
								name: 'slv' + s.index + ' (' + s.name + ')',
								rx: String(s.rx_ofs),
								tx: String(s.tx_ofs),
								raw: s.raw || '-'
							};
						}))
					]));
				}
			} else {
				ptpKids.push(ahui.notice(_('80-bit Central ToD PTP subsystem not present.'), ''));
			}
			dom.content(ptpLiveHost, ptpKids);

			var bosaCard = ahui.card(_('BOSA Optical Telemetry'), [
				b ? ahui.kvList([
					[_('Vendor'), b.vendor || '-'],
					[_('Temperature'), isNum(b.temperature_c) ? b.temperature_c.toFixed(1) + ' °C' : '-', 'ah-num'],
					[_('Voltage'), isNum(b.voltage_v) ? b.voltage_v.toFixed(3) + ' V' : '-', 'ah-num'],
					[_('Bias current'), isNum(b.bias_ma) ? b.bias_ma.toFixed(2) + ' mA' : '-', 'ah-num'],
					[_('TX power'), ahui.fmtDbm(b.tx_dbm), 'ah-num'],
					[_('RX power'), ahui.fmtDbm(b.rx_dbm), 'ah-num'],
					[_('TX disable'), typeof b.tx_disable === 'boolean' ? ahui.pill(b.tx_disable ? _('Disabled') : _('Active'), b.tx_disable ? 'warn' : 'ok') : '-']
				]) : E('div', { 'class': 'ah-empty' }, _('BOSA optical telemetry unavailable.'))
			], { icon: 'radio' });

			function cntSpan(v) {
				var n = Number(v) || 0;
				return E('span', { 'class': 'ah-num ah-mono', style: n > 0 ? 'color:var(--ah-warn);font-weight:600' : '' }, fmtInt(n));
			}
			var recoveryCard = ahui.card(_('Carrier Recovery Counters'), [
				rv ? ahui.kvList([
					['epon_reopens', cntSpan(rv.epon_reopens)],
					['epon_strikes', cntSpan(rv.epon_strikes)],
					['epon_fe_resets', cntSpan(rv.epon_fe_resets)],
					['epon_mac_errs', cntSpan(rv.epon_mac_errs)],
					['epon_fifo_ovrn', cntSpan(rv.epon_fifo_ovrn)],
					['epon_mac_resets', cntSpan(rv.epon_mac_resets)],
					['epon_int2_latched', E('span', { 'class': 'ah-mono', style: (rv.epon_int2_latched && rv.epon_int2_latched !== '0x00000000') ? 'color:var(--ah-warn);font-weight:600' : '' }, String(rv.epon_int2_latched || '0x00000000'))],
					['xg_mbi_overruns', cntSpan(rv.xg_mbi_overruns)],
					['xg_mbi_resets', cntSpan(rv.xg_mbi_resets)],
					['xg_mbi_reranges', cntSpan(rv.xg_mbi_reranges)],
					['xg_tx_resyncs', cntSpan(rv.xg_tx_resyncs)],
					['xg_mac_errs', cntSpan(rv.xg_mac_errs)],
					['xg_fifo_latched', E('span', { 'class': 'ah-mono', style: (rv.xg_fifo_latched && rv.xg_fifo_latched !== '0x00000000') ? 'color:var(--ah-warn);font-weight:600' : '' }, String(rv.xg_fifo_latched || '0x00000000'))],
					['tx_timeouts', cntSpan(rv.tx_timeouts)],
					['gdm2_p2_iq', rv.gdm2_p2_iq != null ? E('span', { 'class': 'ah-num ah-mono' }, fmtInt(rv.gdm2_p2_iq)) : '-'],
					['gdm2_mbi_terms', rv.gdm2_mbi_terms != null ? cntSpan(rv.gdm2_mbi_terms) : '-'],
					['gdm2_retires', rv.gdm2_retires != null ? cntSpan(rv.gdm2_retires) : '-'],
					['gdm2_iq_stalls', rv.gdm2_iq_stalls != null ? cntSpan(rv.gdm2_iq_stalls) : '-'],
					['gdm2_pse_resets', rv.gdm2_pse_resets != null ? cntSpan(rv.gdm2_pse_resets) : '-'],
					[_('EPON recovery'), rv.epon_recovery === 1 ? ahui.pill(_('Enabled'), 'ok') : ahui.pill(_('Disabled'), '')],
					[_('XG MBI recovery'), rv.xg_mbi_recovery === 1 ? ahui.pill(_('Enabled'), 'ok') : ahui.pill(_('Disabled'), '')],
					[_('GDM2 IQ watchdog'), rv.gdm2_iq_wdog == null ? ahui.pill(_('Kernel update required'), '') : (rv.gdm2_iq_wdog === 1 ? ahui.pill(_('Enabled'), 'ok') : ahui.pill(_('Disabled'), ''))]
				]) : E('div', { 'class': 'ah-empty' }, _('recovery_status unavailable.'))
			], { icon: 'shield' });

			var pcsData = (res.pcs && res.pcs.ok && res.pcs.data) ? res.pcs.data : null;
			var pcsBody;
			if (pcsData && Array.isArray(pcsData.ports)) {
				pcsBody = ahui.table([
					{ key: 'port', label: _('Port'), mono: true },
					{ key: 'link', label: _('Link') },
					{ key: 'speed', label: _('Speed'), numeric: true },
					{ key: 'ra', label: _('Rate Adapt') },
					{ key: 'resets', label: _('Global Resets'), numeric: true }
				], pcsData.ports.map(function(pt) {
					return {
						port: 'pcs' + pt.port,
						link: ahui.pill(pt.link ? _('Up') : _('Down'), pt.link ? 'ok' : ''),
						speed: (isNum(pt.speed_mbps) && pt.speed_mbps > 0)
							? (pt.speed_mbps >= 1000 ? (pt.speed_mbps / 1000) + ' Gbps' : pt.speed_mbps + ' Mbps')
							: '-',
						ra: pt.rate_adaptation ? _('On') : _('Off'),
						resets: cntSpan(pt.global_digital_reset_count || 0)
					};
				}), { emptyText: _('No PCS ports reported.') });
			} else if (pcsData) {
				pcsBody = renderKvObject(pcsData);
			} else {
				pcsBody = E('div', { 'class': 'ah-empty' }, (res.pcs && res.pcs.error) || _('Unavailable'));
			}
			dom.content(pcsHost, [pcsBody]);

			var rawPre = E('pre', {
				'class': 'ah-mono',
				style: 'margin:0;padding:12px;font-size:12px;overflow-x:auto;background:var(--ah-elevated);border-radius:10px;max-height:320px;color:var(--ah-text)'
			}, [JSON.stringify({
				caps: res.caps,
				bosa: res.bosa,
				recovery: res.recovery,
				pcs: res.pcs,
				fe: res.fe,
				ptp: hwp.ptp || null
			}, null, 2)]);

			var rawFold = ahui.fold(
				_('Driver & Protocol State'),
				'pon-diag-raw-v2',
				[rawPre, E('div', { 'class': 'ah-field-help', style: 'margin-top:8px' }, _('Excludes passwords, LOID, and factory secrets.'))],
				{ icon: 'terminal', defaultOpen: false }
			);

			dom.content(liveTopHost, [
				E('div', { 'class': 'ah-stack', style: 'gap:16px' }, [
					ponCard,
					toolsCard,
					E('div', { 'class': 'ah-grid ah-grid-2' }, [bosaCard, recoveryCard])
				])
			]);

			dom.content(liveBottomHost, [
				E('div', { 'class': 'ah-stack', style: 'gap:16px' }, [
					rawFold
				])
			]);
		}

		function refresh() {
			if (pending) return pending;
			refreshBtn.disabled = true;
			pending = Promise.all([
				callSafe(callDiagnostics),
				callSafe(callOptical)
			]).then(function(res) {
				if (res[0] && !res[0].__rpcError) lastDiag = res[0];
				if (res[1] && !res[1].__rpcError) lastOpt = res[1];
				if ((res[0] && !res[0].__rpcError) || (res[1] && !res[1].__rpcError)) {
					lastUpdated = new Date();
					if (lastDiag)
						ahui.cacheSet(PON_DIAG_CACHE_KEY, { diag: lastDiag, opt: lastOpt });
				}
				renderAll();
			}).finally(function() {
				pending = null;
				refreshBtn.disabled = false;
			});
			return pending;
		}

		refreshBtn.addEventListener('click', refresh);
		renderAll();
		if (fromCache)
			refresh();
		poll.add(function() {
			if (typeof document !== 'undefined' && document.hidden)
				return;
			return refresh();
		}, 5);
		ahui.onVisible(function() { refresh(); });

		return ahui.page([
			headerHost,
			liveTopHost,
			E('div', { 'class': 'ah-grid ah-grid-2' }, [pcsCard, ptpCard]),
			liveBottomHost
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
