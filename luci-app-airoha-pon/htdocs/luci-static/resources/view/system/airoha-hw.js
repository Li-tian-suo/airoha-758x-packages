// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha AN7581/AN7583 — System -> Hardware Health & Protection.
// Persistent flash fault blackbox, 10G SerDes PMA diagnostics & 2D eye diagram,
// PBUS/RBUS hardware bus health monitor, and Dying Gasp power-loss protection.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require airoha-ui.ui as ahui';

var callHwHealth = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'hwHealth',
	params: []
});

var callSerdesScan = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'serdesScan',
	params: ['pcs', 'lane', 'mode', 'eye_step'],
	nobatch: true
});

var callFaultLogControl = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'faultLogControl',
	params: ['action', 'note', 'enabled']
});

var callSetDyingGasp = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setDyingGasp',
	params: ['emergency_sync']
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

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function drawEyeCanvas(canvas, eye) {
	var ctx = canvas.getContext('2d');
	if (!ctx) return;

	var dpr = Math.max(1, Math.min(window.devicePixelRatio || 1, 3));
	var w = 724;
	var h = 444;
	var backingW = Math.round(w * dpr);
	var backingH = Math.round(h * dpr);
	if (canvas.width !== backingW || canvas.height !== backingH) {
		canvas.width = backingW;
		canvas.height = backingH;
	}
	ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

	ctx.fillStyle = '#0b1120';
	ctx.fillRect(0, 0, w, h);

	var monoFont = 'ui-monospace, SFMono-Regular, Menlo, Consolas, monospace';
	var rows = (eye && Array.isArray(eye.rows)) ? eye.rows : [];
	if (!rows.length) {
		ctx.fillStyle = '#94a3b8';
		ctx.font = '13px ' + monoFont;
		ctx.textAlign = 'center';
		ctx.fillText(_('No 2D eye diagram captured yet'), w / 2, h / 2);
		return;
	}

	var padL = 52;
	var padR = 32;
	var padT = 30;
	var padB = 30;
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
		var y0 = Math.floor((padT + r * cellH) * dpr) / dpr;
		var y1 = Math.floor((padT + (r + 1) * cellH) * dpr) / dpr;
		var chH = Math.max(1 / dpr, y1 - y0);
		for (var c = 0; c < nCols; c++) {
			var ch = cells.charAt(c);
			var x0 = Math.floor((padL + c * cellW) * dpr) / dpr;
			var x1 = Math.floor((padL + (c + 1) * cellW) * dpr) / dpr;
			var chW = Math.max(1 / dpr, x1 - x0);
			ctx.fillStyle = colors[ch] || '#475569';
			ctx.fillRect(x0, y0, chW, chH);
			if (ch === '?' && cellW >= 6 && cellH >= 6) {
				ctx.strokeStyle = 'rgba(148,163,184,0.22)';
				ctx.lineWidth = 1;
				ctx.strokeRect(x0 + 0.5, y0 + 0.5, Math.max(1, chW - 1), Math.max(1, chH - 1));
			}
		}
	}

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

	ctx.fillStyle = '#e2e8f0';
	ctx.font = '600 12px ' + monoFont;
	ctx.textAlign = 'left';
	ctx.fillText(
		(eye.pcs || '') + ' · lane' + (eye.lane != null ? eye.lane : 0) +
		' · step=' + (eye.step || 4) + ' (' + nCols + '×' + nRows + ')' +
		' · open=' + (eye.open_points || 0) + '/' + (eye.total_points || 0) +
		' (' + (eye.open_pct || 0) + '%)',
		padL, 19
	);

	ctx.fillStyle = '#94a3b8';
	ctx.font = '11px ' + monoFont;
	ctx.textAlign = 'right';
	var yIdxList = [0, Math.floor(nRows / 4), Math.floor(nRows / 2), Math.floor((nRows * 3) / 4), nRows - 1];
	var seenY = {};
	yIdxList.forEach(function(idx) {
		if (idx < 0 || idx >= nRows || seenY[idx]) return;
		seenY[idx] = true;
		var rv = rows[idx].y;
		var lbl = (rv > 0 ? '+' : '') + rv;
		ctx.fillText(lbl, padL - 8, padT + idx * cellH + cellH / 2 + 4);
	});

	ctx.textAlign = 'center';
	['0 UI', '0.25 UI', '0.50 UI', '0.75 UI', '1.00 UI'].forEach(function(lbl, i) {
		var tx = padL + (plotW * i) / 4;
		ctx.fillText(lbl, tx, padT + plotH + 19);
	});
}

