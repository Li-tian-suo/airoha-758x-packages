// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha xPON cockpit: line state, authentication, 5 second A2h optical
// power poll, T-CONT table, PPE offload overview and observed line events.

'use strict';
'require view';
'require poll';
'require rpc';

var callOverview = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'overview',
	params: []
});

var callOptical = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'optical',
	params: []
});

var callSetMode = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setMode',
	params: ['mode']
});

var callSetAuth = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setAuth',
	params: ['loid', 'password', 'sn', 'regId', 'vendor']
});

var callSetTxDisable = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setTxDisable',
	params: ['disabled']
});

var callSetOamd = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setOamd',
	params: ['oui', 'loid_pad', 'equipment_id']
});

var MODE_LABELS = [
	_('Off'),
	_('GPON'),
	_('XG-PON'),
	_('XGS-PON'),
	_('EPON 1G'),
	_('10G-EPON asymmetric'),
	_('10G-EPON symmetric')
];

var CSS = [
	'.ai-pon {',
	'  --ai-card-bg: rgba(127,127,127,0.08);',
	'  --ai-card-border: rgba(127,127,127,0.28);',
	'  --ai-ok: #1a7f37;',
	'  --ai-warn: #9a6700;',
	'  --ai-bad: #cf222e;',
	'  --ai-accent: #0969da;',
	'  --ai-muted: rgba(110,118,129,0.95);',
	'  color: inherit;',
	'  line-height: 1.45;',
	'  max-width: 1200px;',
	'}',
	'@media (prefers-color-scheme: dark) {',
	'  .ai-pon {',
	'    --ai-card-bg: rgba(255,255,255,0.06);',
	'    --ai-card-border: rgba(255,255,255,0.17);',
	'    --ai-ok: #56d364;',
	'    --ai-warn: #e3b341;',
	'    --ai-bad: #ff7b72;',
	'    --ai-accent: #79c0ff;',
	'    --ai-muted: rgba(200,205,212,0.85);',
	'  }',
	'}',
	'html.dark .ai-pon, body.dark .ai-pon, [data-theme="dark"] .ai-pon, [data-bs-theme="dark"] .ai-pon {',
	'  --ai-card-bg: rgba(255,255,255,0.06);',
	'  --ai-card-border: rgba(255,255,255,0.17);',
	'  --ai-ok: #56d364;',
	'  --ai-warn: #e3b341;',
	'  --ai-bad: #ff7b72;',
	'  --ai-accent: #79c0ff;',
	'  --ai-muted: rgba(200,205,212,0.85);',
	'}',
	'.ai-pon h2, .ai-pon h3, .ai-pon h4 {',
	'  color: inherit !important;',
	'  background: none !important;',
	'  border: 0 !important;',
	'  box-shadow: none !important;',
	'  text-shadow: none !important;',
	'  padding: 0 !important;',
	'  margin: 0 0 8px 0 !important;',
	'  min-height: 0 !important;',
	'}',
	'.ai-pon h3.ai-heading { font-size: 1.02em; font-weight: 600; }',
	'.ai-pon h4.ai-heading { font-size: 0.95em; font-weight: 600; }',
	'.ai-pon .ai-section { margin: 0 0 16px 0; }',
	'.ai-pon .ai-card {',
	'  background: var(--ai-card-bg);',
	'  border: 1px solid var(--ai-card-border);',
	'  border-radius: 6px;',
	'  padding: 10px 12px;',
	'  box-sizing: border-box;',
	'  min-width: 0;',
	'}',
	'.ai-pon .ai-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(165px, 1fr)); gap: 8px; }',
	'.ai-pon .ai-metric-label { font-size: 0.78em; opacity: 0.8; margin-bottom: 2px; }',
	'.ai-pon .ai-metric-value { font-size: 1.2em; font-weight: 600; font-variant-numeric: tabular-nums; overflow-wrap: anywhere; }',
	'.ai-pon .ai-metric-sub { font-size: 0.75em; opacity: 0.75; margin-top: 2px; font-variant-numeric: tabular-nums; }',
	'.ai-pon .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.82em; line-height: 1.5; white-space: nowrap; }',
	'.ai-pon .ai-ok { color: var(--ai-ok); }',
	'.ai-pon .ai-warn { color: var(--ai-warn); }',
	'.ai-pon .ai-bad { color: var(--ai-bad); }',
	'.ai-pon .ai-accent { color: var(--ai-accent); }',
	'.ai-pon .ai-muted { color: var(--ai-muted); }',
	'.ai-pon .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-pon .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; }',
	'.ai-pon .ai-msg { font-size: 0.85em; overflow-wrap: anywhere; }',
	'.ai-pon .ai-input { min-width: 0; max-width: 100%; }',
	'.ai-pon .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 160px; flex: 1 1 180px; }',
	'.ai-pon .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-pon .ai-form-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(170px, 1fr)); gap: 8px; align-items: end; }',
	'.ai-pon .ai-table-wrap { overflow-x: auto; }',
	'.ai-pon table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-pon table.ai-table th, .ai-pon table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-pon table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }',
	'.ai-pon ul.ai-events { list-style: none; margin: 0; padding: 0; font-size: 0.88em; }',
	'.ai-pon ul.ai-events li { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; padding: 3px 0; border-bottom: 1px solid var(--ai-card-border); }',
	'.ai-pon ul.ai-events li:last-child { border-bottom: 0; }',
	'.ai-pon .ai-event-time { font-variant-numeric: tabular-nums; opacity: 0.75; min-width: 72px; }',
	'.ai-pon .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-pon .ai-alert { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-bad); color: var(--ai-bad); margin-bottom: 12px; }',
	'.ai-pon .ai-btn-danger { color: var(--ai-bad) !important; }',
	'.ai-pon .ai-toolbar { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-bottom: 8px; font-size: 0.85em; }'
].join('\n');

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function fmtNum(v, digits) {
	if (!isNum(v))
		return null;
	if (digits === undefined)
		digits = 2;
	return String(Number(v.toFixed(digits)));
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

function metric(label, value, cls, sub) {
	var valueNode = E('div', {
		'class': 'ai-metric-value' + (value == null ? ' ai-unavailable' : '') + (cls ? ' ' + cls : '')
	}, value == null ? _('unavailable') : value);

	var children = [
		E('div', { 'class': 'ai-metric-label' }, label),
		valueNode
	];

	if (sub != null)
		children.push(E('div', { 'class': 'ai-metric-sub' }, sub));

	return E('div', { 'class': 'ai-card' }, children);
}

function badge(text, cls) {
	return E('span', { 'class': 'ai-badge ' + (cls || '') }, text);
}

function rpcFail(err) {
	return {
		'__rpcError': (err && err.message) ? err.message : ''
	};
}

function callSafe(fn) {
	return Promise.resolve().then(function() {
		return fn();
	}).then(null, rpcFail);
}

function lineStateBadge(v) {
	if (v === 2)
		return badge(_('Online (O5)'), 'ai-ok');
	if (v === 1)
		return badge(_('Registering'), 'ai-warn');
	if (v === 0)
		return badge(_('Down'), 'ai-bad');
	return badge(_('unavailable'), 'ai-muted');
}

function fmtPloamState(mode, raw) {
	if (raw == null)
		return null;
	var n = parseInt(String(raw), 10);
	if (!isNum(n))
		return String(raw);
	if (mode === 4 || mode === 5 || mode === 6) {
		if (n === 0) return _('Offline') + ' (0)';
		if (n === 3) return _('Discovery / Registering') + ' (3)';
		if (n === 5) return _('Registered / Operational') + ' (5)';
		return String(n);
	}
	var names = [
		_('Off'),
		_('O1 Initial'),
		_('O2 Standby'),
		_('O3 Serial Number'),
		_('O4 Ranging'),
		_('O5 Operation'),
		_('O6 POPUP'),
		_('O7 Emergency Stop')
	];
	return (n >= 0 && n < names.length) ? (names[n] + ' (' + n + ')') : String(n);
}

function boxErrorText(box) {
	if (box && box.__rpcError)
		return _('RPC request failed') + (box.__rpcError ? ': ' + box.__rpcError : '');
	if (box && box.error)
		return box.error;
	return _('no data');
}

function powerDbm(dbm, uw) {
	if (isNum(dbm))
		return dbm;
	if (isNum(uw) && uw > 0)
		return 10 * Math.log10(uw / 1000);
	return null;
}

return view.extend({
	render: function() {
		var lastLineState = null;
		var events = [];
		var txDisableKnown = null;

		var alerts = E('div', {});
		var lineCards = E('div', { 'class': 'ai-grid' });
		var recoveryCards = E('div', { 'class': 'ai-grid' });
		var opticalCards = E('div', { 'class': 'ai-grid' });
		var omciCards = E('div', { 'class': 'ai-grid' });
		var ppeCards = E('div', { 'class': 'ai-grid' });
		var tcontsBox = E('div', {});
		var eventsBox = E('div', {});
		var updatedLabel = E('span', { 'class': 'ai-muted' });
		var supportedHint = E('div', { 'class': 'ai-hint' });

		var modeSelect = E('select', { 'class': 'ai-input cbi-input-select' });
		for (var m = 0; m < MODE_LABELS.length; m++)
			modeSelect.appendChild(E('option', { 'value': String(m) }, MODE_LABELS[m]));
		var supportedModes = null;

		function updateModeOptions(supported, currentMode) {
			var list = [];
			var i;

			if (Array.isArray(supported) && supported.length > 0) {
				supportedModes = supported.slice();
				for (i = 0; i < supported.length; i++) {
					var id = supported[i];
					if (id >= 0 && id < MODE_LABELS.length && list.indexOf(id) === -1)
						list.push(id);
				}
			}
			else {
				supportedModes = null;
				for (i = 0; i < MODE_LABELS.length; i++)
					list.push(i);
			}

			modeSelect.textContent = '';
			for (i = 0; i < MODE_LABELS.length; i++) {
				var ok = (list.indexOf(i) !== -1);
				var attrs = { 'value': String(i) };
				if (!ok)
					attrs.disabled = 'disabled';
				modeSelect.appendChild(E('option', attrs,
					ok ? MODE_LABELS[i] : (MODE_LABELS[i] + ' (' + _('unsupported') + ')')));
			}

			if (supportedModes !== null) {
				var names = [];
				for (i = 0; i < list.length; i++)
					names.push(MODE_LABELS[list[i]]);
				supportedHint.textContent = _('Supported by optical frontend') + ': ' + names.join(', ');
			}
			else {
				supportedHint.textContent = '';
			}

			if (currentMode != null)
				modeSelect.value = String(currentMode);
		}

		var modeMsg = E('span', { 'class': 'ai-msg' });
		var modeBtn = E('button', {
			'type': 'button',
			'class': 'btn cbi-button cbi-button-apply'
		}, _('Apply mode'));

		var opticalMsg = E('span', { 'class': 'ai-msg' });
		var txBtn = E('button', {
			'type': 'button',
			'class': 'btn cbi-button cbi-button-action',
			'disabled': 'disabled'
		}, _('Disable TX'));

		var authCurrent = E('div', { 'class': 'ai-hint' });
		var authMsg = E('span', { 'class': 'ai-msg' });

		var inLoid = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '64', 'autocomplete': 'off' });
		var inPassword = E('input', { 'type': 'password', 'class': 'ai-input cbi-input-text', 'maxlength': '64', 'autocomplete': 'new-password' });
		var inSn = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '16', 'placeholder': '0011223344556677', 'autocomplete': 'off' });
		var inRegId = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '4294967295', 'step': '1' });
		var inVendor = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '64', 'autocomplete': 'off' });
		var authBtn = E('button', {
			'type': 'button',
			'class': 'btn cbi-button cbi-button-save'
		}, _('Save authentication'));

		var oamdMsg = E('span', { 'class': 'ai-msg' });
		var inOamdOui = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '111111' }, '11:11:11 (' + _('CTC default') + ')'),
			E('option', { 'value': 'bc614e' }, 'bc:61:4e (Huawei)')
		]);
		var inOamdLoidPad = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': 'right' }, _('Right (CTC default)')),
			E('option', { 'value': 'left' }, _('Left'))
		]);
		var inOamdEquipId = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'maxlength': '20', 'placeholder': 'AIROHA-OPEN-ONU', 'autocomplete': 'off' });
		var oamdBtn = E('button', {
			'type': 'button',
			'class': 'btn cbi-button cbi-button-save'
		}, _('Save OAM settings'));

		var clearEventsBtn = E('button', {
			'type': 'button',
			'class': 'btn cbi-button cbi-button-reset'
		}, _('Clear event log'));

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function addEvent(text, cls) {
			events.unshift({ time: new Date(), text: text, cls: cls || 'ai-muted' });
			if (events.length > 30)
				events.length = 30;
			renderEvents();
		}

		function renderEvents() {
			if (events.length === 0) {
				fill(eventsBox, [E('div', { 'class': 'ai-hint' }, _('No line state transitions observed during this session.'))]);
				return;
			}

			var list = E('ul', { 'class': 'ai-events' });
			for (var i = 0; i < events.length; i++) {
				list.appendChild(E('li', {}, [
					E('span', { 'class': 'ai-event-time' }, events[i].time.toLocaleTimeString()),
					badge(events[i].text, events[i].cls)
				]));
			}
			fill(eventsBox, [list]);
		}

		function lineStateLabel(v) {
			if (v === 2) return _('Online (O5)');
			if (v === 1) return _('Registering');
			if (v === 0) return _('Down');
			return _('unavailable');
		}

		function renderLineState(box) {
			if (!box || !box.ok) {
				fill(lineCards, [metric(_('Line state'), null), metric(_('Mode'), null), metric(_('PLOAM / Link state'), null), metric(_('Network device'), null)]);
				return;
			}

			var d = box.data;

			function badgeMetric(label, node) {
				return E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-metric-label' }, label),
					E('div', { 'class': 'ai-metric-value' }, [node])
				]);
			}

			fill(lineCards, [
				badgeMetric(_('Line state'), lineStateBadge(d.line_state)),
				metric(_('Mode'), d.mode != null ? (MODE_LABELS[d.mode] + ' (' + d.mode + ')') : null),
				metric(_('PLOAM / Link state'), fmtPloamState(d.mode, d.ploam_state)),
				metric(_('Network device'), d.netdev != null ? String(d.netdev) : null)
			]);
		}

		function renderRecovery(box) {
			if (!box || !box.ok) {
				fill(recoveryCards, [
					metric(_('EPON reopens'), null),
					metric(_('EPON strikes'), null),
					metric(_('Frontend resets'), null),
					metric(_('XG MBI overruns'), null),
					metric(_('XG MBI resets'), null),
					metric(_('TX timeouts'), null)
				]);
				return;
			}
			var r = box.data;
			fill(recoveryCards, [
				metric(_('EPON reopens'), fmtInt(r.epon_reopens), null, r.epon_recovery === 1 ? _('enabled') : _('disabled')),
				metric(_('EPON strikes'), fmtInt(r.epon_strikes)),
				metric(_('Frontend resets'), fmtInt(r.epon_fe_resets)),
				metric(_('XG MBI overruns'), fmtInt(r.xg_mbi_overruns), null, r.xg_mbi_recovery === 1 ? _('enabled') : _('disabled')),
				metric(_('XG MBI resets'), fmtInt(r.xg_mbi_resets)),
				metric(_('TX timeouts'), fmtInt(r.tx_timeouts))
			]);
		}

		function renderOmci(box) {
			if (!box || !box.ok) {
				fill(omciCards, [
					metric(_('OMCI daemon'), null),
					metric(_('Vendor profile'), null),
					metric(_('Vendor ID'), null),
					metric(_('Equipment ID'), null)
				]);
				return;
			}
			var o = box.data;
			var id = o.identity || {};
			var enNode = (typeof o.enabled === 'boolean')
				? badge(o.enabled ? _('enabled') : _('disabled'), o.enabled ? 'ai-ok' : 'ai-muted')
				: E('span', { 'class': 'ai-unavailable' }, _('unavailable'));
			fill(omciCards, [
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-metric-label' }, _('OMCI daemon')),
					E('div', { 'class': 'ai-metric-value' }, [enNode])
				]),
				metric(_('Vendor profile'), o.vendor_profile != null ? String(o.vendor_profile) : null),
				metric(_('Vendor ID'), id.vendor_id != null ? String(id.vendor_id) : (id.vendor_name != null ? String(id.vendor_name) : null)),
				metric(_('Equipment ID'), id.equipment_id != null ? String(id.equipment_id) : null),
				metric(_('Serial (override)'), id.serial_hex != null ? String(id.serial_hex) : null),
				metric(_('Key rotate interval'), isNum(o.key_rotate_seconds) ? fmtInt(o.key_rotate_seconds) + ' s' : null)
			]);
		}

		function renderOptical(box) {
			if (!box || !box.ok) {
				fill(opticalCards, [
					metric(_('TX power'), null),
					metric(_('RX power'), null),
					metric(_('Temperature'), null),
					metric(_('Voltage'), null),
					metric(_('Bias current'), null),
					metric(_('TX disable'), null)
				]);
				txDisableKnown = null;
				txBtn.disabled = true;
				return;
			}

			var b = box.data;
			var tx = powerDbm(b.tx_dbm, b.tx_uw);
			var rx = powerDbm(b.rx_dbm, b.rx_uw);

			function powerSub(uw) {
				return isNum(uw) ? fmtNum(uw, 1) + ' µW' : null;
			}

			txDisableKnown = (typeof b.tx_disable === 'boolean') ? b.tx_disable : null;
			txBtn.disabled = (txDisableKnown === null);
			txBtn.textContent = (txDisableKnown === true) ? _('Enable TX') : _('Disable TX');

			var txDisableNode = (txDisableKnown === null)
				? E('span', { 'class': 'ai-unavailable' }, _('unavailable'))
				: badge(txDisableKnown ? _('TX disabled') : _('TX enabled'), txDisableKnown ? 'ai-bad' : 'ai-ok');

			fill(opticalCards, [
				metric(_('TX power'), tx != null ? fmtNum(tx, 2) + ' dBm' : null, null, powerSub(b.tx_uw)),
				metric(_('RX power'), rx != null ? fmtNum(rx, 2) + ' dBm' : null, null, powerSub(b.rx_uw)),
				metric(_('Temperature'), isNum(b.temperature_c) ? fmtNum(b.temperature_c, 1) + ' °C' : null),
				metric(_('Voltage'), isNum(b.voltage_v) ? fmtNum(b.voltage_v, 3) + ' V' : null),
				metric(_('Bias current'), isNum(b.bias_ma) ? fmtNum(b.bias_ma, 2) + ' mA' : null),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-metric-label' }, _('TX disable')),
					E('div', { 'class': 'ai-metric-value' }, [txDisableNode])
				])
			]);
		}

		function renderOpticalState(box, isError) {
			if (!box || !box.ok) {
				fill(lineCards, [metric(_('Line state'), null), metric(_('Mode'), null), metric(_('PLOAM / Link state'), null), metric(_('Network device'), null)]);
				if (lastLineState !== null) {
					lastLineState = null;
					addEvent(_('Line state became unavailable'), 'ai-warn');
				}
				return;
			}

			renderLineState(box);

			var d = box.data;
			var ls = d.line_state;

			if (ls === 0 || ls === 1 || ls === 2) {
				if (lastLineState === null) {
					addEvent(_('Initial state') + ': ' + lineStateLabel(ls), 'ai-muted');
				}
				else if (lastLineState !== ls) {
					addEvent(lineStateLabel(lastLineState) + ' → ' + lineStateLabel(ls),
						ls === 2 ? 'ai-ok' : (ls === 1 ? 'ai-warn' : 'ai-bad'));
				}
				lastLineState = ls;
			}
			else if (lastLineState !== null) {
				lastLineState = null;
				addEvent(_('Line state became unavailable'), 'ai-warn');
			}
		}

		function renderPpe(box) {
			if (!box || !box.ok) {
				fill(ppeCards, [metric(_('PPE entries'), null), metric(_('SRAM entries'), null), metric(_('DRAM entries'), null), metric(_('Unbind age'), null)]);
				return;
			}

			var d = box.data;
			var ppe1 = (typeof d.ppe1_present === 'boolean') ? d.ppe1_present : null;
			var ppe2 = (typeof d.ppe2_present === 'boolean') ? d.ppe2_present : null;

			function presentCard(label, value) {
				return E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-metric-label' }, label),
					E('div', { 'class': 'ai-metric-value' }, [
						value === null ? E('span', { 'class': 'ai-unavailable' }, _('unavailable'))
							: badge(value ? _('present') : _('absent'), value ? 'ai-ok' : 'ai-muted')
					])
				]);
			}

			fill(ppeCards, [
				metric(_('PPE entries'), fmtInt(d.entries), null, isNum(d.total_entries) ? _('of') + ' ' + fmtInt(d.total_entries) : null),
				metric(_('SRAM entries'), fmtInt(d.sram_entries), null, isNum(d.sram_usage) ? fmtNum(d.sram_usage, 2) + ' ' + _('used') : null),
				metric(_('DRAM entries'), fmtInt(d.dram_entries), null, isNum(d.dram_usage) ? fmtNum(d.dram_usage, 2) + ' ' + _('used') : null),
				metric(_('Unbind age'), isNum(d.unbind_age) ? fmtInt(d.unbind_age) + ' s' : null),
				presentCard(_('PPE1'), ppe1),
				presentCard(_('PPE2'), ppe2)
			]);
		}

		function renderTconts(box) {
			if (!box || !box.ok) {
				fill(tcontsBox, [E('div', { 'class': 'ai-unavailable' }, _('T-CONT table is unavailable') + ': ' + boxErrorText(box))]);
				return;
			}

			var rows = box.data;

			if (!rows || rows.length === 0) {
				fill(tcontsBox, [E('div', { 'class': 'ai-hint' }, _('No T-CONTs reported by the SoC control CLI.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('T-CONT')),
				E('th', {}, _('GEM / LLID')),
				E('th', {}, _('Outer VID')),
				E('th', {}, _('Valid')),
				E('th', {}, _('TX packets')),
				E('th', {}, _('TX bytes')),
				E('th', {}, _('RX packets')),
				E('th', {}, _('RX bytes'))
			]));

			var tbody = E('tbody', {});

			for (var i = 0; i < rows.length; i++) {
				var r = rows[i];
				var validNode = (typeof r.valid === 'boolean')
					? badge(r.valid ? _('valid') : _('invalid'), r.valid ? 'ai-ok' : 'ai-bad')
					: E('span', { 'class': 'ai-unavailable' }, _('unavailable'));

				function cell(v, text) {
					if (text == null)
						return E('td', {}, E('span', { 'class': 'ai-unavailable' }, _('unavailable')));
					return E('td', {}, text);
				}

				tbody.appendChild(E('tr', {}, [
					cell(r.tcont, fmtInt(r.tcont)),
					cell(r.gem, fmtInt(r.gem)),
					cell(r.vid, fmtInt(r.vid)),
					E('td', {}, validNode),
					cell(r.tx_packets, fmtInt(r.tx_packets)),
					cell(r.tx_bytes, fmtBytes(r.tx_bytes)),
					cell(r.rx_packets, fmtInt(r.rx_packets)),
					cell(r.rx_bytes, fmtBytes(r.rx_bytes))
				]));
			}

			fill(tcontsBox, [
				E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))
			]);
		}

		function applyOverview(res) {
			if (!res) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('The Airoha control backend did not answer.'))]);
				renderLineState(null);
				renderRecovery(null);
				renderOmci(null);
				renderPpe(null);
				renderTconts(null);
				return;
			}

			if (res.__rpcError) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('RPC request failed') + (res.__rpcError ? ': ' + res.__rpcError : ''))]);
				return;
			}

			if (!res.cli) {
				fill(alerts, [E('div', { 'class': 'ai-alert' },
					_('The SoC control CLI (airoha-soc-ctl) is not installed. Line, optical, PPE and T-CONT telemetry is unavailable.'))]);
			}
			else if (res.has_xpon === false) {
				fill(alerts, [E('div', { 'class': 'ai-card ai-hint' },
					_('No xPON interface (pon0) is active on this board profile (for example Ethernet-WAN gateways such as W1700K).'))]);
			}
			else {
				fill(alerts, []);
			}

			renderLineState(res.state);
			renderRecovery(res.recovery);
			renderOmci(res.omci);
			renderPpe(res.ppe);
			renderTconts(res.tconts);

			if (res.oamd && res.oamd.ok && res.oamd.data) {
				var oc = res.oamd.data;
				var normOui = String(oc.oui || '111111').toLowerCase().replace(/[:-]/g, '');
				if (normOui === '111111' || normOui === 'bc614e')
					inOamdOui.value = normOui;
				else {
					var found = false;
					for (var oi = 0; oi < inOamdOui.options.length; oi++) {
						if (inOamdOui.options[oi].value === normOui)
							found = true;
					}
					if (!found)
						inOamdOui.appendChild(E('option', { 'value': normOui }, normOui));
					inOamdOui.value = normOui;
				}
				inOamdLoidPad.value = (oc.loid_pad === 'left') ? 'left' : 'right';
				inOamdEquipId.value = oc.equipment_id || '';
			}

			if (res.state && res.state.ok)
				updateModeOptions(res.state.data.supported_modes, res.state.data.mode);

			var a = (res.auth && res.auth.ok) ? res.auth.data : null;
			if (a) {
				inLoid.value = a.loid != null ? a.loid : '';
				inSn.value = a.sn != null ? a.sn : '';
				inRegId.value = a.reg_id != null ? String(a.reg_id) : '';
				inVendor.value = a.vendor != null ? a.vendor : '';
				authCurrent.textContent = [
					_('Configured LOID') + ': ' + (a.loid != null ? a.loid : _('unavailable')),
					_('Serial number') + ': ' + (a.sn != null ? a.sn : _('unavailable')),
					_('Registration ID') + ': ' + (a.reg_id != null ? String(a.reg_id) : _('unavailable')),
					_('Vendor') + ': ' + (a.vendor != null ? a.vendor : _('unavailable')),
					_('Password') + ': ' + (a.password_set === true ? _('set') : (a.password_set === false ? _('not set') : _('unavailable')))
				].join(' · ');
			}
			else {
				authCurrent.textContent = _('Authentication details are unavailable') + ': ' + boxErrorText(res.auth);
			}
		}

		function refreshOverview() {
			return callSafe(callOverview).then(function(res) {
				applyOverview(res);
			});
		}

		function updateOptical() {
			return callSafe(callOptical).then(function(res) {
				if (!res || res.__rpcError) {
					renderOptical(null);
					renderOpticalState(null, true);
					setMsg(opticalMsg, _('Optical telemetry is unavailable') + ': ' + boxErrorText(res), 'ai-bad');
				}
				else if (!res.cli) {
					renderOptical(null);
					renderOpticalState(null, true);
					setMsg(opticalMsg, _('The SoC control CLI (airoha-soc-ctl) is not installed.'), 'ai-bad');
				}
				else {
					var stateOk = res.state && res.state.ok;
					var bosaOk = res.bosa && res.bosa.ok;

					if (stateOk)
						renderOpticalState(res.state);
					else
						renderOpticalState(null);

					if (bosaOk) {
						renderOptical(res.bosa);
						setMsg(opticalMsg, _('Optical telemetry updated'), 'ai-muted');
					}
					else {
						renderOptical(null);
						setMsg(opticalMsg, _('Optical DDMI readout is unavailable') + ': ' + boxErrorText(res.bosa), 'ai-bad');
					}
				}

				updatedLabel.textContent = _('Updated at') + ' ' + new Date().toLocaleTimeString();
			});
		}

		modeBtn.addEventListener('click', function() {
			var mode = parseInt(modeSelect.value, 10);
			if (!(mode >= 0 && mode <= 6))
				return;
			if (supportedModes !== null && mode !== 0 && supportedModes.indexOf(mode) === -1) {
				setMsg(modeMsg, _('Mode change failed') + ': ' + _('line mode not supported by optical frontend'), 'ai-bad');
				return;
			}
			setMsg(modeMsg, _('Applying…'), 'ai-muted');
			modeBtn.disabled = true;
			callSafe(function() { return callSetMode(mode); }).then(function(res) {
				modeBtn.disabled = false;
				if (res && res.ok) {
					setMsg(modeMsg, _('Line mode applied'), 'ai-ok');
					refreshOverview();
				}
				else {
					setMsg(modeMsg, _('Mode change failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		txBtn.addEventListener('click', function() {
			if (txDisableKnown === null)
				return;

			var target = txDisableKnown ? 0 : 1;
			var question = target ? _('Disable the optical transmitter now?') : _('Enable the optical transmitter now?');

			if (!confirm(question))
				return;

			txBtn.disabled = true;
			setMsg(opticalMsg, _('Applying…'), 'ai-muted');
			callSafe(function() { return callSetTxDisable(target); }).then(function(res) {
				txBtn.disabled = false;
				if (res && res.ok) {
					setMsg(opticalMsg, target ? _('Transmitter disabled') : _('Transmitter enabled'), 'ai-ok');
					updateOptical();
					refreshOverview();
				}
				else {
					setMsg(opticalMsg, _('Transmitter control failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		authBtn.addEventListener('click', function() {
			var loid = inLoid.value.trim();
			var password = inPassword.value;
			var sn = inSn.value.trim();
			var regText = inRegId.value.trim();
			var vendor = inVendor.value.trim();
			var regId = parseInt(regText, 10);

			if (loid.length < 1 || loid.length > 64) {
				setMsg(authMsg, _('LOID must be 1 to 64 characters.'), 'ai-bad');
				return;
			}
			if (!/^[0-9a-fA-F]{16}$/.test(sn)) {
				setMsg(authMsg, _('Serial number must be exactly 16 hexadecimal digits.'), 'ai-bad');
				return;
			}
			if (!/^[0-9]+$/.test(regText) || regId < 0 || regId > 4294967295) {
				setMsg(authMsg, _('Registration ID must be an integer between 0 and 4294967295.'), 'ai-bad');
				return;
			}
			if (vendor.length < 1 || vendor.length > 64) {
				setMsg(authMsg, _('Vendor must be 1 to 64 characters.'), 'ai-bad');
				return;
			}

			setMsg(authMsg, _('Saving authentication…'), 'ai-muted');
			authBtn.disabled = true;
			callSafe(function() { return callSetAuth(loid, password, sn, regId, vendor); }).then(function(res) {
				authBtn.disabled = false;
				if (res && res.ok) {
					inPassword.value = '';
					setMsg(authMsg, _('Authentication saved'), 'ai-ok');
					refreshOverview();
				}
				else {
					setMsg(authMsg, _('Saving authentication failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		oamdBtn.addEventListener('click', function() {
			var oui = inOamdOui.value;
			var loidPad = inOamdLoidPad.value;
			var equipId = inOamdEquipId.value.trim();

			if (equipId.length > 20) {
				setMsg(oamdMsg, _('Equipment ID must be at most 20 characters.'), 'ai-bad');
				return;
			}
			setMsg(oamdMsg, _('Saving OAM settings…'), 'ai-muted');
			oamdBtn.disabled = true;
			callSafe(function() { return callSetOamd(oui, loidPad, equipId); }).then(function(res) {
				oamdBtn.disabled = false;
				if (res && res.ok) {
					setMsg(oamdMsg, _('OAM settings saved'), 'ai-ok');
					refreshOverview();
				}
				else {
					setMsg(oamdMsg, _('Saving OAM settings failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		clearEventsBtn.addEventListener('click', function() {
			events = [];
			renderEvents();
		});

		function field(label, input) {
			return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]);
		}

		var content = E('div', { 'class': 'ai-pon' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section' }, [
				E('div', { 'class': 'ai-toolbar' }, [updatedLabel]),
				E('h3', { 'class': 'ai-heading' }, _('xPON line')),
				lineCards
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h4', { 'class': 'ai-heading' }, _('Line protocol mode')),
				E('div', { 'class': 'ai-row' }, [
					field(_('Protocol'), modeSelect),
					E('div', { 'class': 'ai-field' }, [
						E('label', {}, ' '),
						modeBtn
					]),
					modeMsg
				]),
				supportedHint
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Carrier recovery counters')),
				recoveryCards
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Optical module (A2h DDMI)')),
				opticalCards,
				E('div', { 'class': 'ai-row', 'style': 'margin-top: 8px' }, [txBtn, opticalMsg]),
				E('div', { 'class': 'ai-hint' }, _('Optical power, temperature, voltage, bias current and transmitter state are polled every 5 seconds.'))
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h4', { 'class': 'ai-heading' }, _('PON authentication')),
				authCurrent,
				E('div', { 'class': 'ai-form-grid', 'style': 'margin-top: 8px' }, [
					field(_('LOID'), inLoid),
					field(_('Password'), inPassword),
					field(_('Serial number (16 hex digits)'), inSn),
					field(_('Registration ID'), inRegId),
					field(_('Vendor'), inVendor),
					E('div', { 'class': 'ai-field' }, [
						E('label', {}, ' '),
						authBtn
					])
				]),
				E('div', { 'class': 'ai-row', 'style': 'margin-top: 8px' }, [authMsg]),
				E('div', { 'class': 'ai-hint' }, _('Leave the password field empty to keep the currently configured password. The configured password is never read back into the browser.'))
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h4', { 'class': 'ai-heading' }, _('EPON OAM interoperability (airoha-oamd)')),
				E('div', { 'class': 'ai-form-grid' }, [
					field(_('Organization OUI'), inOamdOui),
					field(_('LOID padding'), inOamdLoidPad),
					field(_('Equipment ID'), inOamdEquipId),
					E('div', { 'class': 'ai-field' }, [
						E('label', {}, ' '),
						oamdBtn
					])
				]),
				E('div', { 'class': 'ai-row', 'style': 'margin-top: 8px' }, [oamdMsg])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('OMCI identity & profile')),
				omciCards
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('PPE offload overview')),
				ppeCards
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('T-CONTs')),
				tcontsBox
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('div', { 'class': 'ai-row', 'style': 'justify-content: space-between' }, [
					E('h4', { 'class': 'ai-heading', 'style': 'margin: 0' }, _('Line events')),
					clearEventsBtn
				]),
				E('div', { 'style': 'margin-top: 6px' }, eventsBox),
				E('div', { 'class': 'ai-hint' }, _('This log records line state transitions observed by this page while it stays open.'))
			])
		]);

		renderEvents();
		renderLineState(null);
		renderRecovery(null);
		renderOmci(null);
		renderOptical(null);
		renderPpe(null);
		renderTconts(null);

		refreshOverview();
		updateOptical();
		poll.add(updateOptical, 5);

		return content;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
