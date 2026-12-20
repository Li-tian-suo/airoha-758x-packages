// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha QoS v2: Per-App DPI classification & policy view backed by
// /usr/share/airoha-qos-v2/app_signatures.json and /proc/net/airoha_dpi.

'use strict';
'require view';
'require poll';
'require rpc';

var callCatalog = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'appCatalog',
	params: []
});

var callSaveAppRule = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'saveAppRule',
	params: ['app', 'app_id', 'rate', 'dscp', 'action', 'enabled']
});

var callDelDpi = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'delDpi',
	params: ['app']
});

var CSS = [
	'.ai-qos { --ai-card-bg: rgba(127,127,127,0.08); --ai-card-border: rgba(127,127,127,0.28); --ai-ok: #1a7f37; --ai-warn: #9a6700; --ai-bad: #cf222e; --ai-accent: #0969da; --ai-muted: rgba(110,118,129,0.95); max-width: 1300px; line-height: 1.45; }',
	'@media (prefers-color-scheme: dark) { .ai-qos { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); } }',
	'html.dark .ai-qos, body.dark .ai-qos, [data-theme="dark"] .ai-qos, [data-bs-theme="dark"] .ai-qos { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); }',
	'.ai-qos .ai-section { margin: 0 0 16px 0; }',
	'.ai-qos h3.ai-heading { font-size: 1.02em; font-weight: 600; margin: 0 0 8px 0; color: inherit; background: none; border: 0; }',
	'.ai-qos .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; }',
	'.ai-qos .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 6px; }',
	'.ai-qos .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 110px; flex: 0 1 150px; }',
	'.ai-qos .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-qos .ai-tabs { display: flex; flex-wrap: wrap; gap: 6px; margin-bottom: 8px; }',
	'.ai-qos .ai-tab { padding: 4px 10px; border-radius: 999px; border: 1px solid var(--ai-card-border); background: transparent; color: inherit; cursor: pointer; font-size: 0.84em; }',
	'.ai-qos .ai-tab.active { border-color: var(--ai-accent); color: var(--ai-accent); font-weight: 600; }',
	'.ai-qos .ai-table-wrap { overflow-x: auto; }',
	'.ai-qos table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-qos table.ai-table th, .ai-qos table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-qos .ai-badge { display: inline-block; padding: 0.05em 0.5em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.78em; }',
	'.ai-qos .ai-ok { color: var(--ai-ok); } .ai-qos .ai-warn { color: var(--ai-warn); } .ai-qos .ai-bad { color: var(--ai-bad); } .ai-qos .ai-accent { color: var(--ai-accent); } .ai-qos .ai-muted { color: var(--ai-muted); }',
	'.ai-qos .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-qos .ai-msg { font-size: 0.85em; }',
	'.ai-qos .ai-alert { padding: 8px 10px; border-radius: 6px; border: 1px solid var(--ai-warn); color: var(--ai-warn); margin-bottom: 10px; font-size: 0.88em; }'
].join('\n');

function fill(node, children) {
	node.textContent = '';
	for (var i = 0; i < children.length; i++)
		node.appendChild(children[i]);
}

function fmtBytes(v) {
	if (typeof v !== 'number' || !isFinite(v)) return '0 B';
	var units = ['B', 'KiB', 'MiB', 'GiB'];
	var i = 0, n = v;
	while (n >= 1024 && i < units.length - 1) { n /= 1024; i++; }
	return (i === 0 ? String(Math.round(n)) : n.toFixed(n >= 100 ? 0 : 1)) + ' ' + units[i];
}

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(e) {
		return { ok: false, error: (e && e.message) ? e.message : 'RPC error' };
	});
}

