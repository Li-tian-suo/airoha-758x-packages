// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha FTTR cockpit: runtime HAS_FTTR_OLT (AN7583 native OLT MAC at
// 0x1fbe4000) capability, menu detection state and re-detection.

'use strict';
'require view';
'require poll';
'require rpc';

var callOverview = rpc.declare({
	object: 'luci.airoha-fttr',
	method: 'overview',
	params: []
});

var callRedetect = rpc.declare({
	object: 'luci.airoha-fttr',
	method: 'redetect',
	params: []
});

var CSS = [
	'.ai-fttr {',
	'  --ai-card-bg: rgba(127,127,127,0.08);',
	'  --ai-card-border: rgba(127,127,127,0.28);',
	'  --ai-ok: #1a7f37;',
	'  --ai-warn: #9a6700;',
	'  --ai-bad: #cf222e;',
	'  --ai-accent: #0969da;',
	'  --ai-muted: rgba(110,118,129,0.95);',
	'  color: inherit;',
	'  line-height: 1.45;',
	'  max-width: 1100px;',
	'}',
	'@media (prefers-color-scheme: dark) {',
	'  .ai-fttr {',
	'    --ai-card-bg: rgba(255,255,255,0.06);',
	'    --ai-card-border: rgba(255,255,255,0.17);',
	'    --ai-ok: #56d364;',
	'    --ai-warn: #e3b341;',
	'    --ai-bad: #ff7b72;',
	'    --ai-accent: #79c0ff;',
	'    --ai-muted: rgba(200,205,212,0.85);',
	'  }',
	'}',
	'html.dark .ai-fttr, body.dark .ai-fttr, [data-theme="dark"] .ai-fttr, [data-bs-theme="dark"] .ai-fttr {',
	'  --ai-card-bg: rgba(255,255,255,0.06);',
	'  --ai-card-border: rgba(255,255,255,0.17);',
	'  --ai-ok: #56d364;',
	'  --ai-warn: #e3b341;',
	'  --ai-bad: #ff7b72;',
	'  --ai-accent: #79c0ff;',
	'  --ai-muted: rgba(200,205,212,0.85);',
	'}',
	'.ai-fttr h2, .ai-fttr h3, .ai-fttr h4 {',
	'  color: inherit !important;',
	'  background: none !important;',
	'  border: 0 !important;',
	'  box-shadow: none !important;',
	'  text-shadow: none !important;',
	'  padding: 0 !important;',
	'  margin: 0 0 8px 0 !important;',
	'  min-height: 0 !important;',
	'}',
	'.ai-fttr h3.ai-heading { font-size: 1.02em; font-weight: 600; }',
	'.ai-fttr h4.ai-heading { font-size: 0.95em; font-weight: 600; }',
	'.ai-fttr .ai-section { margin: 0 0 16px 0; }',
	'.ai-fttr .ai-card {',
	'  background: var(--ai-card-bg);',
	'  border: 1px solid var(--ai-card-border);',
	'  border-radius: 6px;',
	'  padding: 10px 12px;',
	'  box-sizing: border-box;',
	'  min-width: 0;',
	'}',
	'.ai-fttr .ai-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(170px, 1fr)); gap: 8px; }',
	'.ai-fttr .ai-metric-label { font-size: 0.78em; opacity: 0.8; margin-bottom: 2px; }',
	'.ai-fttr .ai-metric-value { font-size: 1.1em; font-weight: 600; font-variant-numeric: tabular-nums; overflow-wrap: anywhere; }',
	'.ai-fttr .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.82em; line-height: 1.5; white-space: nowrap; }',
	'.ai-fttr .ai-ok { color: var(--ai-ok); }',
	'.ai-fttr .ai-warn { color: var(--ai-warn); }',
	'.ai-fttr .ai-bad { color: var(--ai-bad); }',
	'.ai-fttr .ai-accent { color: var(--ai-accent); }',
	'.ai-fttr .ai-muted { color: var(--ai-muted); }',
	'.ai-fttr .ai-unavailable { color: var(--ai-muted); font-style: italic; font-weight: 400; }',
	'.ai-fttr .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 8px; }',
	'.ai-fttr .ai-msg { font-size: 0.85em; overflow-wrap: anywhere; }',
	'.ai-fttr .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-fttr .ai-alert { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-bad); color: var(--ai-bad); margin-bottom: 12px; }',
	'.ai-fttr .ai-warnbox { padding: 10px 12px; border-radius: 6px; border: 1px solid var(--ai-warn); color: var(--ai-warn); margin-bottom: 12px; }'
].join('\n');

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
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

