// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha QoS v2: Time-of-day QoS schedules and RTT EWMA autorate tuning.

'use strict';
'require view';
'require poll';
'require rpc';

var callScheduleStatus = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'scheduleStatus',
	params: []
});

var callSaveSchedule = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'saveSchedule',
	params: ['id', 'name', 'enabled', 'days', 'start_time', 'end_time', 'action', 'profile', 'wan_up_kbps', 'wan_down_kbps']
});

var callDelSchedule = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'delSchedule',
	params: ['id']
});

var callSaveAutorate = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'saveAutorate',
	params: [
		'scheduler_enabled', 'scheduler_interval_s',
		'enabled', 'wan_dev', 'qdma_channel', 'reflectors', 'interval_ms',
		'up_min_kbps', 'up_base_kbps', 'up_max_kbps',
		'down_min_kbps', 'down_base_kbps', 'down_max_kbps',
		'rtt_low_ms', 'rtt_high_ms'
	]
});

var callServiceAction = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'serviceAction',
	params: ['service', 'action']
});

var CSS = [
	'.ai-qos { --ai-card-bg: rgba(127,127,127,0.08); --ai-card-border: rgba(127,127,127,0.28); --ai-ok: #1a7f37; --ai-warn: #9a6700; --ai-bad: #cf222e; --ai-accent: #0969da; --ai-muted: rgba(110,118,129,0.95); max-width: 1300px; line-height: 1.45; }',
	'@media (prefers-color-scheme: dark) { .ai-qos { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); } }',
	'html.dark .ai-qos, body.dark .ai-qos, [data-theme="dark"] .ai-qos, [data-bs-theme="dark"] .ai-qos { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); }',
	'.ai-qos .ai-section { margin: 0 0 16px 0; }',
	'.ai-qos h3.ai-heading { font-size: 1.02em; font-weight: 600; margin: 0 0 8px 0; color: inherit; background: none; border: 0; }',
	'.ai-qos .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; }',
	'.ai-qos .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-bottom: 8px; }',
	'.ai-qos .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 120px; flex: 0 1 170px; }',
	'.ai-qos .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-qos .ai-table-wrap { overflow-x: auto; }',
	'.ai-qos table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-qos table.ai-table th, .ai-qos table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-qos .ai-badge { display: inline-block; padding: 0.05em 0.5em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.78em; }',
	'.ai-qos .ai-ok { color: var(--ai-ok); } .ai-qos .ai-warn { color: var(--ai-warn); } .ai-qos .ai-bad { color: var(--ai-bad); } .ai-qos .ai-accent { color: var(--ai-accent); } .ai-qos .ai-muted { color: var(--ai-muted); }',
	'.ai-qos .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 4px; }',
	'.ai-qos .ai-msg { font-size: 0.85em; }',
	'.ai-qos .ai-toggle { display: inline-flex; align-items: center; gap: 5px; font-size: 0.86em; cursor: pointer; }',
	'.ai-qos .ai-strip { display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr)); gap: 8px; margin-bottom: 10px; }',
	'.ai-qos .ai-stat { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 8px 10px; }',
	'.ai-qos .ai-stat-label { font-size: 0.78em; color: var(--ai-muted); }',
	'.ai-qos .ai-stat-val { font-size: 0.96em; font-weight: 600; margin-top: 2px; font-variant-numeric: tabular-nums; }'
].join('\n');

var DAY_LIST = ['mon', 'tue', 'wed', 'thu', 'fri', 'sat', 'sun'];

function fill(node, children) {
	node.textContent = '';
	for (var i = 0; i < children.length; i++)
		node.appendChild(children[i]);
}

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(e) {
		return { ok: false, error: (e && e.message) ? e.message : 'RPC error' };
	});
}

function statCard(label, val, cls) {
	return E('div', { 'class': 'ai-stat' }, [
		E('div', { 'class': 'ai-stat-label' }, label),
		E('div', { 'class': 'ai-stat-val ' + (cls || '') }, val)
	]);
}

