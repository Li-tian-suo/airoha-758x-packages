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

var callSerdesScan = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'serdesScan',
	params: ['pcs', 'lane', 'mode', 'eye_step']
});

var callPtpControl = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'ptpControl',
	params: ['action', 'source', 'pps_width']
});

var callFaultLogControl = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'faultLogControl',
	params: ['action', 'note', 'enabled']
});

var FAULT_CAT_LABELS = {
	xpon_mbi: 'XG-PON MBI',
	xpon_epon: 'EPON MAC',
	xpon_tx_timeout: 'PON TX Timeout',
	xpon_link_drop: 'PON Link Drop',
	fe_gdm2: 'FE / GDM2',
	bus_fault: 'PBUS / RBUS',
	npu_crypto: 'NPU / Crypto',
	thermal: 'Thermal',
	kernel_fault: 'Kernel Fault',
	pstore_crash: 'Pstore Crash',
	manual: 'Manual'
};

function fmtBytes(n) {
	if (!isNum(n) || n < 0) return '-';
	if (n < 1024) return n + ' B';
	if (n < 1024 * 1024) return (n / 1024).toFixed(1) + ' KB';
	return (n / (1024 * 1024)).toFixed(2) + ' MB';
}

function fmtUptimeShort(sec) {
	if (!isNum(sec) || sec < 0) return '-';
	var d = Math.floor(sec / 86400);
	var h = Math.floor((sec % 86400) / 3600);
	var m = Math.floor((sec % 3600) / 60);
	var s = Math.floor(sec % 60);
	if (d > 0) return d + 'd ' + h + 'h ' + m + 'm';
	if (h > 0) return h + 'h ' + m + 'm';
	if (m > 0) return m + 'm ' + s + 's';
	return s + 's';
}

function fmtIsoLocal(ts) {
	if (!ts) return '-';
	var d = new Date(ts);
	if (isNaN(d.getTime())) return String(ts);
	return d.toLocaleString();
}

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