function metricCard(label, valueNode) {
	return E('div', { 'class': 'ai-card' }, [
		E('div', { 'class': 'ai-metric-label' }, label),
		E('div', { 'class': 'ai-metric-value' }, [valueNode])
	]);
}

return view.extend({
	render: function() {
		var alerts = E('div', {});
		var capsGrid = E('div', { 'class': 'ai-grid' });
		var detectGrid = E('div', { 'class': 'ai-grid' });
		var redetectMsg = E('span', { 'class': 'ai-msg' });
		var redetectBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-action' }, _('Re-run detection'));

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function unavailableNode() {
			return E('span', { 'class': 'ai-unavailable' }, _('unavailable'));
		}

		function presentBadge(v) {
			if (v === null || v === undefined)
				return unavailableNode();
			return badge(v ? _('present') : _('absent'), v ? 'ai-ok' : 'ai-muted');
		}

		function renderCaps(res) {
			if (res.__rpcError) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('RPC request failed') + (res.__rpcError ? ': ' + res.__rpcError : ''))]);
				return;
			}

			if (!res.cli) {
				renderCapsUnavailable(_('The SoC control CLI (airoha-soc-ctl) is not installed.'));
				return;
			}

			if (!res.caps || !res.caps.ok) {
				renderCapsUnavailable(_('FTTR capability is unavailable') + ': ' + boxErrorText(res.caps));
				return;
			}

			var c = res.caps.data;

			fill(capsGrid, [
				metricCard(_('HAS_FTTR_OLT'), presentBadge(c.fttr_olt)),
				metricCard(_('Chip family'), c.chip != null ? E('span', {}, String(c.chip)) : unavailableNode()),
				metricCard(_('Revision'), c.revision != null ? E('span', {}, String(c.revision)) : unavailableNode()),
				metricCard(_('NPU harts'), c.harts != null ? E('span', {}, String(c.harts)) : unavailableNode()),
				metricCard(_('PPE2'), presentBadge(c.ppe2)),
				metricCard(_('Driver ABI'), c.driver_abi != null ? E('span', {}, String(c.driver_abi)) : unavailableNode())
			]);

			if (c.fttr_olt === false) {
				fill(alerts, [E('div', { 'class': 'ai-warnbox' },
					_('The runtime caps do not report HAS_FTTR_OLT. The FTTR menu entry stays hidden on this platform.'))]);
			}
			else if (c.fttr_olt === true) {
				fill(alerts, []);
			}
		}

		function renderCapsUnavailable(text) {
			fill(capsGrid, [
				metricCard(_('HAS_FTTR_OLT'), unavailableNode()),
				metricCard(_('Chip family'), unavailableNode()),
				metricCard(_('Revision'), unavailableNode()),
				metricCard(_('NPU harts'), unavailableNode()),
				metricCard(_('PPE2'), unavailableNode()),
				metricCard(_('Driver ABI'), unavailableNode())
			]);
			fill(alerts, [E('div', { 'class': 'ai-alert' }, text)]);
		}

		function renderDetected(det) {
			if (!det) {
				fill(detectGrid, [
					metricCard(_('Detected menu state'), unavailableNode()),
					metricCard(_('Detection result'), unavailableNode()),
					metricCard(_('Detection reason'), unavailableNode()),
					metricCard(_('Last detection'), unavailableNode())
				]);
				return;
			}

			var visible = det.has_fttr_olt === '1';
			var cap = det.has_fttr_capability;

			fill(detectGrid, [
				metricCard(_('Detected menu state'), badge(visible ? _('menu visible') : _('menu hidden'), visible ? 'ai-ok' : 'ai-muted')),
				metricCard(_('Detection result'), cap === '1' ? badge(_('capability reported'), 'ai-ok') : (cap === '0' ? badge(_('capability not reported'), 'ai-warn') : unavailableNode())),
				metricCard(_('Detection reason'), det.reason != null ? E('span', {}, det.reason) : unavailableNode()),
				metricCard(_('Last detection'), isNum(det.detected_at) ? E('span', {}, new Date(det.detected_at * 1000).toLocaleString()) : unavailableNode())
			]);
		}

		function applyOverview(res) {
			if (!res) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('The Airoha control backend did not answer.'))]);
				renderCapsUnavailable(_('The Airoha control backend did not answer.'));
				renderDetected(null);
				return;
			}

			if (!res.cli)
				fill(alerts, [E('div', { 'class': 'ai-alert' },
					_('The SoC control CLI (airoha-soc-ctl) is not installed. FTTR capability telemetry is unavailable.'))]);

			renderCaps(res);
			renderDetected(res.detected);
		}

		function refresh() {
			return callSafe(callOverview).then(function(res) {
				applyOverview(res);
			});
		}

		redetectBtn.addEventListener('click', function() {
			setMsg(redetectMsg, _('Running detection…'), 'ai-muted');
			redetectBtn.disabled = true;
			callSafe(callRedetect).then(function(res) {
				redetectBtn.disabled = false;
				if (res && res.ok) {
					setMsg(redetectMsg, _('Detection finished; the menu state follows the new result.'), 'ai-ok');
					if (res.overview)
						applyOverview(res.overview);
				}
				else {
					setMsg(redetectMsg, _('Detection failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
					if (res && res.overview)
						applyOverview(res.overview);
				}
			});
		});

		var hwGrid = E('div', { 'class': 'ai-grid' }, [
			metricCard(_('OLT MAC base address'), E('span', {}, '0x1fbe4000')),
			metricCard(_('OLT PHY base address'), E('span', {}, '0x1fbe5000')),
			metricCard(_('OLT MAC SPI interrupt'), E('span', {}, '216')),
			metricCard(_('OLT PHY SPI interrupt'), E('span', {}, '215'))
		]);

		var content = E('div', { 'class': 'ai-fttr' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('AN7583 native FTTR OLT capability')),
				E('div', { 'class': 'ai-card' }, [
					capsGrid,
					E('div', { 'class': 'ai-hint' }, _('HAS_FTTR_OLT is reported by airoha-soc-ctl caps when the AN7583 native OLT MAC at 0x1fbe4000 is present.'))
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Menu detection state')),
				E('div', { 'class': 'ai-card' }, [
					detectGrid,
					E('div', { 'class': 'ai-row' }, [redetectBtn, redetectMsg]),
					E('div', { 'class': 'ai-hint' }, _('The menu entry depends on /etc/config/airoha_fttr capability.has_fttr_olt=1. Detection runs at boot through /etc/init.d/airoha-fttr-detect and clears the LuCI menu cache; when the capability is absent the menu entry stays hidden.'))
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Hardware address map')),
				E('div', { 'class': 'ai-card' }, [
					hwGrid,
					E('div', { 'class': 'ai-hint' }, _('Addresses and interrupt numbers are taken from airoha_soc_map.h (AIROHA_FTTR_OLT_MAC_BASE, AIROHA_FTTR_OLT_PHY_BASE, AIROHA_SPI_IRQ_FTTR_OLT_MAC, AIROHA_SPI_IRQ_FTTR_OLT_PHY).'))
				])
			])
		]);

		fill(capsGrid, []);
		fill(detectGrid, []);
		refresh();
		poll.add(refresh, 5);

		return content;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
