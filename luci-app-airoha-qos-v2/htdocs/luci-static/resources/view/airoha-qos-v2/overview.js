// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha QoS v2 cockpit: IFC 64-slot hardware classifier audit, first-packet
// DPI application rate limiting and QDMA 32x8 weight / shaper hot adjustment.

'use strict';
'require view';
'require poll';
'require rpc';

var callOverview = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'overview',
	params: []
});

var callSetDpi = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'setDpi',
	params: ['app', 'rate', 'dscp']
});

var callDelDpi = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'delDpi',
	params: ['app']
});

var callSetWrr = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'setWrr',
	params: ['channel', 'queue', 'weight']
});

var callSetShaper = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'setShaper',
	params: ['channel', 'queue', 'rate']
});

var callSaveGlobal = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'saveGlobal',
	params: ['enabled', 'dpi_gate', 'nft_dscp', 'nft_ratelimit']
});

var CSS = [
	'.ai-qos {',
	'  --ai-card-bg: rgba(127,127,127,0.08);',
	'  --ai-card-border: rgba(127,127,127,0.28);',
	'  --ai-ok: #1a7f37;',
	'  --ai-warn: #9a6700;',
	'  --ai-bad: #cf222e;',
	'  --ai-accent: #0969da;',
	'  --ai-muted: rgba(110,118,129,0.95);',
	'  --ai-heat-rgb: 9,105,218;',
	'  --ai-cell-bg: rgba(127,127,127,0.10);',
	'  color: inherit;',
	'  line-height: 1.45;',
	'  max-width: 1300px;',
	'}',
	'@media (prefers-color-scheme: dark) {',
	'  .ai-qos {',
	'    --ai-card-bg: rgba(255,255,255,0.06);',
	'    --ai-card-border: rgba(255,255,255,0.17);',
	'    --ai-ok: #56d364;',
	'    --ai-warn: #e3b341;',
	'    --ai-bad: #ff7b72;',
	'    --ai-accent: #79c0ff;',
	'    --ai-muted: rgba(200,205,212,0.85);',
	'    --ai-heat-rgb: 121,192,255;',
	'    --ai-cell-bg: rgba(255,255,255,0.08);',
	'  }',
	'}',
	'html.dark .ai-qos, body.dark .ai-qos, [data-theme="dark"] .ai-qos, [data-bs-theme="dark"] .ai-qos {',
	'  --ai-card-bg: rgba(255,255,255,0.06);',
	'  --ai-card-border: rgba(255,255,255,0.17);',
	'  --ai-ok: #56d364;',
	'  --ai-warn: #e3b341;',
	'  --ai-bad: #ff7b72;',
	'  --ai-accent: #79c0ff;',
	'  --ai-muted: rgba(200,205,212,0.85);',
	'  --ai-heat-rgb: 121,192,255;',
	'  --ai-cell-bg: rgba(255,255,255,0.08);',
	'}',
	'.ai-qos h2, .ai-qos h3, .ai-qos h4 {',
	'  color: inherit !important;',
	'  background: none !important;',
	'  border: 0 !important;',
	'  box-shadow: none !important;',
	'  text-shadow: none !important;',
	'  padding: 0 !important;',
	'  margin: 0 0 8px 0 !important;',
	'  min-height: 0 !important;',
	'}',
	'.ai-qos h3.ai-heading { font-size: 1.02em; font-weight: 600; }',
	'.ai-qos .ai-section { margin: 0 0 16px 0; }',
	'.ai-qos .ai-card {',
	'  background: var(--ai-card-bg);',
	'  border: 1px solid var(--ai-card-border);',
	'  border-radius: 6px;',
	'  padding: 10px 12px;',
	'  box-sizing: border-box;',
	'  min-width: 0;',
	'}',
	'.ai-qos .ai-summary { display: flex; flex-wrap: wrap; gap: 6px 16px; font-size: 0.88em; margin-bottom: 8px; }',
	'.ai-qos .ai-summary-item { display: inline-flex; align-items: center; gap: 6px; }',
	'.ai-qos .ai-slot-grid { display: grid; grid-template-columns: repeat(8, minmax(0, 1fr)); gap: 4px; max-width: 760px; }',
	'.ai-qos .ai-cell { border-radius: 4px; padding: 4px 3px; text-align: center; min-width: 0; font-variant-numeric: tabular-nums; overflow: hidden; }',
	'.ai-qos .ai-cell-slot { font-size: 0.72em; opacity: 0.8; }',
	'.ai-qos .ai-cell-val { font-size: 0.82em; font-weight: 600; white-space: nowrap; }',
	'.ai-qos .ai-cell.ai-vip { outline: 1px dashed var(--ai-accent); outline-offset: -2px; }',
	'.ai-qos .ai-h0 { background: var(--ai-cell-bg); }',
	'.ai-qos .ai-h1 { background: rgba(var(--ai-heat-rgb), 0.15); }',
	'.ai-qos .ai-h2 { background: rgba(var(--ai-heat-rgb), 0.27); }',
	'.ai-qos .ai-h3 { background: rgba(var(--ai-heat-rgb), 0.40); }',
	'.ai-qos .ai-h4 { background: rgba(var(--ai-heat-rgb), 0.55); }',
	'.ai-qos .ai-legend { display: flex; flex-wrap: wrap; align-items: center; gap: 6px 12px; font-size: 0.8em; opacity: 0.85; margin-top: 8px; }',
	'.ai-qos .ai-legend-swatch { display: inline-block; width: 14px; height: 14px; border-radius: 3px; vertical-align: middle; margin-right: 4px; }',
	'.ai-qos .ai-qwrap { overflow-x: auto; }',
	'.ai-qos .ai-qgrid { display: inline-flex; flex-direction: column; gap: 3px; min-width: 520px; }',
	'.ai-qos .ai-qrow { display: flex; align-items: center; gap: 3px; }',
	'.ai-qos .ai-qch { width: 30px; flex: 0 0 30px; font-size: 0.72em; text-align: right; opacity: 0.8; font-variant-numeric: tabular-nums; }',
	'.ai-qos .ai-qcell { flex: 1 1 0; min-width: 0; height: 22px; border-radius: 3px; font-size: 0.66em; line-height: 22px; text-align: center; overflow: hidden; white-space: nowrap; font-variant-numeric: tabular-nums; }',
	'.ai-qos .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 6px; }',
	'.ai-qos .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 120px; flex: 0 1 150px; }',
	'.ai-qos .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-qos .ai-input { min-width: 0; max-width: 100%; }',
	'.ai-qos .ai-msg { font-size: 0.85em; overflow-wrap: anywhere; }',
	'.ai-qos .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-qos .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.82em; line-height: 1.5; white-space: nowrap; }',
	'.ai-qos .ai-ok { color: var(--ai-ok); }',
	'.ai-qos .ai-warn { color: var(--ai-warn); }',
	'.ai-qos .ai-bad { color: var(--ai-bad); }',
	'.ai-qos .ai-accent { color: var(--ai-accent); }',
	'.ai-qos .ai-muted { color: var(--ai-muted); }',
	'.ai-qos .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-qos .ai-alert { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-bad); color: var(--ai-bad); margin-bottom: 12px; }',
	'.ai-qos .ai-table-wrap { overflow-x: auto; }',
	'.ai-qos table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-qos table.ai-table th, .ai-qos table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-qos .ai-strip { display: grid; grid-template-columns: repeat(auto-fit, minmax(170px, 1fr)); gap: 8px; }',
	'.ai-qos .ai-stat { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 8px 10px; }',
	'.ai-qos .ai-stat-label { font-size: 0.78em; color: var(--ai-muted); }',
	'.ai-qos .ai-stat-val { font-size: 0.96em; font-weight: 600; margin-top: 2px; font-variant-numeric: tabular-nums; }',
	'.ai-qos .ai-toggle { display: inline-flex; align-items: center; gap: 6px; font-size: 0.88em; cursor: pointer; }',
	'.ai-qos table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }',
	'@media (max-width: 640px) {',
	'  .ai-qos .ai-slot-grid { grid-template-columns: repeat(4, minmax(0, 1fr)); }',
	'}'
].join('\n');

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function fmtInt(v) {
	if (!isNum(v))
		return null;
	return String(Math.round(v));
}

