// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha AN7581/AN7583 — System -> CPU Frequency & Thermal Control panel.
// Manages scaling_available_governors, min/max ceiling lock, or fixed userspace
// frequency, persisted across reboot via /etc/config/airoha_cpufreq.

'use strict';
'require view';
'require poll';
'require rpc';

var callCpufreq = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'cpufreq',
	params: []
});

var callSetCpufreq = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setCpufreq',
	params: ['enabled', 'governor', 'min_freq', 'max_freq', 'fixed_freq', 'rate_limit_us']
});

var CSS = [
	'.ai-cpu { --ai-card-bg: rgba(127,127,127,0.08); --ai-card-border: rgba(127,127,127,0.28); --ai-ok: #1a7f37; --ai-warn: #9a6700; --ai-bad: #cf222e; --ai-accent: #0969da; --ai-muted: rgba(110,118,129,0.95); color: inherit; line-height: 1.45; max-width: 1100px; }',
	'@media (prefers-color-scheme: dark) { .ai-cpu { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); } }',
	'html.dark .ai-cpu, body.dark .ai-cpu, [data-theme="dark"] .ai-cpu, [data-bs-theme="dark"] .ai-cpu { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); }',
	'.ai-cpu h3.ai-heading { font-size: 1.02em; font-weight: 600; margin: 0 0 8px 0; color: inherit; background: none; border: 0; padding: 0; }',
	'.ai-cpu .ai-section { margin: 0 0 16px 0; }',
	'.ai-cpu .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; box-sizing: border-box; }',
	'.ai-cpu .ai-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(175px, 1fr)); gap: 8px; }',
	'.ai-cpu .ai-form-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(195px, 1fr)); gap: 8px 12px; align-items: end; }',
	'.ai-cpu .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 0; }',
	'.ai-cpu .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-cpu .ai-input { width: 100%; min-width: 0; box-sizing: border-box; }',
	'.ai-cpu .ai-metric-label { font-size: 0.78em; opacity: 0.8; margin-bottom: 2px; }',
	'.ai-cpu .ai-metric-value { font-size: 1.2em; font-weight: 600; font-variant-numeric: tabular-nums; }',
	'.ai-cpu .ai-opp-strip { display: flex; flex-wrap: wrap; gap: 6px; margin-top: 8px; }',
	'.ai-cpu .ai-opp-pill { padding: 3px 9px; border-radius: 999px; border: 1px solid var(--ai-card-border); font-size: 0.8em; font-variant-numeric: tabular-nums; }',
	'.ai-cpu .ai-opp-pill.is-active { border-color: var(--ai-accent); color: var(--ai-accent); font-weight: 600; }',
	'.ai-cpu .ai-ok { color: var(--ai-ok); } .ai-cpu .ai-warn { color: var(--ai-warn); } .ai-cpu .ai-bad { color: var(--ai-bad); } .ai-cpu .ai-muted { color: var(--ai-muted); } .ai-cpu .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-cpu .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 8px; }',
	'.ai-cpu .ai-msg { font-size: 0.85em; } .ai-cpu .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }'
].join('\n');

function isNum(v) { return typeof v === 'number' && isFinite(v); }
function fmtMhz(khz) { return isNum(khz) ? (khz / 1000).toFixed(0) + ' MHz' : null; }
function fill(node, children) { node.textContent = ''; for (var i = 0; i < children.length; i++) node.appendChild(children[i]); }
function field(label, input) { return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]); }
function metric(label, val, cls) {
	return E('div', { 'class': 'ai-card' }, [
		E('div', { 'class': 'ai-metric-label' }, label),
		E('div', { 'class': 'ai-metric-value' + (val == null ? ' ai-unavailable' : '') + (cls ? ' ' + cls : '') }, val == null ? _('unavailable') : val)
	]);
}
function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { '__rpcError': (err && err.message) ? err.message : '' };
	});
}

function populateFreqSelect(sel, freqs, emptyLabel, curVal) {
	sel.textContent = '';
	sel.appendChild(E('option', { 'value': '' }, emptyLabel));
	for (var i = 0; i < freqs.length; i++) {
		var f = String(freqs[i]);
		sel.appendChild(E('option', { 'value': f }, (freqs[i] / 1000) + ' MHz (' + f + ' kHz)'));
	}
	sel.value = curVal || '';
}

