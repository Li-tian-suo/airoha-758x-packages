// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha xPON — Hardware Diagnostics.
// PON summary card, Diagnostic Tools bar, EIP-93 crypto, thermal/hwmon,
// carrier recovery counters, FE/PCS/BOSA telemetry, and collapsible raw snapshot.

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

return view.extend({
	load: function() {
		return Promise.all([
			callSafe(callDiagnostics),
			callSafe(callOptical)
		]);
	},

	render: function(loaded) {
		var lastDiag = (loaded && loaded[0] && !loaded[0].__rpcError) ? loaded[0] : null;
		var lastOpt = (loaded && loaded[1] && !loaded[1].__rpcError) ? loaded[1] : null;
		var lastUpdated = (lastDiag || lastOpt) ? new Date() : null;
		var pending = null;

		var headerHost = E('div', {});
		var liveHost = E('div', {});
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);
		var refreshBtn = ahui.button(_('Refresh'), { icon: 'refresh', small: true });
		var downloadBtn = ahui.button(_('Download Snapshot'), { icon: 'download', kind: 'primary', small: true });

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

			var badges = [];
			if (res.cli) badges.push(ahui.pill(_('CLI ready'), 'ok'));
			else if (lastDiag) badges.push(ahui.pill(_('CLI missing'), 'err'));

			updatedBadge.textContent = lastUpdated
				? _('Updated %s · 5s refresh').format(lastUpdated.toLocaleTimeString())
				: _('Awaiting initial read');

			dom.content(headerHost, [ahui.header(_('Diagnostics'), {
				icon: 'activity',
				subtitle: _('Preserves raw telemetry, EIP-93 counters, thermal sensors, and recovery counters for troubleshooting line issues.'),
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
						E('span', { 'class': 'ah-field-label' }, _('Laser Interlock')),
						E('div', {}, [(b && typeof b.tx_disable === 'boolean')
							? ahui.pill(b.tx_disable ? _('Shut Off') : _('Allowed'), b.tx_disable ? 'warn' : 'ok')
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

			var c = (res.eip93 && res.eip93.ok && res.eip93.data) ? res.eip93.data : null;
			var ths = Array.isArray(res.thermals) ? res.thermals : [];
			var peakTemp = null;
			ths.forEach(function(t) {
				if (isNum(t.temp_c) && (peakTemp === null || t.temp_c > peakTemp))
					peakTemp = t.temp_c;
			});
			var p = (res.ppe && res.ppe.ok && res.ppe.data) ? res.ppe.data : null;
			var rv = (res.recovery && res.recovery.ok && res.recovery.data) ? res.recovery.data : null;
			var faultTotal = 0;
			if (rv) {
				['epon_strikes', 'xg_mbi_overruns', 'tx_timeouts'].forEach(function(k) {
					if (isNum(Number(rv[k]))) faultTotal += Number(rv[k]);
				});
			}

			var cryptoOps = c && isNum(c.ops_enc) && isNum(c.ops_dec) ? ahui.fmtNum(c.ops_enc + c.ops_dec) : '-';
			var katBadge = c && typeof c.kat_passed === 'boolean'
				? ahui.pill(c.kat_passed ? _('KAT Pass') : _('KAT Fail'), c.kat_passed ? 'ok' : 'err')
				: ahui.pill(_('Unavailable'), '');
			var tempTone = peakTemp == null ? '' : (peakTemp >= 85 ? 'err' : (peakTemp >= 75 ? 'warn' : 'ok'));

			var kpiGrid = ahui.kpiGrid([
				ahui.kpiCard({
					label: _('EIP-93 Hardware Crypto'),
					value: cryptoOps,
					badge: katBadge,
					sub: c ? (_('Timeouts') + ': ' + (isNum(c.timeouts) ? c.timeouts : '-')) : _('Node not present')
				}),
				ahui.kpiCard({
					label: _('Thermal Peak'),
					value: peakTemp != null ? peakTemp.toFixed(1) : '-',
					unit: peakTemp != null ? '°C' : '',
					icon: 'thermometer',
					bar: ahui.capacityBar(peakTemp != null ? Math.min(100, peakTemp) : 0, 100, {
						label: _('Thermal budget'),
						rightText: peakTemp != null ? peakTemp.toFixed(1) + ' / 100 °C' : '-',
						tone: tempTone
					}),
					sub: ths.length + ' ' + _('zones reported')
				}),
				ahui.kpiCard({
					label: _('PPE Active Flows'),
					value: (p && isNum(p.entries)) ? ahui.fmtNum(p.entries) : '-',
					icon: 'cpu',
					sub: p && isNum(p.unbind_age) ? (_('Unbind age') + ' ' + p.unbind_age + ' s') : _('No PPE summary')
				}),
				ahui.kpiCard({
					label: _('xPON Recovery State'),
					value: rv ? String(faultTotal) : '-',
					badge: rv ? ahui.pill(faultTotal === 0 ? _('Clean') : _('Events'), faultTotal === 0 ? 'ok' : 'warn') : ahui.pill(_('Unavailable'), ''),
					sub: rv ? _('Strikes, overruns, timeouts') : _('No recovery_status')
				})
			], 4);

			var cryptoCard = ahui.card(_('EIP-93 Hardware Crypto'), [
				c ? ahui.kvList([
					[_('Self-test (KAT)'), typeof c.kat_passed === 'boolean' ? ahui.pill(c.kat_passed ? _('Pass') : _('Fail'), c.kat_passed ? 'ok' : 'err') : '-'],
					[_('Encrypt operations'), isNum(c.ops_enc) ? ahui.fmtNum(c.ops_enc) : '-', 'ah-num'],
					[_('Decrypt operations'), isNum(c.ops_dec) ? ahui.fmtNum(c.ops_dec) : '-', 'ah-num'],
					[_('Timeouts'), isNum(c.timeouts) ? ahui.fmtNum(c.timeouts) : '-', 'ah-num'],
					[_('Sysfs path'), c.path || '1fb70000.crypto', 'ah-mono']
				]) : ahui.notice(_('EIP-93 sysfs node not present on this platform.'), '')
			], { icon: 'lock', subtitle: '1fb70000.crypto' });

			var thermalCard = ahui.card(_('Thermal Zones'), [
				ths.length ? E('div', { 'class': 'ah-stack', style: 'gap:12px' }, ths.map(function(t) {
					var tc = isNum(t.temp_c) ? t.temp_c : 0;
					var tn = isNum(t.temp_c) ? (tc >= 85 ? 'err' : (tc >= 75 ? 'warn' : 'ok')) : '';
					return ahui.capacityBar(Math.min(100, tc), 100, {
						label: t.type || t.zone,
						rightText: isNum(t.temp_c) ? t.temp_c.toFixed(1) + ' °C' : '-',
						tone: tn
					});
				})) : E('div', { 'class': 'ah-empty' }, _('No thermal zones reported.'))
			], { icon: 'thermometer' });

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
					['xg_mbi_overruns', cntSpan(rv.xg_mbi_overruns)],
					['xg_mbi_resets', cntSpan(rv.xg_mbi_resets)],
					['tx_timeouts', cntSpan(rv.tx_timeouts)],
					[_('EPON recovery'), rv.epon_recovery === 1 ? ahui.pill(_('Enabled'), 'ok') : ahui.pill(_('Disabled'), '')],
					[_('XG MBI recovery'), rv.xg_mbi_recovery === 1 ? ahui.pill(_('Enabled'), 'ok') : ahui.pill(_('Disabled'), '')]
				]) : E('div', { 'class': 'ah-empty' }, _('recovery_status unavailable.'))
			], { icon: 'shield' });

			var feCard = ahui.card(_('Frame Engine (FE)'), [
				res.fe && res.fe.ok ? renderKvObject(res.fe.data) : E('div', { 'class': 'ah-empty' }, (res.fe && res.fe.error) || _('Unavailable'))
			], { icon: 'cpu' });

			var pcsCard = ahui.card(_('PCS Status'), [
				res.pcs && res.pcs.ok ? renderKvObject(res.pcs.data) : E('div', { 'class': 'ah-empty' }, (res.pcs && res.pcs.error) || _('Unavailable'))
			], { icon: 'activity' });

			var hwm = Array.isArray(res.hwmon) ? res.hwmon : [];
			var hwmonCard = ahui.card(_('Board hwmon Sensors'), [
				ahui.table([
					{ key: 'chip', label: _('Chip') },
					{ key: 'label', label: _('Channel') },
					{ key: 'value', label: _('Reading'), numeric: true }
				], hwm.map(function(h) {
					return {
						chip: h.chip || '-',
						label: h.label || '-',
						value: isNum(h.value) ? (h.value.toFixed(2) + (h.unit ? ' ' + h.unit : '')) : '-'
					};
				}), { emptyText: _('No hwmon sensor inputs reported.') })
			], { icon: 'chart' });

			var ppeCard = ahui.card(_('PPE Flow Summary'), [
				p ? ahui.kvList([
					[_('Total entries'), isNum(p.entries) ? ahui.fmtNum(p.entries) : '-', 'ah-num'],
					[_('SRAM entries'), isNum(p.sram_entries) ? ahui.fmtNum(p.sram_entries) : '-', 'ah-num'],
					[_('DRAM entries'), isNum(p.dram_entries) ? ahui.fmtNum(p.dram_entries) : '-', 'ah-num'],
					[_('Unbind age'), isNum(p.unbind_age) ? p.unbind_age + ' s' : '-', 'ah-num']
				]) : E('div', { 'class': 'ah-empty' }, _('PPE overview unavailable.'))
			], { icon: 'layers' });

			var rawPre = E('pre', {
				'class': 'ah-mono',
				style: 'margin:0;padding:12px;font-size:12px;overflow-x:auto;background:var(--ah-elevated);border-radius:10px;max-height:320px;color:var(--ah-text)'
			}, [JSON.stringify({
				caps: res.caps,
				fe: res.fe,
				pcs: res.pcs,
				qdma: res.qdma,
				eip93: res.eip93,
				recovery: res.recovery
			}, null, 2)]);

			var rawFold = ahui.fold(
				_('Driver & Protocol State'),
				'pon-diag-raw',
				[rawPre, E('div', { 'class': 'ah-field-help', style: 'margin-top:8px' }, _('Excludes passwords, LOID, and factory secrets.'))],
				{ icon: 'terminal', defaultOpen: true }
			);

			dom.content(liveHost, [
				E('div', { 'class': 'ah-stack', style: 'gap:16px' }, [
					ponCard,
					toolsCard,
					kpiGrid,
					E('div', { 'class': 'ah-grid ah-grid-2' }, [cryptoCard, thermalCard]),
					E('div', { 'class': 'ah-grid ah-grid-2' }, [bosaCard, recoveryCard]),
					E('div', { 'class': 'ah-grid ah-grid-2' }, [feCard, pcsCard]),
					E('div', { 'class': 'ah-grid ah-grid-2' }, [hwmonCard, ppeCard]),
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
				if ((res[0] && !res[0].__rpcError) || (res[1] && !res[1].__rpcError))
					lastUpdated = new Date();
				renderAll();
			}).finally(function() {
				pending = null;
				refreshBtn.disabled = false;
			});
			return pending;
		}

		refreshBtn.addEventListener('click', refresh);
		renderAll();
		poll.add(refresh, 5);

		return ahui.page([headerHost, liveHost]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