function fmtCompact(v) {
	if (!isNum(v))
		return null;
	var n = v, suffix = '';
	if (n >= 1000000000) { n = n / 1000000000; suffix = 'G'; }
	else if (n >= 1000000) { n = n / 1000000; suffix = 'M'; }
	else if (n >= 1000) { n = n / 1000; suffix = 'K'; }
	if (suffix === '')
		return String(Math.round(n));
	return n.toFixed(n >= 100 ? 0 : 1) + suffix;
}

function fmtBytes(v) {
	if (!isNum(v))
		return null;
	var units = ['B', 'KiB', 'MiB', 'GiB', 'TiB'];
	var i = 0, n = v;
	while (n >= 1024 && i < units.length - 1) {
		n = n / 1024;
		i++;
	}
	return (i === 0 ? String(Math.round(n)) : n.toFixed(n >= 100 ? 0 : 1)) + ' ' + units[i];
}

function fill(node, children) {
	node.textContent = '';
	for (var i = 0; i < children.length; i++)
		node.appendChild(children[i]);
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

function heatClass(value, max) {
	if (!isNum(value) || value <= 0 || !isNum(max) || max <= 0)
		return 'ai-h0';
	var ratio = value / max;
	if (ratio > 0.75) return 'ai-h4';
	if (ratio > 0.5) return 'ai-h3';
	if (ratio > 0.25) return 'ai-h2';
	return 'ai-h1';
}

return view.extend({
	render: function() {
		var lastQdma = null;

		var alerts = E('div', {});
		var statusStrip = E('div', { 'class': 'ai-strip' });
		var chkEnabled = E('input', { 'type': 'checkbox' });
		var chkGate = E('input', { 'type': 'checkbox' });
		var chkDscp = E('input', { 'type': 'checkbox' });
		var chkRate = E('input', { 'type': 'checkbox' });
		var globalBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Save toggles'));
		var globalMsg = E('span', { 'class': 'ai-msg' });
		var shaperSummary = E('div', { 'class': 'ai-hint' });
		var ifcSummary = E('div', { 'class': 'ai-summary' });
		var ifcGrid = E('div', { 'class': 'ai-slot-grid' });
		var ifcMsg = E('div', { 'class': 'ai-hint' });
		var qdmaGrid = E('div', { 'class': 'ai-qgrid' });
		var qdmaMsg = E('div', {});
		var qdmaSelInfo = E('div', { 'class': 'ai-hint' });
		var dpiTable = E('div', {});

		var dpiApp = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '32', 'placeholder': 'youtube', 'autocomplete': 'off' });
		var dpiRate = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '1', 'max': '10000000', 'step': '1' });
		var dpiDscp = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '63', 'step': '1' });
		var dpiMsg = E('span', { 'class': 'ai-msg' });
		var dpiBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Add or update rule'));

		var chSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		for (var ch = 0; ch < 32; ch++)
			chSelect.appendChild(E('option', { 'value': String(ch) }, String(ch)));

		var qSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		for (var q = 0; q < 8; q++)
			qSelect.appendChild(E('option', { 'value': String(q) }, String(q)));

		var wrrWeight = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '65535', 'step': '1', 'placeholder': '16' });
		var shaperRate = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '100000000000', 'step': '1', 'placeholder': '100000000' });
		var wrrBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Apply weight'));
		var shaperBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Apply shaper'));
		var qdmaActionMsg = E('span', { 'class': 'ai-msg' });

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function field(label, input) {
			return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]);
		}

		function selectedChannel() {
			return parseInt(chSelect.value, 10);
		}

		function selectedQueue() {
			return parseInt(qSelect.value, 10);
		}

		function findQueue(list, ch, q) {
			if (!list)
				return null;
			for (var i = 0; i < list.length; i++)
				if (list[i].channel === ch && list[i].queue === q)
					return list[i];
			return null;
		}

		function updateSelectedInfo() {
			var ch = selectedChannel(), q = selectedQueue();
			var rec = findQueue(lastQdma, ch, q);
			if (!rec) {
				qdmaSelInfo.textContent = _('No telemetry record for channel %d queue %d.').format(ch, q);
				return;
			}

			qdmaSelInfo.textContent = _('Channel %d queue %d: weight %s, shaper %s BPS, packets %s, bytes %s').format(
				ch, q,
				rec.weight != null ? String(rec.weight) : _('unavailable'),
				isNum(rec.shaper_bps) ? String(rec.shaper_bps) : _('unavailable'),
				isNum(rec.packets) ? String(rec.packets) : _('unavailable'),
				isNum(rec.bytes) ? String(rec.bytes) : _('unavailable')
			);
		}

		function renderIfcFromProc(qs) {
			if (!qs || !qs.ok || !qs.ifc_slots || !qs.ifc_slots.length)
				return false;
			var list = qs.ifc_slots;
			var totalPkts = 0, totalBytes = 0, active = 0, maxPkts = 0;
			var bySlot = {};
			for (var i = 0; i < list.length; i++) {
				var r = list[i];
				bySlot[r.slot] = r;
				if (isNum(r.packets)) {
					totalPkts += r.packets;
					if (r.packets > maxPkts) maxPkts = r.packets;
				}
				if (isNum(r.bytes)) totalBytes += r.bytes;
				if (r.used === true || (isNum(r.packets) && r.packets > 0))
					active++;
			}
			fill(ifcSummary, [
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Source') + ':'), E('span', {}, '/proc/net/airoha_qos_stats')]),
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Active slots') + ':'), E('span', {}, String(active))]),
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Total packets') + ':'), E('span', {}, fmtCompact(totalPkts))]),
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Total bytes') + ':'), E('span', {}, fmtBytes(totalBytes))])
			]);
			var cells = [];
			for (var slot = 0; slot < 64; slot++) {
				var rec = bySlot[slot];
				var pkts = rec && isNum(rec.packets) ? rec.packets : null;
				var bytes = rec && isNum(rec.bytes) ? rec.bytes : null;
				var title = _('Slot %d · hits %s · packets %s · bytes %s').format(
					slot,
					pkts != null ? String(pkts) : _('unavailable'),
					pkts != null ? String(pkts) : _('unavailable'),
					bytes != null ? String(bytes) : _('unavailable')
				);
				var cls = 'ai-cell ' + heatClass(pkts, maxPkts) + (slot < 8 ? ' ai-vip' : '');
				cells.push(E('div', { 'class': cls, 'title': title }, [
					E('div', { 'class': 'ai-cell-slot' }, String(slot)),
					E('div', { 'class': 'ai-cell-val' }, pkts != null ? fmtCompact(pkts) : '·')
				]));
			}
			fill(ifcGrid, cells);
			ifcMsg.textContent = qs.mib_error != null
				? _('IFC MIB read reported error %d.').format(qs.mib_error)
				: _('Showing 64 IFC slots from /proc/net/airoha_qos_stats. Slots 0 to 7 form the hardware control-plane cage.');
			ifcMsg.className = qs.mib_error != null ? 'ai-hint ai-warn' : 'ai-hint';
			return true;
		}

		function renderIfc(box, qsFallback) {
			if (!box || !box.ok) {
				if (renderIfcFromProc(qsFallback))
					return;
				fill(ifcSummary, []);
				fill(ifcGrid, []);
				ifcMsg.textContent = _('IFC classifier counters are unavailable') + ': ' + boxErrorText(box);
				ifcMsg.className = 'ai-hint ai-bad';
				return;
			}

			var list = box.data || [];
			var totalHits = 0, totalPkts = 0, totalBytes = 0, active = 0, maxHits = 0;
			var bySlot = {};

			for (var i = 0; i < list.length; i++) {
				var r = list[i];
				bySlot[r.slot] = r;
				if (isNum(r.hits)) {
					totalHits += r.hits;
					if (r.hits > maxHits) maxHits = r.hits;
				}
				if (isNum(r.packets)) totalPkts += r.packets;
				if (isNum(r.bytes)) totalBytes += r.bytes;
				if ((isNum(r.hits) && r.hits > 0) || r.active === true)
					active++;
			}

			fill(ifcSummary, [
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Active slots') + ':'), E('span', {}, String(active))]),
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Total hits') + ':'), E('span', {}, isNum(totalHits) ? fmtCompact(totalHits) : _('unavailable'))]),
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Total packets') + ':'), E('span', {}, isNum(totalPkts) ? fmtCompact(totalPkts) : _('unavailable'))]),
				E('span', { 'class': 'ai-summary-item' }, [E('span', { 'class': 'ai-muted' }, _('Total bytes') + ':'), E('span', {}, isNum(totalBytes) ? fmtBytes(totalBytes) : _('unavailable'))])
			]);

			var cells = [];
			for (var slot = 0; slot < 64; slot++) {
				var rec = bySlot[slot];
				var hits = rec && isNum(rec.hits) ? rec.hits : null;
				var pkts = rec && isNum(rec.packets) ? rec.packets : null;
				var bytes = rec && isNum(rec.bytes) ? rec.bytes : null;
				var title = _('Slot %d · hits %s · packets %s · bytes %s').format(
					slot,
					hits != null ? String(hits) : _('unavailable'),
					pkts != null ? String(pkts) : _('unavailable'),
					bytes != null ? String(bytes) : _('unavailable')
				);
				var cls = 'ai-cell ' + heatClass(hits, maxHits) + (slot < 8 ? ' ai-vip' : '');
				cells.push(E('div', { 'class': cls, 'title': title }, [
					E('div', { 'class': 'ai-cell-slot' }, String(slot)),
					E('div', { 'class': 'ai-cell-val' }, hits != null ? fmtCompact(hits) : '·')
				]));
			}

			fill(ifcGrid, cells);
			ifcMsg.textContent = (list.length < 64)
				? _('The CLI reported %d of 64 IFC slots.').format(list.length)
				: _('Colour intensity follows the hit count on a linear scale relative to the busiest slot. Slots 0 to 7 form the hardware control-plane cage.');
			ifcMsg.className = 'ai-hint';
		}

		function renderQdma(box) {
			if (!box || !box.ok) {
				lastQdma = null;
				fill(qdmaGrid, []);
				qdmaMsg.textContent = _('QDMA queue statistics are unavailable') + ': ' + boxErrorText(box);
				qdmaMsg.className = 'ai-msg ai-bad';
				updateSelectedInfo();
				return;
			}

			var list = box.data || [];
			lastQdma = list;
			var byKey = {};
			var maxBytes = 0;

			for (var i = 0; i < list.length; i++) {
				var r = list[i];
				if (r.channel == null || r.queue == null)
					continue;
				byKey[r.channel + ':' + r.queue] = r;
				if (isNum(r.bytes) && r.bytes > maxBytes)
					maxBytes = r.bytes;
			}

			var rows = [];
			for (var ch = 0; ch < 32; ch++) {
				var rowCells = [E('span', { 'class': 'ai-qch' }, String(ch))];
				for (var q = 0; q < 8; q++) {
					var rec = byKey[ch + ':' + q];
					var bytes = rec && isNum(rec.bytes) ? rec.bytes : null;
					var title = _('Channel %d queue %d · bytes %s · weight %s · shaper %s BPS').format(
						ch, q,
						bytes != null ? String(bytes) : _('unavailable'),
						rec && rec.weight != null ? String(rec.weight) : _('unavailable'),
						rec && isNum(rec.shaper_bps) ? String(rec.shaper_bps) : _('unavailable')
					);
					rowCells.push(E('div', {
						'class': 'ai-qcell ' + heatClass(bytes, maxBytes),
						'title': title
					}, bytes != null ? fmtCompact(bytes) : '·'));
				}
				rows.push(E('div', { 'class': 'ai-qrow' }, rowCells));
			}

			fill(qdmaGrid, rows);
			qdmaMsg.textContent = _('QDMA queues are refreshed every 5 seconds. Bytes intensity uses a linear scale relative to the busiest queue.');
			qdmaMsg.className = 'ai-hint';
			updateSelectedInfo();
		}

		function renderDpi(box) {
			if (box && box.__rpcError) {
				fill(dpiTable, [E('div', { 'class': 'ai-alert' }, _('Stored DPI list is unavailable') + ': ' + boxErrorText(box))]);
				return;
			}

			if (box && !box.ok) {
				var warn = E('div', { 'class': 'ai-hint ai-bad' }, _('Stored DPI list is unavailable') + ': ' + boxErrorText(box));
				fill(dpiTable, [warn]);
				return;
			}

			var list = (box && box.data) ? box.data : [];
			if (list.length === 0) {
				fill(dpiTable, [E('div', { 'class': 'ai-hint' }, _('No DPI rate limiting rules were configured from this panel yet.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Application')),
				E('th', {}, _('Mark ID')),
				E('th', {}, _('Rate (KBPS)')),
				E('th', {}, _('DSCP')),
				E('th', {}, _('Matches (pkts / bytes)')),
				E('th', {}, _('Action'))
			]));

			var tbody = E('tbody', {});
			for (var i = 0; i < list.length; i++) {
				(function(rule) {
					var delBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-remove' }, _('Delete'));
					delBtn.addEventListener('click', function() {
						if (!confirm(_('Delete the DPI rule for "%s"?').format(rule.app)))
							return;
						delBtn.disabled = true;
						setMsg(dpiMsg, _('Deleting rule…'), 'ai-muted');
						callSafe(function() { return callDelDpi(rule.app); }).then(function(res) {
							if (res && res.ok) {
								setMsg(dpiMsg, _('Rule deleted'), 'ai-ok');
								refresh();
							}
							else {
								delBtn.disabled = false;
								setMsg(dpiMsg, _('Deleting rule failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
							}
						});
					});

					tbody.appendChild(E('tr', {}, [
						E('td', {}, rule.app),
						E('td', {}, rule.app_id != null ? String(rule.app_id) : '—'),
						E('td', {}, rule.rate_kbps != null ? String(rule.rate_kbps) : _('unavailable')),
						E('td', {}, rule.dscp != null ? String(rule.dscp) : _('unavailable')),
						E('td', {}, (rule.packets != null && rule.bytes != null)
							? (String(rule.packets) + ' / ' + String(rule.bytes))
							: _('unavailable')),
						E('td', {}, delBtn)
					]));
				})(list[i]);
			}

			fill(dpiTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function statCard(label, val, cls) {
			return E('div', { 'class': 'ai-stat' }, [
				E('div', { 'class': 'ai-stat-label' }, label),
				E('div', { 'class': 'ai-stat-val ' + (cls || '') }, val)
			]);
		}

		function renderStatusStrip(res) {
			var svc = res.services || {};
			var g = svc.global || {};
			var ar = svc.autorate || {};
			var sc = svc.scheduler || {};
			var nas = (svc.nas && svc.nas.runtime) ? svc.nas.runtime : {};
			var sl = (svc.syslog && svc.syslog.runtime) ? svc.syslog.runtime : {};
			var hs = res.host_summary || { used_slots: 0, max_slots: 32 };
			var qs = res.qos_stats || {};

			if (document.activeElement !== chkEnabled && document.activeElement !== chkGate &&
			    document.activeElement !== chkDscp && document.activeElement !== chkRate) {
				chkEnabled.checked = (g.enabled !== false);
				chkGate.checked = (g.dpi_gate !== false);
				chkDscp.checked = (g.nft_dscp !== false);
				chkRate.checked = (g.nft_ratelimit === true);
			}

			var arText = ar.running
				? (_('active') + (isNum(ar.delta_ms) ? (' · Δ' + ar.delta_ms.toFixed(1) + 'ms') : ''))
				: _('stopped');
			var scText = sc.running
				? (sc.active_schedules ? sc.active_schedules : _('idle'))
				: _('stopped');
			var nasText = nas.running
				? (_('sent') + ' ' + (nas.sent_events || 0) + ' · ' + _('pending') + ' ' + (nas.pending_files || 0))
				: _('disabled');
			var slText = sl.running
				? (_('sent') + ' ' + (sl.sent || 0))
				: _('disabled');

			fill(statusStrip, [
				statCard(_('Kernel DPI'), svc.kernel_dpi ? _('ready') : _('unavailable'), svc.kernel_dpi ? 'ai-ok' : 'ai-muted'),
				statCard(_('Per-MAC Hosts'), String(hs.used_slots || 0) + ' / ' + String(hs.max_slots || 32), svc.kernel_qos_hosts ? 'ai-ok' : 'ai-muted'),
				statCard(_('Scheduler'), scText, sc.running ? 'ai-ok' : 'ai-muted'),
				statCard(_('RTT Autorate'), arText, ar.running ? 'ai-ok' : 'ai-muted'),
				statCard(_('WebDAV NAS'), nasText, nas.running ? 'ai-ok' : 'ai-muted'),
				statCard(_('Syslog Audit'), slText, sl.running ? 'ai-ok' : 'ai-muted')
			]);

			if (qs.ok && qs.shapers && qs.shapers.length > 0) {
				var parts = [];
				for (var i = 0; i < qs.shapers.length; i++)
					parts.push('ch' + qs.shapers[i].channel + '=' + fmtCompact(qs.shapers[i].bps) + 'bps');
				shaperSummary.textContent = _('Active QDMA shapers') + ': ' + parts.join(', ');
			} else if (qs.ok) {
				shaperSummary.textContent = _('Active QDMA shapers') + ': ' + _('none');
			} else {
				shaperSummary.textContent = '';
			}
		}

		function applyOverview(res) {
			if (!res) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('The Airoha control backend did not answer.'))]);
				renderIfc(null, null);
				renderQdma(null);
				renderDpi(null);
				return;
			}

			if (res.__rpcError) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('RPC request failed') + (res.__rpcError ? ': ' + res.__rpcError : ''))]);
				return;
			}

			if (!res.cli) {
				fill(alerts, [E('div', { 'class': 'ai-alert' },
					_('The SoC control CLI (airoha-soc-ctl) is not installed. IFC and QDMA hardware CLI telemetry is unavailable; procfs views remain active.'))]);
			}
			else {
				fill(alerts, []);
			}

			renderStatusStrip(res);
			renderIfc(res.cli ? res.ifc : null, res.qos_stats);
			renderQdma(res.cli ? res.qdma : null);
			renderDpi(res.dpi);
		}

		function refresh() {
			return callSafe(callOverview).then(function(res) {
				applyOverview(res);
			});
		}

		dpiBtn.addEventListener('click', function() {
			var app = dpiApp.value.trim();
			var rateText = dpiRate.value.trim();
			var dscpText = dpiDscp.value.trim();
			var rate = parseInt(rateText, 10);
			var dscp = parseInt(dscpText, 10);

			if (!/^[A-Za-z0-9][A-Za-z0-9_.+-]{0,31}$/.test(app)) {
				setMsg(dpiMsg, _('Application name must be 1 to 32 characters of letters, digits, dot, underscore, plus or dash.'), 'ai-bad');
				return;
			}
			if (!/^[0-9]+$/.test(rateText) || rate < 1 || rate > 10000000) {
				setMsg(dpiMsg, _('Rate must be an integer between 1 and 10000000 KBPS.'), 'ai-bad');
				return;
			}
			if (!/^[0-9]+$/.test(dscpText) || dscp < 0 || dscp > 63) {
				setMsg(dpiMsg, _('DSCP must be an integer between 0 and 63.'), 'ai-bad');
				return;
			}

			setMsg(dpiMsg, _('Applying…'), 'ai-muted');
			dpiBtn.disabled = true;
			callSafe(function() { return callSetDpi(app, rate, dscp); }).then(function(res) {
				dpiBtn.disabled = false;
				if (res && res.ok) {
					if (res.warning)
						setMsg(dpiMsg, _('Rule applied, but the local rule list could not be saved') + ': ' + res.warning, 'ai-warn');
					else
						setMsg(dpiMsg, _('DPI rule applied'), 'ai-ok');
					refresh();
				}
				else {
					setMsg(dpiMsg, _('Applying the DPI rule failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		chSelect.addEventListener('change', updateSelectedInfo);
		qSelect.addEventListener('change', updateSelectedInfo);

		wrrBtn.addEventListener('click', function() {
			var weightText = wrrWeight.value.trim();
			var weight = parseInt(weightText, 10);

			if (!/^[0-9]+$/.test(weightText) || weight < 0 || weight > 65535) {
				setMsg(qdmaActionMsg, _('Weight must be an integer between 0 and 65535.'), 'ai-bad');
				return;
			}

			setMsg(qdmaActionMsg, _('Applying…'), 'ai-muted');
			wrrBtn.disabled = true;
			callSafe(function() { return callSetWrr(selectedChannel(), selectedQueue(), weight); }).then(function(res) {
				wrrBtn.disabled = false;
				if (res && res.ok) {
					setMsg(qdmaActionMsg, _('Weight applied'), 'ai-ok');
					refresh();
				}
				else {
					setMsg(qdmaActionMsg, _('Weight update failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		shaperBtn.addEventListener('click', function() {
			var rateText = shaperRate.value.trim();
			var rate = parseInt(rateText, 10);

			if (!/^[0-9]+$/.test(rateText) || rate < 0 || rate > 100000000000) {
				setMsg(qdmaActionMsg, _('Shaper rate must be an integer between 0 and 100000000000 BPS.'), 'ai-bad');
				return;
			}

			setMsg(qdmaActionMsg, _('Applying…'), 'ai-muted');
			shaperBtn.disabled = true;
			callSafe(function() { return callSetShaper(selectedChannel(), selectedQueue(), rate); }).then(function(res) {
				shaperBtn.disabled = false;
				if (res && res.ok) {
					setMsg(qdmaActionMsg, _('Shaper applied'), 'ai-ok');
					refresh();
				}
				else {
					setMsg(qdmaActionMsg, _('Shaper update failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		globalBtn.addEventListener('click', function() {
			globalBtn.disabled = true;
			setMsg(globalMsg, _('Applying…'), 'ai-muted');
			callSafe(function() {
				return callSaveGlobal(chkEnabled.checked, chkGate.checked, chkDscp.checked, chkRate.checked);
			}).then(function(res) {
				globalBtn.disabled = false;
				if (res && res.ok) {
					setMsg(globalMsg, _('Global toggles saved and applied'), 'ai-ok');
					refresh();
				} else {
					setMsg(globalMsg, _('Save failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		var content = E('div', { 'class': 'ai-qos' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('QoS v2 subsystem status')),
				statusStrip,
				E('div', { 'class': 'ai-card', 'style': 'margin-top: 8px' }, [
					E('div', { 'class': 'ai-row', 'style': 'margin-top: 0' }, [
						E('label', { 'class': 'ai-toggle' }, [chkEnabled, ' ', _('QoS enabled')]),
						E('label', { 'class': 'ai-toggle' }, [chkGate, ' ', _('DPI offload gate')]),
						E('label', { 'class': 'ai-toggle' }, [chkDscp, ' ', _('nftables DSCP remark')]),
						E('label', { 'class': 'ai-toggle' }, [chkRate, ' ', _('nftables DPI rate-limit')]),
						globalBtn,
						globalMsg
					])
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('IFC 64-slot hardware audit')),
				E('div', { 'class': 'ai-card' }, [
					ifcSummary,
					ifcGrid,
					E('div', { 'class': 'ai-legend' }, [
						E('span', {}, [E('span', { 'class': 'ai-legend-swatch ai-h0' }), _('idle')]),
						E('span', {}, [E('span', { 'class': 'ai-legend-swatch ai-h1' }), _('low')]),
						E('span', {}, [E('span', { 'class': 'ai-legend-swatch ai-h2' }), _('medium')]),
						E('span', {}, [E('span', { 'class': 'ai-legend-swatch ai-h3' }), _('high')]),
						E('span', {}, [E('span', { 'class': 'ai-legend-swatch ai-h4' }), _('busiest')])
					]),
					ifcMsg
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('First-packet DPI application rate limiting')),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-row' }, [
						field(_('Application'), dpiApp),
						field(_('Rate (KBPS)'), dpiRate),
						field(_('DSCP'), dpiDscp),
						E('div', { 'class': 'ai-field' }, [
							E('label', {}, ' '),
							dpiBtn
						]),
						dpiMsg
					]),
					E('div', { 'class': 'ai-hint' }, _('Rules are synced into kmod-airoha-dpi (/proc/net/airoha_dpi, ctmark 0xff000000), inet airoha_qos_v2 DSCP remarking, and hardware IFC signatures when matched; rule definitions persist in /etc/airoha-qos-v2/dpi.json.')),
					E('div', { 'style': 'margin-top: 8px' }, dpiTable)
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('QDMA 32x8 weights and shaping')),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-qwrap' }, qdmaGrid),
					qdmaMsg,
					E('div', { 'class': 'ai-hint' }, _('Rows are QDMA channels 0 to 31 and columns are hardware queues 0 to 7. Weights and shaper rates are applied live with qos set-wrr and qos set-shaper.')),
					shaperSummary,
					E('div', { 'class': 'ai-row', 'style': 'margin-top: 10px' }, [
						field(_('Channel'), chSelect),
						field(_('Queue'), qSelect),
						field(_('Weight'), wrrWeight),
						E('div', { 'class': 'ai-field' }, [
							E('label', {}, ' '),
							wrrBtn
						])
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('Shaper rate (BPS)'), shaperRate),
						E('div', { 'class': 'ai-field' }, [
							E('label', {}, ' '),
							shaperBtn
						]),
						qdmaActionMsg
					]),
					qdmaSelInfo
				])
			])
		]);

		fill(ifcGrid, []);
		refresh();
		poll.add(refresh, 5);

		return content;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