function drawEyeCanvas(canvas, eye) {
	var ctx = canvas.getContext('2d');
	if (!ctx) return;
	var w = canvas.width;
	var h = canvas.height;
	ctx.fillStyle = '#0b1120';
	ctx.fillRect(0, 0, w, h);

	var rows = (eye && Array.isArray(eye.rows)) ? eye.rows : [];
	if (!rows.length) {
		ctx.fillStyle = '#94a3b8';
		ctx.font = '13px monospace';
		ctx.textAlign = 'center';
		ctx.fillText(_('No 2D eye diagram captured yet'), w / 2, h / 2);
		return;
	}

	var padL = 48;
	var padR = 16;
	var padT = 26;
	var padB = 28;
	var plotW = w - padL - padR;
	var plotH = h - padT - padB;
	var nRows = rows.length;
	var nCols = rows[0].cells ? rows[0].cells.length : 0;
	if (!nCols) return;

	var cellW = plotW / nCols;
	var cellH = plotH / nRows;
	var colors = {
		' ': '#10b981',
		'.': '#38bdf8',
		':': '#facc15',
		'+': '#f97316',
		'#': '#ef4444',
		'?': '#334155'
	};

	for (var r = 0; r < nRows; r++) {
		var cells = rows[r].cells || '';
		var y0 = padT + r * cellH;
		for (var c = 0; c < nCols; c++) {
			var ch = cells.charAt(c);
			var x0 = padL + c * cellW;
			ctx.fillStyle = colors[ch] || '#475569';
			ctx.fillRect(x0, y0, Math.ceil(cellW), Math.ceil(cellH));
			if (ch === '?') {
				ctx.strokeStyle = 'rgba(148,163,184,0.22)';
				ctx.lineWidth = 1;
				ctx.strokeRect(x0 + 0.5, y0 + 0.5, Math.max(1, cellW - 1), Math.max(1, cellH - 1));
			}
		}
	}

	/* Plot frame & center crosshairs */
	ctx.strokeStyle = 'rgba(148,163,184,0.45)';
	ctx.lineWidth = 1;
	ctx.strokeRect(padL + 0.5, padT + 0.5, plotW - 1, plotH - 1);

	ctx.save();
	ctx.setLineDash([4, 4]);
	ctx.strokeStyle = 'rgba(226,232,240,0.45)';
	ctx.beginPath();
	ctx.moveTo(padL + plotW / 2, padT);
	ctx.lineTo(padL + plotW / 2, padT + plotH);
	ctx.moveTo(padL, padT + plotH / 2);
	ctx.lineTo(padL + plotW, padT + plotH / 2);
	ctx.stroke();
	ctx.restore();

	/* Title */
	ctx.fillStyle = '#e2e8f0';
	ctx.font = '600 12px monospace';
	ctx.textAlign = 'left';
	ctx.fillText(
		(eye.pcs || '') + ' · lane' + (eye.lane != null ? eye.lane : 0) +
		' · step=' + (eye.step || 8) +
		' · open=' + (eye.open_points || 0) + '/' + (eye.total_points || 0) +
		' (' + (eye.open_pct || 0) + '%)',
		padL, 17
	);

	/* Y-axis DAC ticks */
	ctx.fillStyle = '#94a3b8';
	ctx.font = '11px monospace';
	ctx.textAlign = 'right';
	var yIdxList = [0, Math.floor(nRows / 4), Math.floor(nRows / 2), Math.floor((nRows * 3) / 4), nRows - 1];
	var seenY = {};
	yIdxList.forEach(function(idx) {
		if (idx < 0 || idx >= nRows || seenY[idx]) return;
		seenY[idx] = true;
		var rv = rows[idx].y;
		var lbl = (rv > 0 ? '+' : '') + rv;
		ctx.fillText(lbl, padL - 6, padT + idx * cellH + cellH / 2 + 4);
	});

	/* X-axis UI phase ticks */
	ctx.textAlign = 'center';
	['0 UI', '0.25 UI', '0.50 UI', '0.75 UI', '1.00 UI'].forEach(function(lbl, i) {
		var tx = padL + (plotW * i) / 4;
		ctx.fillText(lbl, tx, padT + plotH + 17);
	});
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
		var liveTopHost = E('div', {});
		var liveBottomHost = E('div', {});
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);
		var refreshBtn = ahui.button(_('Refresh'), { icon: 'refresh', small: true });
		var downloadBtn = ahui.button(_('Download Snapshot'), { icon: 'download', kind: 'primary', small: true });

		/* Persistent Fault Blackbox (Flash) interactive state & controls */
		var faultState = { busy: false, error: null, notice: null, expandedId: null };
		var faultMetaHost = E('div', {});
		var faultNoticeHost = E('div', {});
		var faultTableHost = E('div', {});
		var faultDetailHost = E('div', {});
		var faultActionPill = E('span', { 'class': 'ah-row' });
		var btnFaultSnap = ahui.button(_('Capture Snapshot'), { small: true, kind: 'primary', icon: 'plus', disabled: !L.hasViewPermission() });
		var btnFaultToggle = ahui.button(_('Pause Recording'), { small: true, icon: 'power', disabled: !L.hasViewPermission() });
		var btnFaultDl = ahui.button(_('Download Blackbox JSONL'), { small: true, icon: 'download' });
		var btnFaultClear = ahui.button(_('Clear History'), { small: true, icon: 'trash', disabled: !L.hasViewPermission() });

		function setFaultBusy(flag, msg) {
			faultState.busy = flag;
			var fl = (lastDiag && lastDiag.fault_log) ? lastDiag.fault_log : null;
			var installed = !!(fl && fl.installed);
			var dis = flag || !L.hasViewPermission() || !installed;
			btnFaultSnap.disabled = dis;
			btnFaultToggle.disabled = dis;
			btnFaultClear.disabled = dis || !(fl && fl.entries_total > 0);
			btnFaultDl.disabled = flag || !(fl && Array.isArray(fl.entries) && fl.entries.length > 0);
			dom.content(faultActionPill, msg ? [ahui.pill(msg, flag ? 'accent' : '')] : []);
		}

		function renderFaultDetail(entries) {
			if (faultState.expandedId == null || !Array.isArray(entries)) {
				dom.content(faultDetailHost, []);
				return;
			}
			var item = null;
			for (var i = 0; i < entries.length; i++) {
				if (entries[i] && entries[i].id === faultState.expandedId) {
					item = entries[i];
					break;
				}
			}
			if (!item) {
				faultState.expandedId = null;
				dom.content(faultDetailHost, []);
				return;
			}

			var sevTone = item.severity === 'crit' ? 'err'
				: (item.severity === 'err' ? 'err'
				: (item.severity === 'warn' ? 'warn' : 'accent'));
			var kv = [
				[_('Timestamp / Uptime'), fmtIsoLocal(item.ts) + ' · up ' + fmtUptimeShort(item.uptime_s) + ' · boot ' + (item.boot_id || '-'), 'ah-mono'],
				[_('Kernel'), item.kernel || '-', 'ah-mono'],
				[_('Trigger'), item.trigger || '-', 'ah-mono'],
				[_('Message'), item.message || '-', 'ah-mono']
			];
			if (item.deltas && typeof item.deltas === 'object' && Object.keys(item.deltas).length) {
				var dParts = Object.keys(item.deltas).map(function(k) {
					var v = item.deltas[k];
					return typeof v === 'number' ? (k + ' +' + v) : (k + '=' + v);
				});
				kv.push([_('Counter Deltas'), dParts.join(', '), 'ah-mono']);
			}
			if (item.pon && typeof item.pon === 'object' && Object.keys(item.pon).length) {
				var p = item.pon;
				var pParts = [];
				if (p.mode != null) pParts.push('mode=' + (MODE_LABELS[p.mode] || p.mode));
				if (p.line_state != null) pParts.push('line_state=' + p.line_state);
				if (p.ploam_state != null) pParts.push('ploam=' + p.ploam_state);
				if (p.operstate) pParts.push('pon0=' + p.operstate);
				if (p.rx_packets != null || p.tx_packets != null)
					pParts.push('rx=' + fmtInt(p.rx_packets) + ' tx=' + fmtInt(p.tx_packets) + ' err=' + fmtInt((p.rx_errors || 0) + (p.tx_errors || 0)));
				kv.push([_('PON State'), pParts.join(' · '), 'ah-mono']);
			}
			if (item.recovery && typeof item.recovery === 'object') {
				var rParts = [];
				Object.keys(item.recovery).forEach(function(k) {
					var v = item.recovery[k];
					if (k === 'mode' || k === 'line_state' || k === 'ploam_state' || k === 'onu_id' || k === 'tx_disable' || k === 'parked' || k === 'epon_recovery' || k === 'xg_mbi_recovery')
						return;
					if ((typeof v === 'number' && v > 0) ||
					    (typeof v === 'string' && v !== '0x00000000' && v !== '0') ||
					    k === 'gdm2_p2_iq' || k === 'gdm2_iq_wdog')
						rParts.push(k + '=' + v);
				});
				if (rParts.length)
					kv.push([_('Recovery Snapshot'), rParts.join(' · '), 'ah-mono']);
			}
			if (item.bus && isNum(item.bus.fault_count) && item.bus.fault_count > 0) {
				kv.push([_('PBUS / RBUS Fault'), 'count=' + item.bus.fault_count + ' addr=' + (item.bus.last_fault_addr || '-') + ' pratir=' + (item.bus.last_pratir || '-'), 'ah-mono']);
			}
			var sysParts = [];
			if (isNum(item.peak_temp_c)) sysParts.push(item.peak_temp_c.toFixed(1) + ' °C (' + (item.peak_zone || '-') + ')');
			if (isNum(item.mem_avail_kb)) sysParts.push(_('Free RAM') + ' ' + Math.round(item.mem_avail_kb / 1024) + ' MB');
			if (item.loadavg) sysParts.push('load ' + item.loadavg);
			if (isNum(item.suppressed) && item.suppressed > 0) sysParts.push(_('Suppressed prior hits') + ': ' + item.suppressed);
			if (sysParts.length)
				kv.push([_('System Context'), sysParts.join(' · '), 'ah-mono']);

			var kids = [
				E('div', { 'class': 'ah-between', style: 'margin-bottom:8px;flex-wrap:wrap;gap:6px' }, [
					E('span', { 'class': 'ah-row', style: 'gap:6px;flex-wrap:wrap' }, [
						E('strong', { style: 'font-size:13px' }, [_('Incident #%d Detail').format(item.id)]),
						ahui.pill(String(item.severity || 'info').toUpperCase(), sevTone),
						ahui.pill(FAULT_CAT_LABELS[item.category] || item.category || '-', '')
					]),
					ahui.button(_('Close'), {
						small: true,
						onClick: function() {
							faultState.expandedId = null;
							renderFaultLog();
						}
					})
				]),
				ahui.kvList(kv)
			];

			if (Array.isArray(item.kmsg) && item.kmsg.length) {
				kids.push(E('div', { style: 'margin-top:10px' }, [
					E('div', { 'class': 'ah-field-label', style: 'margin-bottom:4px' }, [_('Captured Kernel Ring Context (%d lines)').format(item.kmsg.length)]),
					E('pre', {
						'class': 'ah-mono',
						style: 'margin:0;padding:10px;font-size:11.5px;line-height:1.45;overflow-x:auto;max-height:240px;background:#0b1120;color:#e2e8f0;border-radius:8px;border:1px solid var(--ah-border,#334155)'
					}, [item.kmsg.join('\n')])
				]));
			}

			dom.content(faultDetailHost, [
				E('div', {
					style: 'margin-top:10px;padding:12px;border-radius:10px;border:1px solid var(--ah-border,#334155);background:var(--ah-elevated,rgba(148,163,184,0.08))'
				}, kids)
			]);
		}

		function renderFaultLog() {
			var fl = (lastDiag && lastDiag.fault_log) ? lastDiag.fault_log : null;
			var notices = [];
			if (faultState.error) notices.push(ahui.notice(faultState.error, 'err'));
			if (faultState.notice) notices.push(ahui.notice(faultState.notice, 'ok'));
			dom.content(faultNoticeHost, notices);

			if (!fl || !fl.installed) {
				dom.content(faultMetaHost, [
					ahui.notice(_('airoha-fault-logd is not installed yet. Install package airoha-fault-logd to persist PON/FE/kernel anomalies to flash.'), 'warn')
				]);
				dom.content(faultTableHost, []);
				dom.content(faultDetailHost, []);
				if (!faultState.busy) setFaultBusy(false, '');
				return;
			}

			var budgetFull = isNum(fl.writes_today) && isNum(fl.max_writes_per_day) && fl.writes_today >= fl.max_writes_per_day;
			var statusPill = !fl.running
				? ahui.pill(_('Stopped'), 'warn')
				: (budgetFull ? ahui.pill(_('Daily Write Cap Reached'), 'warn') : ahui.pill(_('Recording (PID %d)').format(fl.pid || 0), 'ok'));

			var enabledNow = fl.config ? (fl.config.enabled !== false) : fl.running;
			btnFaultToggle.textContent = '';
			btnFaultToggle.appendChild(ahui.icon('power', 13));
			btnFaultToggle.appendChild(document.createTextNode(enabledNow ? _('Pause Recording') : _('Enable Recording')));

			dom.content(faultMetaHost, [
				ahui.kvList([
					[_('Blackbox Daemon'), statusPill],
					[_('Flash Ring Usage'), _('%d / %d entries · %s / %s').format(
						fl.entries_total || 0, fl.max_entries || 100,
						fmtBytes(fl.file_bytes || 0), fmtBytes(fl.max_bytes || 262144)
					), 'ah-mono ah-num'],
					[_('NAND Wear Guard'), _('%d / %d auto-writes today · %ds cooldown%s').format(
						fl.writes_today || 0, fl.max_writes_per_day || 100, fl.cooldown_sec || 30,
						(fl.suppressed_total > 0) ? (' · ' + fl.suppressed_total + ' ' + _('suppressed')) : ''
					), 'ah-mono ah-num'],
					[_('Last Persisted Event'), fl.last_event_ts
						? (fmtIsoLocal(fl.last_event_ts) + ' (' + (FAULT_CAT_LABELS[fl.last_event_category] || fl.last_event_category || '-') + ')')
						: _('None'), 'ah-mono']
				])
			]);

			var entries = Array.isArray(fl.entries) ? fl.entries : [];
			if (!entries.length) {
				dom.content(faultTableHost, [
					E('div', { 'class': 'ah-empty', style: 'margin-top:10px' },
						_('No hardware or PON anomalies persisted on flash yet. Events are recorded automatically with NAND wear protection.'))
				]);
			} else {
				dom.content(faultTableHost, [
					E('div', { style: 'margin-top:10px' }, [
						ahui.table([
							{ key: 'id', label: '#', mono: true },
							{ key: 'when', label: _('Time / Boot'), mono: true },
							{ key: 'cat', label: _('Severity / Category') },
							{ key: 'summary', label: _('Trigger & Summary'), mono: true },
							{ key: 'act', label: _('Detail') }
						], entries.map(function(it) {
							var tone = it.severity === 'crit' ? 'err'
								: (it.severity === 'err' ? 'err'
								: (it.severity === 'warn' ? 'warn' : 'accent'));
							var isOpen = faultState.expandedId === it.id;
							var summaryText = [it.trigger, it.message].filter(Boolean).join(' — ');
							if (summaryText.length > 110) summaryText = summaryText.slice(0, 107) + '…';
							return {
								id: '#' + it.id,
								when: E('div', { 'class': 'ah-stack', style: 'gap:2px' }, [
									E('span', {}, [fmtIsoLocal(it.ts)]),
									E('span', { style: 'font-size:11px;opacity:0.75' }, ['up ' + fmtUptimeShort(it.uptime_s) + ' · ' + (it.boot_id || '-')])
								]),
								cat: E('span', { 'class': 'ah-row', style: 'gap:4px;flex-wrap:wrap' }, [
									ahui.pill(String(it.severity || 'info').toUpperCase(), tone),
									ahui.pill(FAULT_CAT_LABELS[it.category] || it.category || '-', '')
								]),
								summary: summaryText || '-',
								act: ahui.button(isOpen ? _('Hide') : _('Inspect'), {
									small: true,
									kind: isOpen ? 'primary' : 'secondary',
									onClick: function() {
										faultState.expandedId = isOpen ? null : it.id;
										renderFaultLog();
									}
								})
							};
						}))
					])
				]);
			}
			renderFaultDetail(entries);
			if (!faultState.busy) setFaultBusy(false, '');
		}

		function triggerFaultAction(action, extra) {
			faultState.error = null;
			faultState.notice = null;
			var busyMsg = action === 'snapshot' ? _('Writing snapshot to flash…')
				: (action === 'clear' ? _('Clearing flash history…') : _('Updating blackbox service…'));
			setFaultBusy(true, busyMsg);
			callSafe(function() {
				return callFaultLogControl(
					action,
					(extra && extra.note) || '',
					(extra && extra.enabled != null) ? extra.enabled : 1
				);
			}).then(function(res) {
				setFaultBusy(false, '');
				if (!res || res.__rpcError || res.ok === false) {
					faultState.error = (res && (res.error || res.__rpcError)) || _('Blackbox RPC failed');
				} else {
					if (res.fault_log && lastDiag)
						lastDiag.fault_log = res.fault_log;
					if (action === 'snapshot' && res.entry && res.entry.id != null) {
						faultState.expandedId = res.entry.id;
						faultState.notice = _('Snapshot #%d persisted to flash.').format(res.entry.id);
					} else if (action === 'clear') {
						faultState.expandedId = null;
						faultState.notice = _('Persisted flash fault history cleared.');
					} else if (action === 'toggle') {
						faultState.notice = res.enabled ? _('Fault blackbox recording enabled.') : _('Fault blackbox recording paused.');
					}
					refresh();
				}
				renderFaultLog();
			});
		}

		btnFaultSnap.addEventListener('click', function() {
			triggerFaultAction('snapshot', { note: 'Manual snapshot via LuCI Diagnostics' });
		});
		btnFaultToggle.addEventListener('click', function() {
			var fl = (lastDiag && lastDiag.fault_log) ? lastDiag.fault_log : null;
			var enabledNow = fl && fl.config ? (fl.config.enabled !== false) : !!(fl && fl.running);
			triggerFaultAction('toggle', { enabled: enabledNow ? 0 : 1 });
		});
		btnFaultClear.addEventListener('click', function() {
			if (!window.confirm(_('Clear all persisted anomaly records from flash?')))
				return;
			triggerFaultAction('clear', {});
		});
		btnFaultDl.addEventListener('click', function() {
			var fl = (lastDiag && lastDiag.fault_log) ? lastDiag.fault_log : null;
			var entries = (fl && Array.isArray(fl.entries)) ? fl.entries.slice().reverse() : [];
			var payload = entries.map(function(e) { return JSON.stringify(e); }).join('\n') + (entries.length ? '\n' : '');
			var url = URL.createObjectURL(new Blob([payload], { type: 'application/x-ndjson;charset=utf-8' }));
			var anchor = document.createElement('a');
			anchor.href = url;
			anchor.download = 'airoha-fault-history.jsonl';
			document.body.appendChild(anchor);
			anchor.click();
			document.body.removeChild(anchor);
			setTimeout(function() { URL.revokeObjectURL(url); }, 1000);
		});

		var faultLogCard = ahui.card(_('Persistent Fault Blackbox (Flash)'), [
			faultMetaHost,
			E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap;align-items:center;margin-top:10px' }, [
				btnFaultSnap,
				btnFaultToggle,
				btnFaultDl,
				btnFaultClear,
				faultActionPill
			]),
			E('div', { 'class': 'ah-field-help' }, _('Automatically persists xPON/GDM2/FE recovery faults, PBUS/RBUS bus errors, active PON link drops, thermal trips, and kernel crashes to UBIFS flash across reboots. Excludes LOID, passwords, and factory secrets.')),
			faultNoticeHost,
			faultTableHost,
			faultDetailHost
		], { id: 'fault-blackbox', icon: 'shield', subtitle: '/etc/airoha/fault-history.jsonl' });

		/* Persistent Batch 2 (SerDes PMA) interactive state & controls */
		var serdesState = {
			selectedKey: '',
			busy: false,
			eoResult: null,
			eyeResult: null,
			prbsResult: null,
			error: null
		};
		var serdesTableHost = E('div', {});
		var serdesResultHost = E('div', {});
		var serdesEyeHost = E('div', { style: 'display:none;margin-top:10px' });
		var serdesEyeCanvas = E('canvas', {
			width: 560,
			height: 290,
			style: 'width:100%;max-width:560px;height:auto;border-radius:10px;border:1px solid var(--ah-border,#334155);background:#0b1120;display:block'
		});
		var serdesEyeMeta = E('div', { 'class': 'ah-stack', style: 'gap:6px;margin-top:8px' });
		serdesEyeHost.appendChild(serdesEyeCanvas);
		serdesEyeHost.appendChild(serdesEyeMeta);

		var serdesLaneSelect = E('select', { style: 'min-width:220px' });
		var serdesStepSelect = E('select', {}, [
			E('option', { value: '8', selected: 'selected' }, _('Step 8 (Fast · 16×16)')),
			E('option', { value: '4' }, _('Step 4 (Standard · 32×32)')),
			E('option', { value: '2' }, _('Step 2 (Fine · 64×64)'))
		]);
		var serdesStatusPill = E('span', { 'class': 'ah-row' });
		var btnEoScan = ahui.button(_('Run EO Scan'), { small: true, icon: 'activity', disabled: !L.hasViewPermission() });
		var btnOptimize = ahui.button(_('Auto-Optimize RX Peaking'), { small: true, icon: 'zap', disabled: !L.hasViewPermission() });
		var btnEye2d = ahui.button(_('Capture 2D Eye Diagram'), { small: true, kind: 'primary', icon: 'chart', disabled: !L.hasViewPermission() });
		var btnPrbsRead = ahui.button(_('PRBS Status'), { small: true, disabled: !L.hasViewPermission() });

		/* Persistent Batch 3 (Central ToD PTP & Bus Monitor) interactive state & controls */
		var ptpState = { busy: false, probeResult: null, error: null };
		var busMonHost = E('div', {});
		var ptpLiveHost = E('div', {});
		var ptpProbeHost = E('div', {});
		var ptpActionPill = E('span', { 'class': 'ah-row' });
		var btnPtpSw = ahui.button(_('Software Free-Run (sw)'), { small: true, disabled: !L.hasViewPermission() });
		var btnPtpPon = ahui.button(_('PON OLT Sync (pon)'), { small: true, disabled: !L.hasViewPermission() });
		var btnPtpProbe = ahui.button(_('Probe OLT ToD (2s)'), { small: true, kind: 'primary', icon: 'radio', disabled: !L.hasViewPermission() });

		function parseSelectedLane() {
			var val = serdesLaneSelect.value || serdesState.selectedKey;
			var parts = val ? val.split(':') : [];
			if (parts.length !== 2) return null;
			return { pcs: parts[0], lane: Number(parts[1]) || 0 };
		}

		function setSerdesBusy(flag, msg) {
			serdesState.busy = flag;
			var dis = flag || !L.hasViewPermission() || !serdesLaneSelect.options.length;
			btnEoScan.disabled = dis;
			btnOptimize.disabled = dis;
			btnEye2d.disabled = dis;
			btnPrbsRead.disabled = dis;
			dom.content(serdesStatusPill, msg ? [ahui.pill(msg, flag ? 'accent' : '')] : []);
		}

		function renderSerdesResults() {
			var kids = [];
			if (serdesState.error)
				kids.push(ahui.notice(serdesState.error, 'err'));

			if (serdesState.eoResult && serdesState.eoResult.eo) {
				var er = serdesState.eoResult;
				var eo = er.eo;
				var st = er.status || {};
				var eoTitle = er.mode === 'optimize'
					? _('RX LEQ Peaking Auto-Optimize Result (%s · lane%d)').format(er.pcs, er.lane)
					: _('EO Scan Result (%s · lane%d)').format(er.pcs, er.lane);
				kids.push(E('div', { style: 'padding:10px 12px;border-radius:10px;border:1px solid var(--ah-border,#e2e8f0);background:var(--ah-elevated,rgba(148,163,184,0.08))' }, [
					E('div', { 'class': 'ah-between', style: 'margin-bottom:8px;flex-wrap:wrap;gap:6px' }, [
						E('strong', { style: 'font-size:13px' }, [eoTitle]),
						ahui.pill(eo.eo_done ? _('EO Locked') : _('EO Not Locked'), eo.eo_done ? 'ok' : 'warn')
					]),
					ahui.kvList([
						[_('HEO / VEO'), eo.heo + ' (rdy=' + eo.heo_rdy + ') / ' + eo.veo + ' (rdy=' + eo.veo_rdy + ')', 'ah-mono ah-num'],
						[_('Eye Width (el .. er)'), eo.width + ' (' + eo.eye_el + ' .. ' + eo.eye_er + ')', 'ah-mono ah-num'],
						[_('Eye Height (eb .. eu)'), eo.height + ' (' + eo.eye_eb + ' .. ' + eo.eye_eu + ')', 'ah-mono ah-num'],
						[_('Active RX FE'), st.rx_fe || '-', 'ah-mono'],
						[_('Slicer DAC'), eo.slicer_dac || '-', 'ah-mono']
					])
				]));
			}

			if (serdesState.prbsResult && serdesState.prbsResult.prbs) {
				var pr = serdesState.prbsResult;
				var pb = pr.prbs;
				kids.push(E('div', { style: 'padding:10px 12px;border-radius:10px;border:1px solid var(--ah-border,#e2e8f0);background:var(--ah-elevated,rgba(148,163,184,0.08))' }, [
					E('div', { 'class': 'ah-between', style: 'margin-bottom:8px' }, [
						E('strong', { style: 'font-size:13px' }, [_('PRBS Telemetry (%s · lane%d)').format(pr.pcs, pr.lane)]),
						ahui.pill(pb.tx_en ? _('TX Active') : _('Read-Only Idle'), pb.tx_en ? 'warn' : 'ok')
					]),
					ahui.kvList([
						[_('Pattern'), pb.pattern || '-', 'ah-mono'],
						[_('TX Gen / RX Check'), 'tx_en=' + pb.tx_en + ' · rx_check_en=' + pb.rx_check_en, 'ah-mono'],
						[_('Compare / Done / Fail / Errors'), pb.compare + ' / ' + pb.done + ' / ' + pb.fail + ' / ' + pb.err_cnt, 'ah-mono ah-num']
					])
				]));
			}

			dom.content(serdesResultHost, kids.length ? [E('div', { 'class': 'ah-stack', style: 'gap:10px;margin-top:10px' }, kids)] : []);

			if (serdesState.eyeResult && Array.isArray(serdesState.eyeResult.rows) && serdesState.eyeResult.rows.length) {
				serdesEyeHost.style.display = 'block';
				drawEyeCanvas(serdesEyeCanvas, serdesState.eyeResult);
				var eye = serdesState.eyeResult;
				var legendItems = [
					['#10b981', _('0 err (Open)')],
					['#38bdf8', '<16'],
					['#facc15', '<256'],
					['#f97316', '<4096'],
					['#ef4444', '>=4096'],
					['#334155', _('Timeout / No Lock')]
				];
				var metaKids = [
					E('div', { 'class': 'ah-row', style: 'gap:10px;flex-wrap:wrap;font-size:12px' }, [
						ahui.pill(_('Open Eye: %d/%d (%d%%)').format(eye.open_points || 0, eye.total_points || 0, eye.open_pct || 0),
							(eye.open_pct || 0) > 0 ? 'ok' : 'warn')
					].concat(legendItems.map(function(it) {
						return E('span', { style: 'display:inline-flex;align-items:center;gap:4px' }, [
							E('i', { style: 'display:inline-block;width:10px;height:10px;border-radius:2px;background:' + it[0] }),
							it[1]
						]);
					})))
				];
				if (eye.timeout_points > 0 && eye.timeout_points >= (eye.total_points || 0)) {
					metaKids.push(ahui.notice(
						_('All %d eye-monitor points timed out (?): this lane either has no active locked 10G RX carrier or does not expose live eye-monitor samples in its current PHY mode.').format(eye.timeout_points),
						'warn'
					));
				}
				dom.content(serdesEyeMeta, metaKids);
			} else {
				serdesEyeHost.style.display = 'none';
			}
		}

		function triggerSerdes(mode) {
			var sel = parseSelectedLane();
			if (!sel) return;
			serdesState.error = null;
			var busyLabel = mode === 'eye2d' ? _('Scanning 2D Eye…')
				: (mode === 'optimize' ? _('Optimizing RX Peaking…')
				: (mode === 'prbs_status' ? _('Reading PRBS…') : _('Running EO Scan…')));
			setSerdesBusy(true, busyLabel);
			var step = Number(serdesStepSelect.value) || 8;
			callSafe(function() {
				return callSerdesScan(sel.pcs, sel.lane, mode, step);
			}).then(function(res) {
				setSerdesBusy(false, '');
				if (!res || res.__rpcError || res.ok === false) {
					serdesState.error = (res && (res.error || res.__rpcError)) || _('SerDes scan RPC failed');
				} else if (mode === 'eye2d') {
					serdesState.eyeResult = res;
				} else if (mode === 'prbs_status') {
					serdesState.prbsResult = res;
				} else {
					serdesState.eoResult = res;
					refresh();
				}
				renderSerdesResults();
			});
		}

		serdesLaneSelect.addEventListener('change', function() {
			serdesState.selectedKey = serdesLaneSelect.value;
		});
		btnEoScan.addEventListener('click', function() { triggerSerdes('eo'); });
		btnOptimize.addEventListener('click', function() { triggerSerdes('optimize'); });
		btnEye2d.addEventListener('click', function() { triggerSerdes('eye2d'); });
		btnPrbsRead.addEventListener('click', function() { triggerSerdes('prbs_status'); });

		function setPtpBusy(flag, msg) {
			ptpState.busy = flag;
			var dis = flag || !L.hasViewPermission();
			btnPtpSw.disabled = dis;
			btnPtpPon.disabled = dis;
			btnPtpProbe.disabled = dis;
			dom.content(ptpActionPill, msg ? [ahui.pill(msg, flag ? 'accent' : '')] : []);
		}

		function renderPtpProbeResult() {
			var kids = [];
			if (ptpState.error)
				kids.push(ahui.notice(ptpState.error, 'err'));
			if (ptpState.probeResult) {
				var pr = ptpState.probeResult;
				var det = pr.detected === true;
				var summary = det
					? _('OLT PON ToD / 1PPS detected! (+%d PPS IRQs, +%d ToD IRQs in %ds). You can switch clock source to pon and pair /dev/ptp0 + /dev/pps0 with chronyd as a local Stratum-1 time server.').format(pr.pps_delta || 0, pr.irq_delta || 0, pr.window_sec || 2)
					: _('No OLT PON ToD / 1PPS pulses detected during the %ds window (pon0: %s, ΔPPS=%d, ΔIRQ=%d). This usually means PON is offline or the ISP OLT does not broadcast GPON/XGS-PON ToD; software free-run (sw) remains active.').format(pr.window_sec || 2, pr.pon_operstate || 'unknown', pr.pps_delta || 0, pr.irq_delta || 0);
				kids.push(ahui.notice(summary, det ? 'ok' : 'warn'));
			}
			dom.content(ptpProbeHost, kids);
		}

		function triggerPtp(action, source) {
			ptpState.error = null;
			setPtpBusy(true, action === 'probe_olt_tod' ? _('Probing OLT ToD (2s)…') : _('Updating ToD Source…'));
			callSafe(function() {
				return callPtpControl(action, source || '', 20000000);
			}).then(function(res) {
				setPtpBusy(false, '');
				if (!res || res.__rpcError || res.ok === false) {
					ptpState.error = (res && (res.error || res.__rpcError)) || _('PTP control RPC failed');
				} else {
					if (action === 'probe_olt_tod')
						ptpState.probeResult = res;
					else
						dom.content(ptpActionPill, [ahui.pill(_('Source set to %s').format(res.source || source), 'ok')]);
					refresh();
				}
				renderPtpProbeResult();
			});
		}

		btnPtpSw.addEventListener('click', function() { triggerPtp('source', 'sw'); });
		btnPtpPon.addEventListener('click', function() { triggerPtp('source', 'pon'); });
		btnPtpProbe.addEventListener('click', function() { triggerPtp('probe_olt_tod', ''); });

		var serdesCard = ahui.card(_('10G SerDes PMA Diagnostics & 2D Eye Diagram'), [
			serdesTableHost,
			E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap;align-items:center;margin-top:10px' }, [
				serdesLaneSelect,
				serdesStepSelect,
				btnEoScan,
				btnOptimize,
				btnEye2d,
				btnPrbsRead,
				serdesStatusPill
			]),
			E('div', { 'class': 'ah-field-help' }, _('Non-destructive PMA eye monitor & RX LEQ peaking optimizer. PRBS stays strictly read-only to avoid interrupting live traffic.')),
			serdesResultHost,
			serdesEyeHost
		], { id: 'serdes-pma', icon: 'eye', subtitle: '/sys/kernel/debug/airoha-pcs' });

		var busMonCard = ahui.card(_('PBUS / RBUS Hardware Bus Health'), [
			busMonHost
		], { icon: 'shield', subtitle: '/sys/kernel/debug/airoha-bus-mon' });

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
				['epon_strikes', 'epon_fifo_ovrn', 'xg_mbi_overruns', 'tx_timeouts'].forEach(function(k) {
					if (isNum(Number(rv[k]))) faultTotal += Number(rv[k]);
				});
			}

			var isKtlsCrypto = !!(c && (c.mode === 'eip93_ktls' || c.gcm_driver));
			var cryptoKpiVal = isKtlsCrypto
				? (isNum(c.irq_count) ? ahui.fmtNum(c.irq_count) : (c.gcm_driver || 'Ready'))
				: (c && isNum(c.ops_enc) && isNum(c.ops_dec) ? ahui.fmtNum(c.ops_enc + c.ops_dec) : '-');
			var cryptoKpiUnit = (isKtlsCrypto && isNum(c.irq_count)) ? _('IRQs') : '';
			var cryptoKpiSub = isKtlsCrypto
				? [
					c.gcm_driver || 'gcm-aes-eip93',
					c.ghash_4x_neon ? '4x NEON GHASH' : c.ghash_driver,
					c.ktls_loaded ? (c.ktls_rx_inplace ? 'kTLS In-Place' : 'kTLS') : null
				].filter(Boolean).join(' · ')
				: (c ? (_('Timeouts') + ': ' + (isNum(c.timeouts) ? c.timeouts : '-')) : _('Node not present'));
			var katBadge = c && typeof c.kat_passed === 'boolean'
				? ahui.pill(c.kat_passed ? _('KAT Pass') : _('KAT Fail'), c.kat_passed ? 'ok' : 'err')
				: ahui.pill(_('Unavailable'), '');
			var tempTone = peakTemp == null ? '' : (peakTemp >= 85 ? 'err' : (peakTemp >= 75 ? 'warn' : 'ok'));

			var kpiGrid = ahui.kpiGrid([
				ahui.kpiCard({
					label: _('EIP-93 Hardware Crypto & kTLS'),
					value: cryptoKpiVal,
					unit: cryptoKpiUnit,
					badge: katBadge,
					sub: cryptoKpiSub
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

			var cryptoRows = [];
			if (c) {
				cryptoRows.push([_('Self-test (KAT)'), typeof c.kat_passed === 'boolean' ? ahui.pill(c.kat_passed ? _('Pass') : _('Fail'), c.kat_passed ? 'ok' : 'err') : '-']);
				if (isKtlsCrypto) {
					cryptoRows.push([_('GCM-AES Driver'), (c.gcm_driver || '-') + (isNum(c.gcm_priority) ? (' · prio ' + c.gcm_priority + (c.gcm_async ? ' · async' : '')) : ''), 'ah-mono']);
					cryptoRows.push([_('GHASH Accelerator'), c.ghash_driver
						? E('span', { 'class': 'ah-row', style: 'gap:6px;flex-wrap:wrap' }, [
							E('span', { 'class': 'ah-mono' }, [c.ghash_driver + (isNum(c.ghash_priority) ? (' (prio ' + c.ghash_priority + ')') : '')]),
							c.ghash_4x_neon ? ahui.pill(_('4-Block ARMv8 NEON'), 'ok') : null
						].filter(Boolean))
						: '-']);
					cryptoRows.push([_('Kernel TLS (kTLS)'), c.ktls_loaded
						? E('span', { 'class': 'ah-row', style: 'gap:6px;flex-wrap:wrap' }, [
							ahui.pill(_('Active'), 'ok'),
							E('span', { 'class': 'ah-mono' }, [
								'rx_inplace=' + (c.ktls_rx_inplace === true ? 'Y' : (c.ktls_rx_inplace === false ? 'N' : '-')) +
								' · rx_aligned=' + (c.ktls_rx_aligned_output === true ? 'Y' : (c.ktls_rx_aligned_output === false ? 'N' : '-'))
							])
						])
						: ahui.pill(_('Not Loaded'), '')]);
					cryptoRows.push([_('Crypto HW IRQs / Algs'), (isNum(c.irq_count) ? ahui.fmtNum(c.irq_count) : '-') + ' / ' + (isNum(c.eip93_alg_count) ? c.eip93_alg_count : '-'), 'ah-num ah-mono']);
				}
				if (c.trng_current) {
					var trngActive = c.trng_current !== 'none';
					cryptoRows.push([_('Hardware TRNG'), E('span', { 'class': 'ah-row', style: 'gap:6px;flex-wrap:wrap' }, [
						ahui.pill(c.trng_current, trngActive ? 'ok' : 'warn'),
						E('span', { 'class': 'ah-mono' }, [
							(isNum(c.trng_quality) ? ('quality ' + c.trng_quality) : '') +
							(isNum(c.trng_irq_count) ? (' · IRQs ' + ahui.fmtNum(c.trng_irq_count)) : '')
						])
					])]);
				}
				if (isNum(c.ops_enc) || isNum(c.ops_dec)) {
					cryptoRows.push([_('Encrypt operations'), isNum(c.ops_enc) ? ahui.fmtNum(c.ops_enc) : '-', 'ah-num']);
					cryptoRows.push([_('Decrypt operations'), isNum(c.ops_dec) ? ahui.fmtNum(c.ops_dec) : '-', 'ah-num']);
				}
				if (isNum(c.timeouts))
					cryptoRows.push([_('Timeouts'), ahui.fmtNum(c.timeouts), 'ah-num']);
				cryptoRows.push([_('Device Node'), c.path || '1fb70000.crypto', 'ah-mono']);
			}

			var cryptoCard = ahui.card(_('EIP-93 Crypto, kTLS & HW TRNG'), [
				c ? ahui.kvList(cryptoRows) : ahui.notice(_('EIP-93 crypto driver not present on this platform.'), '')
			], { icon: 'lock', subtitle: '1fb70000.crypto · 1faa1000.rng' });

			/* Update Batch 2: SerDes PMA live table & lane selector */
			var spma = res.serdes_pma || {};
			var pmaLanes = Array.isArray(spma.lanes) ? spma.lanes : [];
			var prevSel = serdesState.selectedKey || serdesLaneSelect.value;
			var keysNow = pmaLanes.map(function(l) { return l.pcs + ':' + l.lane; });
			var prevOpts = Array.prototype.map.call(serdesLaneSelect.options, function(o) { return o.value; });
			if (keysNow.join(',') !== prevOpts.join(',')) {
				serdesLaneSelect.textContent = '';
				var defaultKey = '';
				pmaLanes.forEach(function(l) {
					var k = l.pcs + ':' + l.lane;
					var spdLbl = (isNum(l.link_speed) && l.link_speed > 0) ? (l.link_speed + 'M') : _('down');
					var lbl = l.pcs + ' · lane' + l.lane + (l.interface ? (' (' + l.interface + ' · ' + spdLbl + ')') : (' (' + spdLbl + ')'));
					serdesLaneSelect.appendChild(E('option', { value: k }, lbl));
					if (!defaultKey && (l.rx_sigdet === 1 || l.fbck_lock === 1))
						defaultKey = k;
				});
				if (prevSel && keysNow.indexOf(prevSel) >= 0)
					serdesLaneSelect.value = prevSel;
				else if (defaultKey)
					serdesLaneSelect.value = defaultKey;
				serdesState.selectedKey = serdesLaneSelect.value;
			}
			if (!serdesState.busy)
				setSerdesBusy(false, '');

			dom.content(serdesTableHost, [
				spma.available ? ahui.table([
					{ key: 'lane', label: _('PCS / Lane'), mono: true },
					{ key: 'iface', label: _('Interface'), mono: true },
					{ key: 'speed', label: _('Speed'), numeric: true },
					{ key: 'lock', label: _('SigDet / Lock') },
					{ key: 'tx', label: _('TX FIR'), mono: true },
					{ key: 'rx', label: _('RX FE (Peaking/Gain)'), mono: true }
				], pmaLanes.map(function(l) {
					var locked = (l.fbck_lock === 1);
					var sig = (l.rx_sigdet === 1);
					return {
						lane: l.pcs + ' / lane' + l.lane,
						iface: l.interface || '-',
						speed: (isNum(l.link_speed) && l.link_speed > 0) ? (l.link_speed >= 1000 ? (l.link_speed / 1000) + 'G' : l.link_speed + 'M') : '-',
						lock: E('span', { 'class': 'ah-row', style: 'gap:4px;flex-wrap:wrap' }, [
							ahui.pill(sig ? 'SigDet' : 'NoSig', sig ? 'ok' : ''),
							ahui.pill(locked ? 'Lock' : 'Unlock', locked ? 'ok' : '')
						]),
						tx: l.tx_fir || '-',
						rx: l.rx_fe || '-'
					};
				}), { emptyText: _('No SerDes PMA lanes detected.') }) : ahui.notice(_('SerDes PMA debugfs (/sys/kernel/debug/airoha-pcs) not present.'), '')
			]);

			/* Update Batch 3: PBUS/RBUS Bus Monitor & Central ToD PTP */
			var hwp = res.hw_peripherals || {};
			var bm = hwp.bus_mon || {};
			var bmKids = [];
			if (bm.available) {
				var fc = isNum(bm.fault_count) ? bm.fault_count : 0;
				bmKids.push(ahui.kvList([
					[_('Bus Fault Count'), ahui.pill(fc === 0 ? _('Clean (0 faults)') : _('%d faults').format(fc), fc === 0 ? 'ok' : 'err')],
					[_('Last Fault Addr / PRATIR'), (bm.last_fault_addr || '-') + ' / ' + (bm.last_pratir || '-'), 'ah-mono'],
					[_('Bus Timeout Timer'), bm.pbus_mon_tmr || '-', 'ah-mono'],
					[_('Bus Monitor IRQs'), isNum(bm.irq_count) ? ahui.fmtNum(bm.irq_count) : '-', 'ah-num']
				]));
				var bcnts = Array.isArray(bm.counters) ? bm.counters : [];
				if (bcnts.length) {
					bmKids.push(E('div', { style: 'margin-top:10px' }, [
						ahui.table([
							{ key: 'id', label: '#', mono: true },
							{ key: 'name', label: _('PBUS / RBUS Counter'), mono: true },
							{ key: 'count', label: _('Events'), numeric: true }
						], bcnts.map(function(it) {
							return { id: String(it.id), name: it.name, count: ahui.fmtNum(it.count) };
						}))
					]));
				}
			} else {
				bmKids.push(ahui.notice(_('PBUS/RBUS bus monitor debugfs not present.'), ''));
			}
			dom.content(busMonHost, bmKids);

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

			var feCard = ahui.card(_('Frame Engine (FE)'), [
				res.fe && res.fe.ok ? renderKvObject(res.fe.data) : E('div', { 'class': 'ah-empty' }, (res.fe && res.fe.error) || _('Unavailable'))
			], { icon: 'cpu' });

			var pcsData = (res.pcs && res.pcs.ok && res.pcs.data) ? res.pcs.data : null;
			var pcsBody;
			if (pcsData && Array.isArray(pcsData.ports)) {
				pcsBody = ahui.table([
					{ key: 'port', label: _('Port'), mono: true },
					{ key: 'link', label: _('Link') },
					{ key: 'speed', label: _('Speed'), numeric: true },
					{ key: 'ra', label: _('Rate Adaptation') },
					{ key: 'resets', label: _('Digital Resets'), numeric: true }
				], pcsData.ports.map(function(pt) {
					var spd = isNum(pt.speed_mbps) && pt.speed_mbps > 0
						? (pt.speed_mbps >= 1000 ? ((pt.speed_mbps / 1000) + 'G') : (pt.speed_mbps + 'M'))
						: '-';
					return {
						port: 'Port ' + (pt.port != null ? pt.port : '-'),
						link: ahui.pill(pt.link ? _('Up') : _('Down'), pt.link ? 'ok' : ''),
						speed: spd,
						ra: ahui.pill(pt.rate_adaptation ? _('On') : _('Off'), pt.rate_adaptation ? 'accent' : ''),
						resets: fmtInt(pt.global_digital_reset_count || 0)
					};
				}), { emptyText: _('No PCS ports reported.') });
			} else if (pcsData) {
				pcsBody = renderKvObject(pcsData);
			} else {
				pcsBody = E('div', { 'class': 'ah-empty' }, (res.pcs && res.pcs.error) || _('Unavailable'));
			}
			var pcsCard = ahui.card(_('PCS Status'), [pcsBody], { icon: 'activity' });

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
				serdes_pma: res.serdes_pma,
				qdma: res.qdma,
				eip93: res.eip93,
				hw_peripherals: res.hw_peripherals,
				recovery: res.recovery,
				fault_log: res.fault_log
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
					kpiGrid,
					E('div', { 'class': 'ah-grid ah-grid-2' }, [cryptoCard, thermalCard])
				])
			]);

			dom.content(liveBottomHost, [
				E('div', { 'class': 'ah-stack', style: 'gap:16px' }, [
					E('div', { 'class': 'ah-grid ah-grid-2' }, [bosaCard, recoveryCard]),
					E('div', { 'class': 'ah-grid ah-grid-2' }, [feCard, pcsCard]),
					E('div', { 'class': 'ah-grid ah-grid-2' }, [hwmonCard, ppeCard]),
					rawFold
				])
			]);

			renderFaultLog();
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

		return ahui.page([
			headerHost,
			liveTopHost,
			faultLogCard,
			serdesCard,
			E('div', { 'class': 'ah-grid ah-grid-2' }, [busMonCard, ptpCard]),
			liveBottomHost
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
