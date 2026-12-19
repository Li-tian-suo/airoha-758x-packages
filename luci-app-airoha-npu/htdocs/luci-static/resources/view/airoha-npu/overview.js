// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha OpenNPU cockpit: per-hart live state, role switching, single-hart
// reset / self-test and idle-core clock and power savings.

'use strict';
'require view';
'require poll';
'require rpc';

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

var ROLE_LABELS = [
	_('Off'),
	_('Supervisor and control'),
	_('Wi-Fi RX / WED offload'),
	_('Wi-Fi TX + CoDel'),
	_('xPON DBA and OAM'),
	_('Tunnel and IPv6'),
	_('IPTV M2U / FQ-CoDel'),
	_('SQM'),
	_('TR-471 / custom')
];

var READY_MAGIC = 0x4F4E5055;

var CSS = [
	'.ai-npu {',
	'  --ai-card-bg: rgba(127,127,127,0.08);',
	'  --ai-card-border: rgba(127,127,127,0.28);',
	'  --ai-ok: #1a7f37;',
	'  --ai-warn: #9a6700;',
	'  --ai-bad: #cf222e;',
	'  --ai-accent: #0969da;',
	'  --ai-muted: rgba(110,118,129,0.95);',
	'  --ai-bar: #0969da;',
	'  color: inherit;',
	'  line-height: 1.45;',
	'  max-width: 1400px;',
	'}',
	'@media (prefers-color-scheme: dark) {',
	'  .ai-npu {',
	'    --ai-card-bg: rgba(255,255,255,0.06);',
	'    --ai-card-border: rgba(255,255,255,0.17);',
	'    --ai-ok: #56d364;',
	'    --ai-warn: #e3b341;',
	'    --ai-bad: #ff7b72;',
	'    --ai-accent: #79c0ff;',
	'    --ai-muted: rgba(200,205,212,0.85);',
	'    --ai-bar: #79c0ff;',
	'  }',
	'}',
	'html.dark .ai-npu, body.dark .ai-npu, [data-theme="dark"] .ai-npu, [data-bs-theme="dark"] .ai-npu {',
	'  --ai-card-bg: rgba(255,255,255,0.06);',
	'  --ai-card-border: rgba(255,255,255,0.17);',
	'  --ai-ok: #56d364;',
	'  --ai-warn: #e3b341;',
	'  --ai-bad: #ff7b72;',
	'  --ai-accent: #79c0ff;',
	'  --ai-muted: rgba(200,205,212,0.85);',
	'  --ai-bar: #79c0ff;',
	'}',
	'.ai-npu h2, .ai-npu h3, .ai-npu h4 {',
	'  color: inherit !important;',
	'  background: none !important;',
	'  border: 0 !important;',
	'  box-shadow: none !important;',
	'  text-shadow: none !important;',
	'  padding: 0 !important;',
	'  margin: 0 0 8px 0 !important;',
	'  min-height: 0 !important;',
	'}',
	'.ai-npu h3.ai-heading { font-size: 1.02em; font-weight: 600; }',
	'.ai-npu .ai-section { margin: 0 0 16px 0; }',
	'.ai-npu .ai-card {',
	'  background: var(--ai-card-bg);',
	'  border: 1px solid var(--ai-card-border);',
	'  border-radius: 6px;',
	'  padding: 10px 12px;',
	'  box-sizing: border-box;',
	'  min-width: 0;',
	'}',
	'.ai-npu .ai-summary { display: flex; flex-wrap: wrap; align-items: center; gap: 10px 16px; font-size: 0.88em; }',
	'.ai-npu .ai-summary-item { display: inline-flex; align-items: center; gap: 6px; }',
	'.ai-npu .ai-hart-grid-wrap { display: grid; grid-template-columns: repeat(auto-fill, minmax(300px, 1fr)); gap: 10px; }',
	'.ai-npu .ai-hart-head { display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 8px; margin-bottom: 6px; }',
	'.ai-npu .ai-hart-id { font-size: 1.05em; font-weight: 600; }',
	'.ai-npu .ai-badge-row { display: flex; flex-wrap: wrap; gap: 6px; margin-bottom: 8px; }',
	'.ai-npu .ai-kv { display: grid; grid-template-columns: repeat(auto-fit, minmax(120px, 1fr)); gap: 6px 10px; margin-bottom: 8px; font-variant-numeric: tabular-nums; }',
	'.ai-npu .ai-kv-label { font-size: 0.75em; opacity: 0.8; }',
	'.ai-npu .ai-kv-value { font-size: 0.98em; font-weight: 600; overflow-wrap: anywhere; }',
	'.ai-npu .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.82em; line-height: 1.5; white-space: nowrap; }',
	'.ai-npu .ai-ok { color: var(--ai-ok); }',
	'.ai-npu .ai-warn { color: var(--ai-warn); }',
	'.ai-npu .ai-bad { color: var(--ai-bad); }',
	'.ai-npu .ai-accent { color: var(--ai-accent); }',
	'.ai-npu .ai-muted { color: var(--ai-muted); }',
	'.ai-npu .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-npu .ai-spark { display: flex; align-items: flex-end; gap: 2px; height: 30px; padding: 3px 4px; border-bottom: 1px solid var(--ai-card-border); box-sizing: border-box; overflow: hidden; }',
	'.ai-npu .ai-spark-bar { flex: 1 1 4px; max-width: 14px; min-height: 1px; background: var(--ai-bar); border-radius: 2px 2px 0 0; opacity: 0.85; }',
	'.ai-npu .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 6px; margin-top: 6px; }',
	'.ai-npu .ai-msg { font-size: 0.82em; overflow-wrap: anywhere; }',
	'.ai-npu .ai-input { min-width: 0; max-width: 100%; }',
	'.ai-npu .ai-hint { font-size: 0.8em; opacity: 0.78; margin-top: 4px; }',
	'.ai-npu .ai-alert { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-bad); color: var(--ai-bad); margin-bottom: 12px; }',
	'.ai-npu .ai-empty { padding: 14px; }'
].join('\n');

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function fmtInt(v) {
	if (!isNum(v))
		return null;
	return String(Math.round(v));
}