return view.extend({
	render: function() {
		var loaded = false;
		var liveStrip = E('div', { 'class': 'ai-strip' });
		var schedTable = E('div', {});
		var schedMsg = E('span', { 'class': 'ai-msg' });
		var autoMsg = E('span', { 'class': 'ai-msg' });

		// Schedule rule form
		var sId = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '48', 'placeholder': _('auto') });
		var sName = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '48', 'placeholder': _('Night quiet mode') });
		var sStart = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '5', 'value': '22:00', 'placeholder': '22:00' });
		var sEnd = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '5', 'value': '07:00', 'placeholder': '07:00' });
		var sAction = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'apply' }, _('Apply shapers + DPI')),
			E('option', { 'value': 'shaper' }, _('Shapers only')),
			E('option', { 'value': 'dpi_sync' }, _('DPI sync only'))
		]);
		var sProfile = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'normal' }, 'normal'),
			E('option', { 'value': 'gaming' }, 'gaming'),
			E('option', { 'value': 'work' }, 'work'),
			E('option', { 'value': 'quiet' }, 'quiet')
		]);
		var sUp = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '0', 'max': '10000000', 'value': '0' });
		var sDown = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '0', 'max': '10000000', 'value': '0' });
		var sEn = E('input', { 'type': 'checkbox', 'checked': 'checked' });
		var dayChecks = {};
		var dayEls = [];
		for (var d = 0; d < DAY_LIST.length; d++) {
			dayChecks[DAY_LIST[d]] = E('input', { 'type': 'checkbox', 'checked': 'checked' });
			dayEls.push(E('label', { 'class': 'ai-toggle' }, [dayChecks[DAY_LIST[d]], ' ', DAY_LIST[d]]));
		}
		var sSaveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Save schedule'));
		var runOnceBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button' }, _('Evaluate now'));

		// Scheduler + Autorate controls
		var scEn = E('input', { 'type': 'checkbox' });
		var scInt = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '10', 'max': '300', 'value': '30' });
		var arEn = E('input', { 'type': 'checkbox' });
		var arDev = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '15', 'value': 'eth0' });
		var arCh = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '0', 'max': '31', 'value': '0' });
		var arRefl = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'value': '1.1.1.1 8.8.8.8 223.5.5.5' });
		var arInt = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '500', 'max': '10000', 'value': '1000' });
		var arUpMin = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'value': '20000' });
		var arUpBase = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'value': '100000' });
		var arUpMax = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'value': '300000' });
		var arDnMin = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'value': '50000' });
		var arDnBase = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'value': '300000' });
		var arDnMax = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'value': '900000' });
		var arLow = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'value': '10' });
		var arHigh = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'value': '25' });
		var arSaveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Save scheduler & autorate'));

		function field(label, el) {
			return E('div', { 'class': 'ai-field' }, [E('label', {}, label), el]);
		}

		function setMsg(node, txt, cls) {
			node.textContent = txt || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function selectedDays() {
			var out = [];
			for (var i = 0; i < DAY_LIST.length; i++)
				if (dayChecks[DAY_LIST[i]].checked)
					out.push(DAY_LIST[i]);
			return out.length === 7 ? 'all' : out.join(' ');
		}

		function applyDays(str) {
			var raw = (str || 'all').toLowerCase();
			var all = (raw === 'all' || raw === '*' || raw === '');
			for (var i = 0; i < DAY_LIST.length; i++) {
				var d = DAY_LIST[i];
				dayChecks[d].checked = all || raw.indexOf(d) >= 0 || raw.indexOf(String(i + 1)) >= 0;
			}
		}

		function renderSchedules(list) {
			if (!list || !list.length) {
				fill(schedTable, [E('div', { 'class': 'ai-hint' }, _('No time-of-day schedules configured yet.'))]);
				return;
			}
			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Name')),
				E('th', {}, _('Days')),
				E('th', {}, _('Window')),
				E('th', {}, _('Profile / Action')),
				E('th', {}, _('WAN Up / Down (KBPS)')),
				E('th', {}, _('Status')),
				E('th', {}, _('Action'))
			]));
			var tbody = E('tbody', {});
			for (var i = 0; i < list.length; i++) {
				(function(s) {
					var editBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-edit' }, _('Edit'));
					editBtn.addEventListener('click', function() {
						sId.value = s.id;
						sName.value = s.name || s.id;
						sStart.value = s.start_time || '00:00';
						sEnd.value = s.end_time || '23:59';
						sAction.value = s.action || 'apply';
						sProfile.value = s.profile || 'normal';
						sUp.value = String(s.wan_up_kbps || 0);
						sDown.value = String(s.wan_down_kbps || 0);
						sEn.checked = (s.enabled !== false);
						applyDays(s.days);
					});
					var delBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-remove' }, _('Delete'));
					delBtn.addEventListener('click', function() {
						if (!confirm(_('Delete schedule "%s"?').format(s.name || s.id))) return;
						delBtn.disabled = true;
						callSafe(function() { return callDelSchedule(s.id); }).then(refresh);
					});
					tbody.appendChild(E('tr', {}, [
						E('td', {}, s.name || s.id),
						E('td', {}, s.days || 'all'),
						E('td', {}, (s.start_time || '00:00') + ' – ' + (s.end_time || '23:59')),
						E('td', {}, (s.profile || 'normal') + ' / ' + (s.action || 'apply')),
						E('td', {}, String(s.wan_up_kbps || 0) + ' / ' + String(s.wan_down_kbps || 0)),
						E('td', {}, E('span', { 'class': 'ai-badge ' + (s.enabled ? 'ai-ok' : 'ai-muted') }, s.enabled ? _('enabled') : _('disabled'))),
						E('td', {}, E('div', { 'style': 'display:flex;gap:4px;' }, [editBtn, delBtn]))
					]));
				})(list[i]);
			}
			fill(schedTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function refresh() {
			return callSafe(callScheduleStatus).then(function(res) {
				if (!res || !res.ok) return;
				var sr = res.scheduler_runtime || {};
				var ar = res.autorate_runtime || {};
				fill(liveStrip, [
					statCard(_('Scheduler'), sr.running ? (sr.active_schedules || _('idle')) : _('stopped'), sr.running ? 'ai-ok' : 'ai-muted'),
					statCard(_('Autorate state'), ar.running ? (ar.state || _('active')) : _('stopped'), ar.running ? (ar.state === 'throttling' ? 'ai-warn' : 'ai-ok') : 'ai-muted'),
					statCard(_('RTT / Baseline'), (ar.rtt_ms != null ? ar.rtt_ms + ' ms' : '—') + ' / ' + (ar.baseline_ms != null ? ar.baseline_ms + ' ms' : '—'), ''),
					statCard(_('Delta RTT'), ar.delta_ms != null ? ('Δ' + ar.delta_ms + ' ms') : '—', (ar.delta_ms != null && ar.delta_ms >= 25) ? 'ai-warn' : ''),
					statCard(_('Ceiling Up / Down'), (ar.up_kbps ? (ar.up_kbps + 'k') : '—') + ' / ' + (ar.down_kbps ? (ar.down_kbps + 'k') : '—'), ''),
					statCard(_('Reflector / Backend'), (ar.reflector || '—') + ' · ' + (ar.backend || 'none'), 'ai-muted')
				]);
				renderSchedules(res.schedules || []);
				if (!loaded) {
					loaded = true;
					var sc = res.scheduler || {};
					var ac = res.autorate || {};
					scEn.checked = (sc.enabled === true);
					scInt.value = String(sc.interval_s || 30);
					arEn.checked = (ac.enabled === true);
					arDev.value = ac.wan_dev || 'eth0';
					arCh.value = String(ac.qdma_channel || 0);
					arRefl.value = ac.reflectors || '1.1.1.1 8.8.8.8 223.5.5.5';
					arInt.value = String(ac.interval_ms || 1000);
					arUpMin.value = String(ac.up_min_kbps || 20000);
					arUpBase.value = String(ac.up_base_kbps || 100000);
					arUpMax.value = String(ac.up_max_kbps || 300000);
					arDnMin.value = String(ac.down_min_kbps || 50000);
					arDnBase.value = String(ac.down_base_kbps || 300000);
					arDnMax.value = String(ac.down_max_kbps || 900000);
					arLow.value = String(ac.rtt_low_ms || 10);
					arHigh.value = String(ac.rtt_high_ms || 25);
				}
			});
		}

		sSaveBtn.addEventListener('click', function() {
			var days = selectedDays();
			if (!days) {
				setMsg(schedMsg, _('Select at least one day of the week.'), 'ai-bad');
				return;
			}
			sSaveBtn.disabled = true;
			setMsg(schedMsg, _('Saving…'), 'ai-muted');
			callSafe(function() {
				return callSaveSchedule(
					sId.value.trim(), sName.value.trim(), sEn.checked, days,
					sStart.value.trim(), sEnd.value.trim(), sAction.value, sProfile.value,
					parseInt(sUp.value, 10) || 0, parseInt(sDown.value, 10) || 0
				);
			}).then(function(res) {
				sSaveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(schedMsg, _('Schedule saved'), 'ai-ok');
					sId.value = '';
					refresh();
				} else {
					setMsg(schedMsg, _('Save failed') + ': ' + (res && res.error ? res.error : ''), 'ai-bad');
				}
			});
		});

		runOnceBtn.addEventListener('click', function() {
			runOnceBtn.disabled = true;
			callSafe(function() { return callServiceAction('sched', 'run_once'); }).then(function(res) {
				runOnceBtn.disabled = false;
				setMsg(schedMsg, (res && res.ok) ? _('Evaluation completed') : _('Evaluation failed'), (res && res.ok) ? 'ai-ok' : 'ai-bad');
				refresh();
			});
		});

		arSaveBtn.addEventListener('click', function() {
			arSaveBtn.disabled = true;
			setMsg(autoMsg, _('Saving…'), 'ai-muted');
			callSafe(function() {
				return callSaveAutorate(
					scEn.checked, parseInt(scInt.value, 10) || 30,
					arEn.checked, arDev.value.trim(), parseInt(arCh.value, 10) || 0,
					arRefl.value.trim(), parseInt(arInt.value, 10) || 1000,
					parseInt(arUpMin.value, 10) || 20000,
					parseInt(arUpBase.value, 10) || 100000,
					parseInt(arUpMax.value, 10) || 300000,
					parseInt(arDnMin.value, 10) || 50000,
					parseInt(arDnBase.value, 10) || 300000,
					parseInt(arDnMax.value, 10) || 900000,
					parseInt(arLow.value, 10) || 10,
					parseInt(arHigh.value, 10) || 25
				);
			}).then(function(res) {
				arSaveBtn.disabled = false;
				if (res && res.ok) {
					loaded = false;
					setMsg(autoMsg, _('Scheduler & autorate settings saved'), 'ai-ok');
					refresh();
				} else {
					setMsg(autoMsg, _('Save failed') + ': ' + (res && res.error ? res.error : ''), 'ai-bad');
				}
			});
		});

		var node = E('div', { 'class': 'ai-qos' }, [
			E('style', {}, CSS),
			liveStrip,
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Time-of-day QoS schedules')),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-row' }, [
						field(_('ID (optional)'), sId),
						field(_('Name'), sName),
						field(_('Start (HH:MM)'), sStart),
						field(_('End (HH:MM)'), sEnd),
						field(_('Profile'), sProfile),
						field(_('Action'), sAction),
						field(_('WAN Up (KBPS)'), sUp),
						field(_('WAN Down (KBPS)'), sDown)
					]),
					E('div', { 'class': 'ai-row' }, dayEls.concat([
						E('label', { 'class': 'ai-toggle' }, [sEn, ' ', _('Enabled')]),
						sSaveBtn,
						runOnceBtn,
						schedMsg
					])),
					E('div', { 'class': 'ai-hint' }, _('Overnight windows (for example 22:00 to 07:00) wrap across midnight automatically.')),
					E('div', { 'style': 'margin-top:8px' }, schedTable)
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Scheduler daemon & RTT EWMA autorate')),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-row' }, [
						E('label', { 'class': 'ai-toggle' }, [scEn, ' ', _('Enable schedule daemon')]),
						field(_('Schedule poll (s)'), scInt),
						E('label', { 'class': 'ai-toggle' }, [arEn, ' ', _('Enable RTT autorate')])
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('WAN device'), arDev),
						field(_('QDMA channel'), arCh),
						field(_('Reflectors (space-sep)'), arRefl),
						field(_('Probe interval (ms)'), arInt)
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('Up min (KBPS)'), arUpMin),
						field(_('Up base (KBPS)'), arUpBase),
						field(_('Up max (KBPS)'), arUpMax),
						field(_('Down min (KBPS)'), arDnMin),
						field(_('Down base (KBPS)'), arDnBase),
						field(_('Down max (KBPS)'), arDnMax)
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('RTT low delta (ms)'), arLow),
						field(_('RTT high delta (ms)'), arHigh),
						arSaveBtn,
						autoMsg
					]),
					E('div', { 'class': 'ai-hint' }, _('Autorate reduces shaper ceiling by 15% when delta-RTT reaches the high threshold and recovers gently by 3% when delta-RTT stays below the low threshold. Disabled by default.'))
				])
			])
		]);

		refresh();
		poll.add(refresh, 5);
		return node;
	},
	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