return view.extend({
	load: function() {
		return callSafe(callHwHealth);
	},

	render: function(initial) {
		var lastData = (initial && !initial.__rpcError) ? initial : null;
		var lastUpdated = lastData ? new Date() : null;
		var pending = null;

		var headerHost = E('div', {});
		var kpiHost = E('div', {});
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);
		var refreshBtn = ahui.button(_('Refresh'), { icon: 'refresh', small: true });

		/* Persistent Fault Blackbox (Flash) */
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
			var fl = (lastData && lastData.fault_log) ? lastData.fault_log : null;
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
						style: 'margin:0;padding:10px;font-size:11.5px;line-height:1.45;overflow-x:auto;max-height:240px;background:var(--ah-elevated,#0b1120);color:var(--ah-text,#e2e8f0);border-radius:8px;border:1px solid var(--ah-line-strong,#334155)'
					}, [item.kmsg.join('\n')])
				]));
			}

			dom.content(faultDetailHost, [
				E('div', {
					style: 'margin-top:10px;padding:12px;border-radius:10px;border:1px solid var(--ah-line-strong,#334155);background:var(--ah-elevated,rgba(148,163,184,0.08))'
				}, kids)
			]);
		}

		function renderFaultLog() {
			var fl = (lastData && lastData.fault_log) ? lastData.fault_log : null;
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
					if (res.fault_log && lastData)
						lastData.fault_log = res.fault_log;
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
			triggerFaultAction('snapshot', { note: 'Manual snapshot via LuCI Hardware Health' });
		});
		btnFaultToggle.addEventListener('click', function() {
			var fl = (lastData && lastData.fault_log) ? lastData.fault_log : null;
			var enabledNow = fl && fl.config ? (fl.config.enabled !== false) : !!(fl && fl.running);
			triggerFaultAction('toggle', { enabled: enabledNow ? 0 : 1 });
		});
		btnFaultClear.addEventListener('click', function() {
			if (!window.confirm(_('Clear all persisted anomaly records from flash?')))
				return;
			triggerFaultAction('clear', {});
		});
		btnFaultDl.addEventListener('click', function() {
			var fl = (lastData && lastData.fault_log) ? lastData.fault_log : null;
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

		/* 10G SerDes PMA Diagnostics & 2D Eye Diagram */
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
			width: 724,
			height: 444,
			style: 'width:100%;max-width:724px;height:auto;border-radius:10px;border:1px solid var(--ah-line-strong,#334155);background:#0b1120;display:block'
		});
		var serdesEyeMeta = E('div', { 'class': 'ah-stack', style: 'gap:6px;margin-top:8px' });
		serdesEyeHost.appendChild(serdesEyeCanvas);
		serdesEyeHost.appendChild(serdesEyeMeta);

		var serdesLaneSelect = E('select', { style: 'width:auto;min-width:240px;max-width:100%' });
		var serdesStepSelect = E('select', { style: 'width:auto' }, [
			E('option', { value: '8' }, _('Step 8 (Fast · 16×16)')),
			E('option', { value: '4', selected: 'selected' }, _('Step 4 (Standard · 32×32)')),
			E('option', { value: '2' }, _('Step 2 (Fine · 64×64)')),
			E('option', { value: '1' }, _('Step 1 (Native · 128×128 · ~15s)'))
		]);
		var serdesStatusPill = E('span', { 'class': 'ah-row' });
		var btnEoScan = ahui.button(_('Run EO Scan'), { small: true, icon: 'activity', disabled: !L.hasViewPermission() });
		var btnOptimize = ahui.button(_('Auto-Optimize RX Peaking'), { small: true, icon: 'zap', disabled: !L.hasViewPermission() });
		var btnEye2d = ahui.button(_('Capture 2D Eye Diagram'), { small: true, kind: 'primary', icon: 'chart', disabled: !L.hasViewPermission() });
		var btnPrbsRead = ahui.button(_('PRBS Status'), { small: true, disabled: !L.hasViewPermission() });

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
				kids.push(E('div', { style: 'padding:10px 12px;border-radius:10px;border:1px solid var(--ah-line-strong,#e2e8f0);background:var(--ah-elevated,rgba(148,163,184,0.08))' }, [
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
				var pr = serdesState.prbsResult.prbs;
				var prActive = !!(pr.tx_en || pr.rx_check_en);
				var prFlags = 'compare=' + (pr.compare || 0) + ' · fail=' + (pr.fail || 0) + ' · done=' + (pr.done || 0);
				kids.push(E('div', { style: 'padding:10px 12px;border-radius:10px;border:1px solid var(--ah-line-strong,#e2e8f0);background:var(--ah-elevated,rgba(148,163,184,0.08))' }, [
					E('div', { 'class': 'ah-between', style: 'margin-bottom:8px;flex-wrap:wrap;gap:6px' }, [
						E('strong', { style: 'font-size:13px' }, [_('PRBS Checker State (%s · lane%d)').format(serdesState.prbsResult.pcs, serdesState.prbsResult.lane)]),
						ahui.pill(prActive ? _('Active') : _('Idle (Traffic Safe)'), prActive ? 'warn' : 'ok')
					]),
					ahui.kvList([
						[_('Pattern / Mode'), (pr.pattern || '-') + ' · TX=' + (pr.tx_en || 0) + ' RX=' + (pr.rx_check_en || 0), 'ah-mono'],
						[_('Checker Flags'), prFlags, 'ah-mono'],
						[_('Bit Errors'), fmtInt(pr.err_cnt || 0), 'ah-mono ah-num']
					])
				]));
			}

			var eye = serdesState.eyeResult ? (serdesState.eyeResult.eye || serdesState.eyeResult) : null;
			if (eye && Array.isArray(eye.rows) && !eye.rows.length)
				kids.push(ahui.notice(_('Selected SerDes lane is inactive or has no active RX clock — select a locked lane (SigDet + Lock) to capture the 2D eye diagram.'), 'warn'));

			dom.content(serdesResultHost, kids.length ? [E('div', { 'class': 'ah-stack', style: 'gap:10px;margin-top:10px' }, kids)] : []);

			if (eye && Array.isArray(eye.rows) && eye.rows.length) {
				serdesEyeHost.style.display = 'block';
				drawEyeCanvas(serdesEyeCanvas, eye);
				var metaItems = [
					ahui.pill(_('Open Eye %s%% (%d/%d)').format(eye.open_pct || 0, eye.open_points || 0, eye.total_points || 0), (eye.open_pct || 0) >= 35 ? 'ok' : ((eye.open_pct || 0) >= 15 ? 'warn' : 'err'))
				];
				if (eye.timeout_points > 0)
					metaItems.push(ahui.pill(_('%d timeouts').format(eye.timeout_points), 'warn'));
				metaItems.push(
					E('span', { style: 'color:#10b981' }, ['■ 0 err (open)']),
					E('span', { style: 'color:#38bdf8' }, ['■ low err']),
					E('span', { style: 'color:#facc15' }, ['■ mid err']),
					E('span', { style: 'color:#ef4444' }, ['■ wall/closed']),
					E('span', { style: 'color:#64748b' }, ['■ timeout'])
				);
				dom.content(serdesEyeMeta, [
					E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap;font-size:12px' }, metaItems)
				]);
			} else {
				serdesEyeHost.style.display = 'none';
			}
		}

		function triggerSerdesScan(mode) {
			var sel = parseSelectedLane();
			if (!sel || serdesState.busy) return;
			serdesState.error = null;
			var step = Number(serdesStepSelect.value) || 4;
			var busyLabel = mode === 'eye2d'
				? (step <= 1 ? _('Scanning 128×128 Native Eye (~15s)…') : _('Scanning 2D Eye…'))
				: (mode === 'optimize' ? _('Optimizing RX Peaking…')
				: (mode === 'prbs_status' ? _('Reading PRBS status…') : _('Scanning EO…')));
			setSerdesBusy(true, busyLabel);
			callSafe(function() {
				var prevRpcTimeout = L.env.rpctimeout;
				var needLongTimeout = (mode === 'eye2d' && step <= 1);
				if (needLongTimeout)
					L.env.rpctimeout = Math.max(Number(prevRpcTimeout) || 20, 45);
				try {
					return callSerdesScan(sel.pcs, sel.lane, mode, step);
				} finally {
					if (needLongTimeout) {
						if (prevRpcTimeout === undefined)
							delete L.env.rpctimeout;
						else
							L.env.rpctimeout = prevRpcTimeout;
					}
				}
			}).then(function(res) {
				setSerdesBusy(false, '');
				if (!res || res.__rpcError || res.ok === false) {
					serdesState.error = (res && (res.error || res.__rpcError)) || _('SerDes scan RPC failed');
				} else if (mode === 'eye2d') {
					serdesState.eyeResult = res;
				} else if (mode === 'prbs_status' || mode === 'prbs') {
					serdesState.prbsResult = res;
				} else {
					serdesState.eoResult = res;
				}
				renderSerdesResults();
			});
		}

		serdesLaneSelect.addEventListener('change', function() { serdesState.selectedKey = serdesLaneSelect.value; });
		btnEoScan.addEventListener('click', function() { triggerSerdesScan('eo'); });
		btnOptimize.addEventListener('click', function() { triggerSerdesScan('optimize'); });
		btnEye2d.addEventListener('click', function() { triggerSerdesScan('eye2d'); });
		btnPrbsRead.addEventListener('click', function() { triggerSerdesScan('prbs_status'); });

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

		/* PBUS/RBUS Bus Health & Dying Gasp Power-Loss Protection */
		var busMonHost = E('div', {});
		var dgInfoHost = E('div', {});
		var dgSwitchHost = E('div', {});
		var dgMsg = E('span', { 'class': 'ah-row' });
		var dgBusy = false;

		var busMonCard = ahui.card(_('PBUS / RBUS Hardware Bus Health'), [
			busMonHost
		], { icon: 'shield', subtitle: '/sys/kernel/debug/airoha-bus-mon' });

		var dyingGaspCard = ahui.card(_('Dying Gasp Power-Loss Protection'), [
			dgInfoHost,
			E('div', { style: 'margin-top:10px' }, [dgSwitchHost]),
			E('div', { 'class': 'ah-row', style: 'margin-top:8px' }, [dgMsg]),
			E('div', { 'class': 'ah-field-help' }, _('When DC power drops, AN7581 raises IRQ dying-gasp so the kernel can immediately flush pending filesystem writes before hold-up capacitors discharge.'))
		], { id: 'dying-gasp', icon: 'power', subtitle: 'dying-gasp' });

		function renderAll() {
			var res = lastData || {};
			var fl = res.fault_log || {};
			var spma = res.serdes_pma || {};
			var hwp = res.hw_peripherals || {};
			var bm = hwp.bus_mon || {};
			var dg = hwp.dying_gasp || {};
			var pmaLanes = Array.isArray(spma.lanes) ? spma.lanes : [];
			var lockedLanes = pmaLanes.filter(function(l) { return l.fbck_lock === 1 && l.rx_sigdet === 1; }).length;
			var busFaults = isNum(bm.fault_count) ? bm.fault_count : 0;

			updatedBadge.textContent = lastUpdated
				? _('Updated %s · 5s refresh').format(lastUpdated.toLocaleTimeString())
				: _('Awaiting initial read');

			var badges = [];
			if (bm.available)
				badges.push(ahui.pill(busFaults === 0 ? _('Bus Clean') : _('%d faults').format(busFaults), busFaults === 0 ? 'ok' : 'err'));
			if (dg.available)
				badges.push(ahui.pill(dg.status === 0 ? _('Power Normal') : _('Power Loss Alert'), dg.status === 0 ? 'ok' : 'err'));

			dom.content(headerHost, [ahui.header(_('Hardware Health & Protection'), {
				icon: 'shield',
				subtitle: _('Persistent flash fault blackbox, 10G SerDes PMA eye monitor, PBUS/RBUS bus health, and Dying Gasp power-loss protection.'),
				badges: badges,
				actions: [updatedBadge, refreshBtn]
			})]);

			dom.content(kpiHost, [ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Fault Blackbox'),
					value: fl.installed ? String(fl.entries_total || 0) : '-',
					unit: fl.installed ? _('records') : '',
					badge: fl.installed ? ahui.pill(fl.running ? _('Active') : _('Stopped'), fl.running ? 'ok' : 'warn') : ahui.pill(_('Not installed'), ''),
					icon: 'shield',
					sub: fl.installed ? _('%d / %d auto-writes today').format(fl.writes_today || 0, fl.max_writes_per_day || 100) : 'airoha-fault-logd'
				}),
				ahui.kpiCard({
					label: _('PBUS / RBUS Faults'),
					value: bm.available ? String(busFaults) : '-',
					badge: bm.available ? ahui.pill(busFaults === 0 ? _('Clean') : _('Faults'), busFaults === 0 ? 'ok' : 'err') : ahui.pill(_('Unavailable'), ''),
					icon: 'activity',
					sub: bm.available ? (_('Bus Monitor IRQs') + ': ' + fmtInt(bm.irq_count || 0)) : '/sys/kernel/debug/airoha-bus-mon'
				}),
				ahui.kpiCard({
					label: _('Dying Gasp Power Rail'),
					value: dg.available ? (dg.status === 0 ? _('Normal') : _('Alert')) : '-',
					badge: dg.available ? ahui.pill(dg.emergency_sync === 1 ? _('Sync On') : _('Sync Off'), dg.emergency_sync === 1 ? 'ok' : 'warn') : ahui.pill(_('Unavailable'), ''),
					icon: 'power',
					sub: dg.available ? (_('Events') + ' ' + (dg.events || 0) + ' · IRQ ' + (dg.irq_count || 0)) : 'dying-gasp'
				}),
				ahui.kpiCard({
					label: _('10G SerDes PMA Lanes'),
					value: spma.available ? String(lockedLanes) : '-',
					unit: spma.available ? ('/ ' + pmaLanes.length) : '',
					badge: spma.available ? ahui.pill(lockedLanes > 0 ? _('Locked') : _('Idle'), lockedLanes > 0 ? 'ok' : '') : ahui.pill(_('Unavailable'), ''),
					icon: 'eye',
					sub: _('Non-destructive EO & 2D eye')
				})
			], 4)]);

			/* SerDes PMA table & selector */
			var prevSel = serdesState.selectedKey || serdesLaneSelect.value;
			var optMeta = pmaLanes.map(function(l) {
				var k = l.pcs + ':' + l.lane;
				var spdLbl = (isNum(l.link_speed) && l.link_speed > 0) ? (l.link_speed + 'M') : _('down');
				var lbl = l.pcs + ' · lane' + l.lane + (l.interface ? (' (' + l.interface + ' · ' + spdLbl + ')') : (' (' + spdLbl + ')'));
				return { key: k, label: lbl, lane: l };
			});
			var sigNow = optMeta.map(function(o) { return o.key + '=' + o.label; }).join('|');
			var sigPrev = Array.prototype.map.call(serdesLaneSelect.options, function(o) { return o.value + '=' + o.textContent; }).join('|');
			if (sigNow !== sigPrev) {
				serdesLaneSelect.textContent = '';
				var bestActive = '', bestSig = '', bestLock = '';
				optMeta.forEach(function(o) {
					var l = o.lane;
					serdesLaneSelect.appendChild(E('option', { value: o.key }, o.label));
					if (!bestActive && l.rx_sigdet === 1 && l.fbck_lock === 1 && isNum(l.link_speed) && l.link_speed > 0)
						bestActive = o.key;
					if (!bestSig && l.rx_sigdet === 1)
						bestSig = o.key;
					if (!bestLock && l.fbck_lock === 1)
						bestLock = o.key;
				});
				var defaultKey = bestActive || bestSig || bestLock || (optMeta[0] ? optMeta[0].key : '');
				var keysNow = optMeta.map(function(o) { return o.key; });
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

			/* PBUS/RBUS Bus Monitor */
			var bmKids = [];
			if (bm.available) {
				bmKids.push(ahui.kvList([
					[_('Bus Fault Count'), ahui.pill(busFaults === 0 ? _('Clean (0 faults)') : _('%d faults').format(busFaults), busFaults === 0 ? 'ok' : 'err')],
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

			/* Dying Gasp */
			if (dg.available) {
				dom.content(dgInfoHost, [
					ahui.kvList([
						[_('Power Rail Status'), ahui.pill(dg.status === 0 ? _('Normal') : _('Power Loss Alert'), dg.status === 0 ? 'ok' : 'err')],
						[_('Recorded Events / IRQs'), String(dg.events != null ? dg.events : 0) + ' / ' + String(dg.irq_count != null ? dg.irq_count : 0), 'ah-num ah-mono']
					])
				]);
				dom.content(dgSwitchHost, [
					ahui.toggleSwitch(dg.emergency_sync === 1, function(checked) {
						if (dgBusy) return;
						dgBusy = true;
						dom.content(dgMsg, [ahui.pill(_('Applying'), 'accent')]);
						callSafe(function() {
							return callSetDyingGasp(checked ? 1 : 0);
						}).then(function(r) {
							dgBusy = false;
							if (r && r.ok) {
								dom.content(dgMsg, [ahui.pill(checked ? _('Emergency sync enabled') : _('Emergency sync disabled'), 'ok')]);
								refresh();
							} else {
								dom.content(dgMsg, [ahui.pill(_('Failed') + ': ' + ((r && (r.error || r.__rpcError)) || _('no response')), 'err')]);
							}
						});
					}, {
						label: _('Trigger emergency filesystem sync on Dying Gasp interrupt'),
						disabled: !L.hasViewPermission() || dgBusy
					})
				]);
			} else {
				dom.content(dgInfoHost, [ahui.notice(_('Dying Gasp power-loss interrupt node not present.'), '')]);
				dom.content(dgSwitchHost, []);
			}

			renderFaultLog();
		}

		function refresh() {
			if (pending || serdesState.busy) return pending || Promise.resolve();
			refreshBtn.disabled = true;
			pending = callSafe(callHwHealth).then(function(res) {
				if (res && !res.__rpcError) {
					lastData = res;
					lastUpdated = new Date();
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
		poll.add(function() {
			if (typeof document !== 'undefined' && document.hidden) return;
			return refresh();
		}, 5);
		ahui.onVisible(function() { refresh(); });

		return ahui.page([
			headerHost,
			kpiHost,
			faultLogCard,
			serdesCard,
			E('div', { 'class': 'ah-grid ah-grid-2' }, [busMonCard, dyingGaspCard])
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