return view.extend({
	render: function() {
		var formLoaded = false;

		var kpiGrid = E('div', { 'class': 'ai-grid' });
		var oppStrip = E('div', { 'class': 'ai-opp-strip' });
		var thermalGrid = E('div', { 'class': 'ai-grid' });
		var formMsg = E('span', { 'class': 'ai-msg' });

		var inEnabled = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '0' }, _('Disabled (keep kernel default)')),
			E('option', { 'value': '1' }, _('Enabled (persist across reboot)'))
		]);
		var inGov = E('select', { 'class': 'ai-input cbi-input-select' });
		var inMin = E('select', { 'class': 'ai-input cbi-input-select' });
		var inMax = E('select', { 'class': 'ai-input cbi-input-select' });
		var inFixed = E('select', { 'class': 'ai-input cbi-input-select' });
		var inRate = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '1000', 'step': '1000', 'value': '100000' });
		var saveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Save & apply CPU policy'));

		function setMsg(text, cls) {
			formMsg.textContent = text || '';
			formMsg.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function applyState(res) {
			if (!res || res.__rpcError)
				return;
			var policies = Array.isArray(res.policies) ? res.policies : [];
			var p0 = policies[0] || {};
			var cfg = res.config || {};
			var freqs = Array.isArray(p0.available_frequencies) ? p0.available_frequencies : [];
			var govs = Array.isArray(p0.available_governors) ? p0.available_governors : [];

			fill(kpiGrid, [
				metric(_('Current frequency'), fmtMhz(p0.cur_khz)),
				metric(_('Active governor'), p0.governor || null),
				metric(_('Min limit'), fmtMhz(p0.min_khz)),
				metric(_('Max limit'), fmtMhz(p0.max_khz)),
				metric(_('Hardware ceiling'), fmtMhz(p0.hw_max_khz))
			]);

			fill(oppStrip, freqs.map(function(khz) {
				return E('span', { 'class': 'ai-opp-pill' + (khz === p0.cur_khz ? ' is-active' : '') }, (khz / 1000) + ' MHz');
			}));

			var ths = Array.isArray(res.thermals) ? res.thermals : [];
			fill(thermalGrid, ths.length ? ths.map(function(t) {
				var cls = isNum(t.temp_c) ? (t.temp_c >= 85 ? 'ai-bad' : (t.temp_c >= 75 ? 'ai-warn' : 'ai-ok')) : null;
				return metric(t.type || t.zone, isNum(t.temp_c) ? t.temp_c.toFixed(1) + ' °C' : null, cls);
			}) : [metric(_('Thermal sensors'), null)]);

			if (!formLoaded) {
				inEnabled.value = cfg.enabled ? '1' : '0';
				inGov.textContent = '';
				var govList = govs.length ? govs : ['schedutil', 'ondemand', 'performance', 'powersave', 'userspace'];
				govList.forEach(function(g) {
					inGov.appendChild(E('option', { 'value': g }, g));
				});
				inGov.value = cfg.governor || p0.governor || govList[0];
				populateFreqSelect(inMin, freqs, _('Hardware minimum'), cfg.min_freq);
				populateFreqSelect(inMax, freqs, _('Hardware maximum'), cfg.max_freq);
				populateFreqSelect(inFixed, freqs, _('Not locked'), cfg.fixed_freq);
				inRate.value = cfg.rate_limit_us || '100000';
				formLoaded = true;
			}
		}

		function refresh() {
			return callSafe(callCpufreq).then(applyState);
		}

		saveBtn.addEventListener('click', function() {
			saveBtn.disabled = true;
			setMsg(_('Applying…'), 'ai-muted');
			callSafe(function() {
				return callSetCpufreq(
					parseInt(inEnabled.value, 10),
					inGov.value,
					inMin.value,
					inMax.value,
					inFixed.value,
					inRate.value.trim() || '100000'
				);
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(_('CPU frequency policy saved and applied'), 'ai-ok');
					formLoaded = false;
					refresh();
				}
				else {
					setMsg(_('Failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		var content = E('div', { 'class': 'ai-cpu' }, [
			E('style', {}, CSS),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Live CPU Frequency & OPPs')),
				kpiGrid,
				oppStrip
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Live SoC Thermal Sensors')),
				thermalGrid
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Frequency Governor & Thermal Ceiling Lock')),
				E('div', { 'class': 'ai-form-grid' }, [
					field(_('Boot persistence'), inEnabled),
					field(_('Governor'), inGov),
					field(_('Min frequency'), inMin),
					field(_('Max frequency ceiling'), inMax),
					field(_('Fixed speed (userspace)'), inFixed),
					field(_('schedutil rate limit (µs)'), inRate)
				]),
				E('div', { 'class': 'ai-row' }, [saveBtn, formMsg]),
				E('div', { 'class': 'ai-hint' }, _('For fanless 10G XG2010G builds, schedutil or a capped max frequency keeps idle/sustained SoC temperatures comfortably below 75 °C without sacrificing burst responsiveness.'))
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