return view.extend({
	render: function() {
		var state = { cat: 'all', query: '', data: null };
		var alerts = E('div', {});
		var activeBox = E('div', {});
		var catTabs = E('div', { 'class': 'ai-tabs' });
		var catalogBox = E('div', {});
		var formMsg = E('span', { 'class': 'ai-msg' });

		var fPattern = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '31', 'placeholder': 'youtube' });
		var fAppId = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '0', 'max': '255', 'placeholder': _('auto') });
		var fRate = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '0', 'max': '10000000', 'value': '0' });
		var fDscp = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '0', 'max': '63', 'value': '34' });
		var fAction = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'dscp' }, _('DSCP mark only')),
			E('option', { 'value': 'limit' }, _('Rate limit + DSCP')),
			E('option', { 'value': 'block' }, _('Block (drop)'))
		]);
		var fEnabled = E('input', { 'type': 'checkbox', 'checked': 'checked' });
		var saveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Save rule'));
		var searchInput = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'placeholder': _('Search app, pattern, or domain…') });

		function setMsg(txt, cls) {
			formMsg.textContent = txt || '';
			formMsg.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function field(label, el) {
			return E('div', { 'class': 'ai-field' }, [E('label', {}, label), el]);
		}

		function loadIntoForm(app, aid, rate, dscp, action, enabled) {
			fPattern.value = app || '';
			fAppId.value = (aid != null && aid > 0) ? String(aid) : '';
			fRate.value = String(rate != null ? rate : 0);
			fDscp.value = String(dscp != null ? dscp : 0);
			fAction.value = action || 'dscp';
			fEnabled.checked = (enabled !== false);
			fPattern.focus();
		}

		function renderActive(rules) {
			if (!rules || !rules.length) {
				fill(activeBox, [E('div', { 'class': 'ai-hint' }, _('No application DPI rules configured yet.'))]);
				return;
			}
			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Pattern')),
				E('th', {}, _('Mark ID')),
				E('th', {}, _('Policy')),
				E('th', {}, _('Rate (KBPS)')),
				E('th', {}, _('DSCP')),
				E('th', {}, _('Hits (pkts / bytes)')),
				E('th', {}, _('Status')),
				E('th', {}, _('Action'))
			]));
			var tbody = E('tbody', {});
			for (var i = 0; i < rules.length; i++) {
				(function(r) {
					var editBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-edit' }, _('Edit'));
					editBtn.addEventListener('click', function() {
						loadIntoForm(r.app, r.app_id, r.rate_kbps, r.dscp, r.action, r.enabled);
					});
					var togBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button' }, r.enabled === false ? _('Enable') : _('Disable'));
					togBtn.addEventListener('click', function() {
						togBtn.disabled = true;
						callSafe(function() {
							return callSaveAppRule(r.app, r.app_id || 0, r.rate_kbps || 0, r.dscp || 0, r.action || 'limit', r.enabled === false);
						}).then(refresh);
					});
					var delBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-remove' }, _('Delete'));
					delBtn.addEventListener('click', function() {
						if (!confirm(_('Delete the DPI rule for "%s"?').format(r.app))) return;
						delBtn.disabled = true;
						callSafe(function() { return callDelDpi(r.app); }).then(refresh);
					});
					var statusCls = (r.enabled === false) ? 'ai-muted' : (r.active ? 'ai-ok' : 'ai-warn');
					var statusTxt = (r.enabled === false) ? _('disabled') : (r.active ? _('active') : _('pending'));
					tbody.appendChild(E('tr', {}, [
						E('td', {}, r.app),
						E('td', {}, r.app_id != null ? String(r.app_id) : '—'),
						E('td', {}, E('span', { 'class': 'ai-badge ' + (r.action === 'block' ? 'ai-bad' : 'ai-accent') }, r.action || 'limit')),
						E('td', {}, r.rate_kbps > 0 ? String(r.rate_kbps) : _('unlimited')),
						E('td', {}, String(r.dscp != null ? r.dscp : 0)),
						E('td', {}, String(r.packets || 0) + ' / ' + fmtBytes(r.bytes || 0)),
						E('td', {}, E('span', { 'class': 'ai-badge ' + statusCls }, statusTxt)),
						E('td', {}, E('div', { 'style': 'display:flex;gap:4px;' }, [editBtn, togBtn, delBtn]))
					]));
				})(rules[i]);
			}
			fill(activeBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function renderCatalog() {
			var d = state.data;
			if (!d) return;
			var cats = [{ id: 'all', name: _('All') }].concat(d.categories || []);
			var tabEls = [];
			for (var c = 0; c < cats.length; c++) {
				(function(cat) {
					var btn = E('button', {
						'type': 'button',
						'class': 'ai-tab' + (state.cat === cat.id ? ' active' : '')
					}, cat.name);
					btn.addEventListener('click', function() {
						state.cat = cat.id;
						renderCatalog();
					});
					tabEls.push(btn);
				})(cats[c]);
			}
			fill(catTabs, tabEls);

			var ruleMap = {};
			var rules = d.rules || [];
			for (var r = 0; r < rules.length; r++)
				ruleMap[rules[r].app] = rules[r];

			var q = state.query.toLowerCase();
			var apps = (d.apps || []).filter(function(a) {
				if (state.cat !== 'all' && a.category !== state.cat)
					return false;
				if (!q) return true;
				var doms = (a.domains || []).join(' ');
				var hay = (a.name + ' ' + a.pattern + ' ' + doms + ' ' + a.category).toLowerCase();
				return hay.indexOf(q) >= 0;
			});

			if (!apps.length) {
				fill(catalogBox, [E('div', { 'class': 'ai-hint' }, _('No matching app signatures found.'))]);
				return;
			}

			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Application')),
				E('th', {}, _('Pattern')),
				E('th', {}, _('Category')),
				E('th', {}, _('Domains / Hint')),
				E('th', {}, _('Default DSCP')),
				E('th', {}, _('Action'))
			]));
			var tbody = E('tbody', {});
			for (var i = 0; i < apps.length; i++) {
				(function(a) {
					var existing = ruleMap[a.pattern];
					var addBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button ' + (existing ? 'cbi-button-edit' : 'cbi-button-add') },
						existing ? _('Configured') : _('Quick apply'));
					addBtn.addEventListener('click', function() {
						if (existing) {
							loadIntoForm(existing.app, existing.app_id, existing.rate_kbps, existing.dscp, existing.action, existing.enabled);
							return;
						}
						addBtn.disabled = true;
						var act = (a.default_rate_kbps > 0) ? 'limit' : 'dscp';
						callSafe(function() {
							return callSaveAppRule(a.pattern, a.app_id || 0, a.default_rate_kbps || 0, a.default_dscp || 0, act, true);
						}).then(function(res) {
							if (res && res.ok)
								setMsg(_('DPI rule applied'), 'ai-ok');
							else
								setMsg(_('Applying the DPI rule failed') + ': ' + (res && res.error ? res.error : ''), 'ai-bad');
							refresh();
						});
					});
					var hint = (a.domains && a.domains.length) ? a.domains.slice(0, 3).join(', ') : _('heuristic / L4 port');
					tbody.appendChild(E('tr', {}, [
						E('td', {}, a.name),
						E('td', {}, E('code', {}, a.pattern)),
						E('td', {}, a.category),
						E('td', { 'class': 'ai-muted' }, hint),
						E('td', {}, String(a.default_dscp || 0)),
						E('td', {}, addBtn)
					]));
				})(apps[i]);
			}
			fill(catalogBox, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function refresh() {
			return callSafe(callCatalog).then(function(res) {
				if (!res || !res.ok) {
					fill(alerts, [E('div', { 'class': 'ai-alert' }, _('App catalog is unavailable') + ': ' + (res && res.error ? res.error : _('no response')))]);
					return;
				}
				state.data = res;
				var msgs = [];
				if (!res.kernel_dpi)
					msgs.push(E('div', { 'class': 'ai-alert' }, _('kmod-airoha-dpi (/proc/net/airoha_dpi) is not loaded; rules are persisted and will sync when the module loads.')));
				if (res.global && !res.global.nft_ratelimit)
					msgs.push(E('div', { 'class': 'ai-hint' }, _('Note: enable "nftables DPI rate-limit" on the Overview tab to enforce software kbps limits on matched flows. DSCP marks and Block rules always apply.')));
				fill(alerts, msgs);
				renderActive(res.rules || []);
				renderCatalog();
			});
		}

		saveBtn.addEventListener('click', function() {
			var app = fPattern.value.trim();
			var aid = fAppId.value.trim() ? parseInt(fAppId.value.trim(), 10) : 0;
			var rate = parseInt(fRate.value.trim() || '0', 10);
			var dscp = parseInt(fDscp.value.trim() || '0', 10);
			if (!/^[A-Za-z0-9][A-Za-z0-9_.+-]{0,30}$/.test(app)) {
				setMsg(_('Pattern must be 1 to 31 characters of letters, digits, dot, underscore, plus or dash.'), 'ai-bad');
				return;
			}
			saveBtn.disabled = true;
			setMsg(_('Applying…'), 'ai-muted');
			callSafe(function() {
				return callSaveAppRule(app, isNaN(aid) ? 0 : aid, isNaN(rate) ? 0 : rate, isNaN(dscp) ? 0 : dscp, fAction.value, fEnabled.checked);
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(_('DPI rule applied'), 'ai-ok');
					refresh();
				} else {
					setMsg(_('Applying the DPI rule failed') + ': ' + (res && res.error ? res.error : ''), 'ai-bad');
				}
			});
		});

		searchInput.addEventListener('input', function() {
			state.query = searchInput.value.trim();
			renderCatalog();
		});

		var node = E('div', { 'class': 'ai-qos' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Add or edit application DPI policy')),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-row', 'style': 'margin-top:0' }, [
						field(_('Pattern'), fPattern),
						field(_('Mark ID (1..255)'), fAppId),
						field(_('Policy'), fAction),
						field(_('Rate (KBPS, 0=unlimited)'), fRate),
						field(_('DSCP (0..63)'), fDscp),
						E('div', { 'class': 'ai-field', 'style': 'flex:0 0 auto;min-width:80px' }, [
							E('label', {}, _('Enabled')),
							fEnabled
						]),
						E('div', { 'class': 'ai-field', 'style': 'flex:0 0 auto' }, [
							E('label', {}, ' '),
							saveBtn
						]),
						formMsg
					])
				])
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Active application rules')),
				E('div', { 'class': 'ai-card' }, activeBox)
			]),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Curated L7 application catalog')),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-row', 'style': 'margin-top:0;margin-bottom:8px' }, [
						E('div', { 'style': 'flex:1 1 260px;max-width:420px' }, searchInput)
					]),
					catTabs,
					catalogBox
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