function fill(node, children) {
	node.textContent = '';
	for (var i = 0; i < children.length; i++)
		node.appendChild(children[i]);
}

function badge(text, cls) {
	return E('span', { 'class': 'ai-badge ' + (cls || '') }, text);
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

function roleLabel(role) {
	if (role != null && ROLE_LABELS[role])
		return ROLE_LABELS[role];
	return null;
}

return view.extend({
	render: function() {
		var cards = {};
		var lastIds = '';
		var wifiProfile = null;
		var grid = E('div', { 'class': 'ai-hart-grid-wrap' });
		var alerts = E('div', {});
		var summary = E('div', { 'class': 'ai-summary' });
		var globalMsg = E('span', { 'class': 'ai-msg' });
		var sleepBtn = E('button', {
			'type': 'button',
			'class': 'btn cbi-button cbi-button-action'
		}, _('Power off idle harts'));

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function setBusy(st, busy) {
			st.busy = busy;
			st.applyBtn.disabled = busy;
			st.resetBtn.disabled = busy;
			st.testBtn.disabled = busy;
			st.select.disabled = busy;
			st.powerBtn.disabled = busy || !st.lastRec || typeof st.lastRec.clock_on !== 'boolean';
		}

		function renderSpark(st) {
			st.spark.textContent = '';
			var max = 1;
			for (var i = 0; i < st.history.length; i++)
				if (st.history[i] > max)
					max = st.history[i];

			for (var j = 0; j < st.history.length; j++) {
				var v = st.history[j] < 0 ? 0 : st.history[j];
				var pct = Math.round((v / max) * 100);
				st.spark.appendChild(E('div', {
					'class': 'ai-spark-bar',
					'style': 'height:' + Math.max(pct, 1) + '%',
					'title': String(st.history[j])
				}));
			}
		}

		function updateCard(st, rec) {
			st.lastRec = rec;

			var role = rec.role;
			st.roleBadge.textContent = role != null ? roleLabel(role) : _('unavailable');
			st.roleBadge.className = 'ai-badge ' + (role == null ? 'ai-muted' : (role === 0 ? 'ai-muted' : 'ai-accent'));

			if (typeof rec.online === 'boolean') {
				st.onlineBadge.textContent = rec.online ? _('online') : _('offline');
				st.onlineBadge.className = 'ai-badge ' + (rec.online ? 'ai-ok' : 'ai-bad');
			}
			else {
				st.onlineBadge.textContent = _('unavailable');
				st.onlineBadge.className = 'ai-badge ai-muted';
			}

			if (typeof rec.clock_on === 'boolean') {
				st.clockBadge.textContent = rec.clock_on ? _('clock on') : _('clock off');
				st.clockBadge.className = 'ai-badge ' + (rec.clock_on ? 'ai-ok' : 'ai-muted');
				st.powerBtn.textContent = rec.clock_on ? _('Power off') : _('Power on');
			}
			else {
				st.clockBadge.textContent = _('unavailable');
				st.clockBadge.className = 'ai-badge ai-muted';
			}

			var hb = isNum(rec.heartbeat) ? rec.heartbeat : null;
			if (hb != null) {
				st.hbVal.textContent = fmtInt(hb);
				st.hbVal.className = 'ai-kv-value';
				if (st.lastHeartbeat != null) {
					var delta = hb - st.lastHeartbeat;
					st.history.push(delta);
					if (st.history.length > 24)
						st.history.shift();
					st.deltaVal.textContent = (delta > 0 ? '+' : '') + fmtInt(delta);
					st.deltaVal.className = 'ai-kv-value';
				}
				else {
					st.deltaVal.textContent = '—';
					st.deltaVal.className = 'ai-kv-value ai-muted';
				}
				st.lastHeartbeat = hb;
			}
			else {
				st.hbVal.textContent = _('unavailable');
				st.hbVal.className = 'ai-kv-value ai-unavailable';
				st.deltaVal.textContent = _('unavailable');
				st.deltaVal.className = 'ai-kv-value ai-unavailable';
				st.lastHeartbeat = null;
			}
			renderSpark(st);

			if (isNum(rec.faults)) {
				st.faultsVal.textContent = fmtInt(rec.faults);
				st.faultsVal.className = 'ai-kv-value' + (rec.faults > 0 ? ' ai-bad' : '');
			}
			else {
				st.faultsVal.textContent = _('unavailable');
				st.faultsVal.className = 'ai-kv-value ai-unavailable';
			}

			if (isNum(rec.mailbox_timeouts)) {
				st.mboxVal.textContent = fmtInt(rec.mailbox_timeouts);
				st.mboxVal.className = 'ai-kv-value' + (rec.mailbox_timeouts > 0 ? ' ai-bad' : '');
			}
			else {
				st.mboxVal.textContent = _('unavailable');
				st.mboxVal.className = 'ai-kv-value ai-unavailable';
			}

			st.appVal.textContent = rec.app != null ? rec.app : _('unavailable');
			st.appVal.className = 'ai-kv-value' + (rec.app == null ? ' ai-unavailable' : '');

			st.appStateVal.textContent = rec.app_state != null ? rec.app_state : _('unavailable');
			st.appStateVal.className = 'ai-kv-value' + (rec.app_state == null ? ' ai-unavailable' : '');

			if (!st.selectDirty && role != null)
				st.select.value = String(role);

			st.powerBtn.disabled = st.busy || typeof rec.clock_on !== 'boolean';
		}

		function kv(label, valueNode) {
			return E('div', {}, [
				E('div', { 'class': 'ai-kv-label' }, label),
				valueNode
			]);
		}

		function buildCard(rec) {
			var st = {
				hart: rec.hart,
				selectDirty: false,
				busy: false,
				lastHeartbeat: null,
				history: [],
				lastRec: null
			};

			st.roleBadge = E('span', { 'class': 'ai-badge ai-muted' }, _('unavailable'));
			st.onlineBadge = E('span', { 'class': 'ai-badge ai-muted' }, _('unavailable'));
			st.clockBadge = E('span', { 'class': 'ai-badge ai-muted' }, _('unavailable'));
			st.hbVal = E('div', { 'class': 'ai-kv-value ai-unavailable' }, _('unavailable'));
			st.deltaVal = E('div', { 'class': 'ai-kv-value ai-unavailable' }, _('unavailable'));
			st.faultsVal = E('div', { 'class': 'ai-kv-value ai-unavailable' }, _('unavailable'));
			st.mboxVal = E('div', { 'class': 'ai-kv-value ai-unavailable' }, _('unavailable'));
			st.appVal = E('div', { 'class': 'ai-kv-value ai-unavailable' }, _('unavailable'));
			st.appStateVal = E('div', { 'class': 'ai-kv-value ai-unavailable' }, _('unavailable'));
			st.spark = E('div', { 'class': 'ai-spark' });
			st.msg = E('span', { 'class': 'ai-msg ai-muted' });

			st.select = E('select', { 'class': 'ai-input cbi-input-select' });
			for (var i = 0; i < ROLE_LABELS.length; i++) {
				if ((wifiProfile == null || wifiProfile === 0) && (i === 2 || i === 3 || i === 8))
					continue;
				st.select.appendChild(E('option', { 'value': String(i) }, ROLE_LABELS[i]));
			}

			st.applyBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Apply role'));
			st.resetBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-reset' }, _('Reset hart'));
			st.testBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-action' }, _('Self-test'));
			st.powerBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-action' }, _('Power off'));

			st.select.addEventListener('change', function() {
				st.selectDirty = true;
			});

			st.applyBtn.addEventListener('click', function() {
				if (st.busy)
					return;
				var role = parseInt(st.select.value, 10);
				if (!(role >= 0 && role <= 8))
					return;
				if ((wifiProfile == null || wifiProfile === 0) && (role === 2 || role === 3 || role === 8))
					return;
				setBusy(st, true);
				setMsg(st.msg, _('Applying…'), 'ai-muted');
				callSafe(function() { return callSetRole(st.hart, role); }).then(function(res) {
					setBusy(st, false);
					if (res && res.ok) {
						st.selectDirty = false;
						st.select.value = String(role);
						setMsg(st.msg, _('Role applied'), 'ai-ok');
						refresh();
					}
					else {
						setMsg(st.msg, _('Role change failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
					}
				});
			});

			st.resetBtn.addEventListener('click', function() {
				if (st.busy)
					return;
				if (!confirm(_('Reset Hart %d now?').format(st.hart)))
					return;
				setBusy(st, true);
				setMsg(st.msg, _('Resetting hart…'), 'ai-muted');
				callSafe(function() { return callResetHart(st.hart); }).then(function(res) {
					setBusy(st, false);
					if (res && res.ok) {
						setMsg(st.msg, _('Hart reset completed'), 'ai-ok');
						refresh();
					}
					else {
						setMsg(st.msg, _('Hart reset failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
					}
				});
			});

			st.testBtn.addEventListener('click', function() {
				runSelfTest(st);
			});

			st.powerBtn.addEventListener('click', function() {
				if (st.busy || !st.lastRec || typeof st.lastRec.clock_on !== 'boolean')
					return;
				var on = st.lastRec.clock_on ? 0 : 1;
				var question = on ? _('Power on Hart %d now?').format(st.hart)
					: _('Power off Hart %d now?').format(st.hart);
				if (!confirm(question))
					return;
				setBusy(st, true);
				setMsg(st.msg, _('Applying…'), 'ai-muted');
				callSafe(function() { return callSetPower(st.hart, on); }).then(function(res) {
					setBusy(st, false);
					if (res && res.ok) {
						setMsg(st.msg, on ? _('Hart powered on') : _('Hart powered off'), 'ai-ok');
						refresh();
					}
					else {
						setMsg(st.msg, _('Power change failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
					}
				});
			});

			st.root = E('div', { 'class': 'ai-card ai-hart-card' }, [
				E('div', { 'class': 'ai-hart-head' }, [
					E('span', { 'class': 'ai-hart-id' }, _('Hart') + ' ' + rec.hart),
					st.roleBadge
				]),
				E('div', { 'class': 'ai-badge-row' }, [st.onlineBadge, st.clockBadge]),
				E('div', { 'class': 'ai-kv' }, [
					kv(_('Heartbeat'), st.hbVal),
					kv(_('Heartbeat delta'), st.deltaVal),
					kv(_('Faults'), st.faultsVal),
					kv(_('Mailbox timeouts'), st.mboxVal),
					kv(_('Application'), st.appVal),
					kv(_('Application state'), st.appStateVal)
				]),
				E('div', { 'class': 'ai-kv-label' }, _('Heartbeat activity (newest sample on the right)')),
				st.spark,
				E('div', { 'class': 'ai-row' }, [st.select, st.applyBtn]),
				E('div', { 'class': 'ai-row' }, [st.powerBtn, st.resetBtn, st.testBtn]),
				st.msg
			]);

			cards[rec.hart] = st;
			return st.root;
		}

		function findHart(ov, hart) {
			if (!ov || !ov.harts || !ov.harts.ok || !ov.harts.data)
				return null;
			for (var i = 0; i < ov.harts.data.length; i++)
				if (ov.harts.data[i].hart === hart)
					return ov.harts.data[i];
			return null;
		}

		function runSelfTest(st) {
			if (st.busy)
				return;
			if (!confirm(_('Reset Hart %d and verify that its heartbeat advances?').format(st.hart)))
				return;

			setBusy(st, true);
			setMsg(st.msg, _('Self-test: resetting hart…'), 'ai-muted');

			callSafe(function() { return callResetHart(st.hart); }).then(function(res) {
				if (!res || !res.ok) {
					setBusy(st, false);
					setMsg(st.msg, _('Self-test failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
					return;
				}

				var tries = 0, prev = null, done = false;
				setMsg(st.msg, _('Self-test: waiting for heartbeat activity…'), 'ai-muted');

				var timer = setInterval(function() {
					tries++;
					callSafe(callOverview).then(function(ov) {
						if (done)
							return;
						var rec = findHart(ov, st.hart);
						var hb = (rec && isNum(rec.heartbeat)) ? rec.heartbeat : null;

						if (hb != null) {
							if (prev != null && hb > prev) {
								done = true;
								clearInterval(timer);
								setBusy(st, false);
								setMsg(st.msg, _('Self-test passed: heartbeat advanced after reset'), 'ai-ok');
								return;
							}
							prev = hb;
						}

						if (tries >= 15) {
							done = true;
							clearInterval(timer);
							setBusy(st, false);
							setMsg(st.msg, _('Self-test failed: heartbeat did not advance within 15 seconds'), 'ai-bad');
						}
					});
				}, 1000);
			});
		}

		function ensureCards(list) {
			var ids = [];
			for (var i = 0; i < list.length; i++)
				ids.push(String(list[i].hart));
			var key = ids.join(',') + '|' + String(wifiProfile);

			if (key !== lastIds) {
				lastIds = key;
				cards = {};
				fill(grid, []);
				for (var j = 0; j < list.length; j++)
					grid.appendChild(buildCard(list[j]));
			}

			for (var k = 0; k < list.length; k++) {
				var st = cards[list[k].hart];
				if (st)
					updateCard(st, list[k]);
			}
		}

		function applyOverview(res) {
			if (!res) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('The Airoha control backend did not answer.'))]);
				fill(summary, []);
				return;
			}

			if (res.__rpcError) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('RPC request failed') + (res.__rpcError ? ': ' + res.__rpcError : ''))]);
				return;
			}

			if (!res.cli) {
				fill(alerts, [E('div', { 'class': 'ai-alert' },
					_('The SoC control CLI (airoha-soc-ctl) is not installed. NPU telemetry and controls are unavailable.'))]);
				fill(summary, []);
				fill(grid, [E('div', { 'class': 'ai-card ai-empty ai-unavailable' }, _('unavailable'))]);
				lastIds = '';
				cards = {};
				return;
			}

			fill(alerts, []);

			wifiProfile = (res.wifi_profile == null) ? null : res.wifi_profile;

			var items = [];

			var caps = (res.caps && res.caps.ok) ? res.caps.data : null;
			if (caps) {
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Chip family') + ':'),
					E('span', {}, caps.chip != null ? String(caps.chip) : _('unavailable'))
				]));
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Revision') + ':'),
					E('span', {}, caps.revision != null ? String(caps.revision) : _('unavailable'))
				]));
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('NPU harts') + ':'),
					E('span', {}, caps.harts != null ? String(caps.harts) : _('unavailable'))
				]));
			}
			else {
				items.push(E('span', { 'class': 'ai-unavailable' }, _('Capability information is unavailable') + ': ' + boxErrorText(res.caps)));
			}

			if (isNum(res.ready_magic)) {
				var magic = '0x' + res.ready_magic.toString(16).toUpperCase();
				var magicOk = res.ready_magic === READY_MAGIC;
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Ready magic') + ':'),
					E('span', {}, magic),
					badge(magicOk ? _('ready') : _('unexpected value'), magicOk ? 'ai-ok' : 'ai-warn')
				]));
			}
			else {
				items.push(E('span', { 'class': 'ai-summary-item' }, [
					E('span', { 'class': 'ai-muted' }, _('Ready magic') + ':'),
					E('span', { 'class': 'ai-unavailable' }, _('unavailable'))
				]));
			}

			fill(summary, items);

			if (res.has_npu === false) {
				fill(alerts, [E('div', { 'class': 'ai-card ai-hint' },
					_('NPU harts are inactive or disabled in Device Tree on this board profile; Ethernet and PON forwarding runs in standalone PPE mode.'))]);
				fill(grid, [E('div', { 'class': 'ai-card ai-empty ai-unavailable' }, _('No NPU harts active on this board'))]);
				lastIds = '';
				cards = {};
			}
			else if (res.harts && res.harts.ok) {
				ensureCards(res.harts.data || []);
				if ((res.harts.data || []).length === 0) {
					fill(grid, [E('div', { 'class': 'ai-card ai-empty ai-unavailable' }, _('No hart records were reported.'))]);
					lastIds = '';
					cards = {};
				}
			}
			else {
				fill(alerts, [E('div', { 'class': 'ai-alert' },
					_('NPU status is unavailable') + ': ' + boxErrorText(res.harts))]);
				if (lastIds === '')
					fill(grid, [E('div', { 'class': 'ai-card ai-empty ai-unavailable' }, _('unavailable'))]);
			}
		}

		function refresh() {
			return callSafe(callOverview).then(function(res) {
				applyOverview(res);
			});
		}

		sleepBtn.addEventListener('click', function() {
			var targets = [];
			Object.keys(cards).forEach(function(id) {
				var st = cards[id];
				if (st.lastRec && st.lastRec.role === 0 && st.lastRec.clock_on === true)
					targets.push(st);
			});

			if (targets.length === 0) {
				setMsg(globalMsg, _('No idle hart has its clock powered on.'), 'ai-muted');
				return;
			}

			if (!confirm(_('Power off %d idle hart(s) now?').format(targets.length)))
				return;

			setMsg(globalMsg, _('Powering off idle harts…'), 'ai-muted');
			sleepBtn.disabled = true;
			var failed = [];
			var chain = Promise.resolve();

			targets.forEach(function(st) {
				chain = chain.then(function() {
					return callSafe(function() { return callSetPower(st.hart, 0); }).then(function(res) {
						if (!res || !res.ok)
							failed.push(st.hart);
					});
				});
			});

			chain.then(function() {
				sleepBtn.disabled = false;
				if (failed.length)
					setMsg(globalMsg, _('Some harts could not be powered off') + ': ' + failed.join(', '), 'ai-bad');
				else
					setMsg(globalMsg, _('Idle harts powered off'), 'ai-ok');
				refresh();
			});
		});

		var content = E('div', { 'class': 'ai-npu' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('OpenNPU status')),
				summary,
				E('div', { 'class': 'ai-row' }, [
					sleepBtn,
					globalMsg
				]),
				E('div', { 'class': 'ai-hint' }, _('Idle harts with role Off and their clock still powered on can be powered off here to save clock and SRAM power. Each hart can be reset, self-tested or re-assigned independently.'))
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('RV32 harts')),
				grid
			])
		]);

		refresh();
		poll.add(refresh, 5);

		return content;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
