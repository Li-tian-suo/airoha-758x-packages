// SPDX-License-Identifier: GPL-2.0-or-later
'use strict';
'require view';
'require ui';
'require airoha-multiwan.common as mw';

return view.extend({
	handleSaveApply: null,
	handleSave: null,
	handleReset: null,

	presetSvg: function(kind) {
		var ns = 'http://www.w3.org/2000/svg';
		var paths = {
			fast: 'M13 2L4 14h7l-1 8 9-12h-7l1-8z',
			balanced: 'M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18zm-3.5 9.2l2.3 2.3 4.7-4.8',
			conservative: 'M12 3l7 3v5c0 4.5-3 8.2-7 9.8C8 19.2 5 15.5 5 11V6l7-3z'
		};
		var svg = document.createElementNS(ns, 'svg');
		svg.setAttribute('viewBox', '0 0 24 24');
		svg.setAttribute('width', '16');
		svg.setAttribute('height', '16');
		svg.setAttribute('fill', 'none');
		svg.setAttribute('stroke', 'currentColor');
		svg.setAttribute('stroke-width', '2');
		svg.setAttribute('stroke-linecap', 'round');
		svg.setAttribute('stroke-linejoin', 'round');
		var p = document.createElementNS(ns, 'path');
		p.setAttribute('d', paths[kind] || paths.balanced);
		svg.appendChild(p);
		return svg;
	},

	load: function() {
		mw.ensureCss();
		return mw.callStatus();
	},

	render: function(st) {
		var self = this;
		var cfg = (st && st.config) || {};
		var g = cfg.global || {};
		var reload = function() { window.location.reload(); };
		var curMode = mw.getUiMode(st);
		var proTab = 'control';
		var rootSlot = E('div', { 'class': 'rtlmw' });
		var proVals = {
			enabled: !!g.enabled,
			uplink_dev: g.uplink_dev || 'pon0',
			manage_firewall: g.manage_firewall !== false,
			probe_interval: String(g.probe_interval || 5),
			telemetry_interval: String(g.telemetry_interval || 2),
			probe_timeout: String(g.probe_timeout || 2),
			down_threshold: String(g.down_threshold || 3),
			up_threshold: String(g.up_threshold || 2),
			flush_hw_on_failover: g.flush_hw_on_failover !== false,
			recover_failback: g.recover_failback !== false,
			allow_lan_lockout: !!g.allow_lan_lockout,
			proxy_compat: g.proxy_compat !== false,
			proxy_outbound_mark: g.proxy_outbound_mark || '',
			proxy_outbound_target: g.proxy_outbound_target || '',
			learn_enabled: g.learn_enabled !== false,
			learn_dpi_backfill: g.learn_dpi_backfill !== false,
			learn_slash24_promote: g.learn_slash24_promote !== false,
			learn_elephant_p2p: g.learn_elephant_p2p !== false,
			learn_tcn_enabled: g.learn_tcn_enabled !== false,
			learn_tcn_finetune: g.learn_tcn_finetune !== false,
			learn_affinity_probe: !!g.learn_affinity_probe,
			learn_ignore: (g.learn_ignore || []).join('\n'),
			autopilot_enabled: !!g.autopilot_enabled,
			autopilot_mode: g.autopilot_mode || 'auto',
			autopilot_trial_hours: String(g.autopilot_trial_hours != null ? g.autopilot_trial_hours : 72),
			autopilot_min_samples: String(g.autopilot_min_samples || 6),
			autopilot_min_adv_ms: String(g.autopilot_min_adv_ms || 15),
			autopilot_probe_budget: String(g.autopilot_probe_budget || 3),
			autopilot_max_rules: String(g.autopilot_max_rules || 32)
		};

		var sensitivityPresets = [
			{
				id: 'fast',
				title: _('Fast Failover'),
				badge: _('~6s'),
				tone: 'good',
				desc: _('Check every 3s and switch after 2 misses (~6s). Best for gaming, live streaming, and voice calls.'),
				vals: { probe_interval: 3, probe_timeout: 2, down_threshold: 2, up_threshold: 2 }
			},
			{
				id: 'balanced',
				title: _('Balanced (Recommended)'),
				badge: _('~15s'),
				tone: 'accent',
				desc: _('Check every 5s and switch after 3 misses (~15s). Ideal for daily home use without false switches.'),
				vals: { probe_interval: 5, probe_timeout: 2, down_threshold: 3, up_threshold: 2 }
			},
			{
				id: 'conservative',
				title: _('Conservative'),
				badge: _('~40s'),
				tone: 'warn',
				desc: _('Check every 10s and switch after 4 misses (~40s). Absorbs brief ISP hiccups on jittery lines.'),
				vals: { probe_interval: 10, probe_timeout: 3, down_threshold: 4, up_threshold: 3 }
			}
		];

		function detectPreset() {
			var iv = Number(g.probe_interval || 5);
			var to = Number(g.probe_timeout || 2);
			var dn = Number(g.down_threshold || 3);
			var up = Number(g.up_threshold || 2);
			for (var i = 0; i < sensitivityPresets.length; i++) {
				var v = sensitivityPresets[i].vals;
				if (iv === v.probe_interval && to === v.probe_timeout && dn === v.down_threshold && up === v.up_threshold)
					return sensitivityPresets[i].id;
			}
			return 'custom';
		}

		function presetTitle(id) {
			for (var i = 0; i < sensitivityPresets.length; i++) {
				if (sensitivityPresets[i].id === id)
					return sensitivityPresets[i].title;
			}
			return _('Custom (Pro)');
		}

		function openRollbackModal() {
			ui.showModal(_('Confirm Rollback'), [
				E('p', {}, _('Disable Multi-WAN orchestrator, remove all managed mwan_* sections, and restore pre-apply LAN/firewall snapshot?')),
				E('div', { 'class': 'right', 'style': 'display:flex;gap:8px;justify-content:flex-end' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
					E('button', {
						'class': 'btn cbi-button cbi-button-negative',
						'click': function() {
							mw.callRollback().then(function() {
								ui.hideModal();
								ui.addNotification(null, E('p', _('Rolled back successfully.')), 'info');
								reload();
							});
						}
					}, _('Confirm Rollback'))
				])
			]);
		}

		function renderAll(mode) {
			curMode = (mode === 'pro') ? 'pro' : 'scene';
			rootSlot.className = 'rtlmw' + (curMode === 'pro' ? ' is-pro' : '');
			rootSlot.innerHTML = '';

			/* ==================== CONSUMER SCENE MODE ==================== */
			if (curMode === 'scene') {
				var activePreset = detectPreset();
				var selectedPreset = activePreset;
				var cardEls = {};
				var drawerSlot = E('div', { 'class': 'mw-scene-drawer' });
				var headBadgeSlot = E('span', {}, mw.badge(_('Current:') + ' ' + presetTitle(activePreset), activePreset === 'custom' ? '' : 'accent'));

				function drawSensitivityDrawer() {
					drawerSlot.innerHTML = '';
					Object.keys(cardEls).forEach(function(k) {
						cardEls[k].className = 'mw-scene-card' + (selectedPreset === k ? ' is-selected' : '');
					});
					var chosen = null;
					for (var i = 0; i < sensitivityPresets.length; i++) {
						if (sensitivityPresets[i].id === selectedPreset) {
							chosen = sensitivityPresets[i];
							break;
						}
					}
					var iv = chosen ? chosen.vals.probe_interval : Number(g.probe_interval || 5);
					var to = chosen ? chosen.vals.probe_timeout : Number(g.probe_timeout || 2);
					var dn = chosen ? chosen.vals.down_threshold : Number(g.down_threshold || 3);
					var up = chosen ? chosen.vals.up_threshold : Number(g.up_threshold || 2);
					var switchSec = iv * dn;

					var summary = E('div', { 'style': 'font-size:12.5px;color:var(--mw-muted);line-height:1.55' }, [
						E('strong', { 'style': 'color:var(--mw-text)' }, chosen ? chosen.title : _('Custom Pro Timers')),
						' · ',
						_('Check every %ds · Timeout %ds · Switch after %d misses (~%ds) · Recover after %d hits').format(iv, to, dn, switchSec, up)
					]);

					var savePresetBtn = E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							if (!chosen) {
								ui.addNotification(null, E('p', _('Select a sensitivity profile above, or edit custom timers in Pro Mode.')), 'info');
								return;
							}
							var payload = {
								probe_interval: String(chosen.vals.probe_interval),
								probe_timeout: String(chosen.vals.probe_timeout),
								down_threshold: String(chosen.vals.down_threshold),
								up_threshold: String(chosen.vals.up_threshold)
							};
							mw.callSaveGlobal(payload).then(function() {
								g.probe_interval = chosen.vals.probe_interval;
								g.probe_timeout = chosen.vals.probe_timeout;
								g.down_threshold = chosen.vals.down_threshold;
								g.up_threshold = chosen.vals.up_threshold;
								proVals.probe_interval = String(chosen.vals.probe_interval);
								proVals.probe_timeout = String(chosen.vals.probe_timeout);
								proVals.down_threshold = String(chosen.vals.down_threshold);
								proVals.up_threshold = String(chosen.vals.up_threshold);
								activePreset = chosen.id;
								ui.addNotification(null, E('p', _('Failover sensitivity saved. Click Apply Now to activate.')), 'info');
								renderAll('scene');
							});
						}
					}, _('Save Sensitivity'));

					drawerSlot.appendChild(E('div', { 'class': 'mw-scene-row' }, [
						E('div', { 'style': 'flex:1 1 320px' }, summary),
						savePresetBtn
					]));
				}

				var presetGrid = E('div', { 'class': 'mw-scene-grid' }, sensitivityPresets.map(function(sp) {
					var isCur = (activePreset === sp.id);
					var pick = function() {
						selectedPreset = sp.id;
						drawSensitivityDrawer();
					};
					var el = E('div', {
						'role': 'button',
						'tabindex': '0',
						'class': 'mw-scene-card' + (selectedPreset === sp.id ? ' is-selected' : ''),
						'click': pick,
						'keydown': function(ev) {
							if (ev.key === 'Enter' || ev.key === ' ') {
								ev.preventDefault();
								pick();
							}
						}
					}, [
						E('div', { 'class': 'mw-scene-head' }, [
							E('span', { 'class': 'mw-scene-title' }, [
								E('span', { 'class': 'mw-scene-ico' }, self.presetSvg(sp.id)),
								E('span', {}, sp.title)
							]),
							isCur ? mw.badge(_('Active'), 'good') : mw.badge(sp.badge, sp.tone)
						]),
						E('div', { 'class': 'mw-scene-desc' }, sp.desc)
					]);
					cardEls[sp.id] = el;
					return el;
				}));
				drawSensitivityDrawer();

				var sensitivityCard = E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, _('1. Failover Sensitivity')),
						headBadgeSlot
					]),
					presetGrid,
					drawerSlot
				]);

				var statusBadgeSlot = E('span', {}, mw.badge(g.enabled ? _('Orchestrator Enabled') : _('Standby'), g.enabled ? 'good' : ''));

				function buildSwitchRow(title, desc, checked, key, liveReload) {
					var sw = mw.buildToggleSwitch(checked, function(on, inp) {
						var payload = {};
						payload[key] = on ? '1' : '0';
						mw.callSaveGlobal(payload).then(function() {
							g[key] = on;
							if (Object.prototype.hasOwnProperty.call(proVals, key))
								proVals[key] = on;
							if (key === 'enabled') {
								statusBadgeSlot.innerHTML = '';
								statusBadgeSlot.appendChild(mw.badge(on ? _('Orchestrator Enabled') : _('Standby'), on ? 'good' : ''));
							}
							ui.addNotification(null, E('p', liveReload
								? _('Auto-Pilot updated.')
								: _('Setting saved. Click Apply Now to activate changes.')), 'info');
						}, function(err) {
							inp.checked = !on;
							ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
						});
					}, title);
					return E('div', {
						'class': 'mw-scene-row',
						'style': 'padding:12px 14px;border-radius:var(--mw-radius);border:1px solid var(--mw-border);background:var(--mw-inset)'
					}, [
						E('div', { 'style': 'flex:1 1 280px;min-width:0' }, [
							E('div', { 'style': 'font-size:13.5px;font-weight:700;color:var(--mw-text);margin-bottom:2px' }, title),
							E('div', { 'style': 'font-size:12px;color:var(--mw-muted);line-height:1.45' }, desc)
						]),
						sw
					]);
				}

				var essentialsCard = E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, _('2. Everyday Switches')),
						statusBadgeSlot
					]),
					E('div', { 'style': 'display:flex;flex-direction:column;gap:10px' }, [
						buildSwitchRow(
							_('Multi-WAN & Service Orchestrator'),
							_('Master switch for multi-broadband load balancing, failover, and policy steering.'),
							!!g.enabled, 'enabled', false
						),
						buildSwitchRow(
							_('Auto-Failback to Primary WAN'),
							_('Automatically move traffic back to your primary broadband once it recovers.'),
							g.recover_failback !== false, 'recover_failback', false
						),
						buildSwitchRow(
							_('Transparent Proxy Compatibility'),
							_('Prevent routing loops with OpenClash, PassWall, or Sing-box (skips proxy marks & Fake-IP).'),
							g.proxy_compat !== false, 'proxy_compat', false
						),
						buildSwitchRow(
							_('Auto-Pilot Smart App Optimization'),
							_('Automatically trial apps across WANs and steer them to the lower-latency line.'),
							!!g.autopilot_enabled, 'autopilot_enabled', true
						)
					])
				]);

				var simpleRollbackCard = E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, _('3. Config Backup & Safe Rollback')),
						mw.badge(st && st.has_snapshot ? _('Snapshot Ready') : _('No Snapshot Yet'), st && st.has_snapshot ? 'good' : '')
					]),
					E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:14px' },
						_('Back up or restore your Multi-WAN configuration anytime, or roll back to the automatic pre-apply snapshot to restore your original LAN ports and firewall.')),
					E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openExportModal('full', 'json'); } }, _('Export Config')),
						E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openImportModal(reload); } }, _('Import Config')),
						E('button', { 'class': 'btn cbi-button cbi-button-negative', 'click': openRollbackModal }, _('Rollback to Original Network'))
					])
				]);

				var proHintCard = E('div', { 'class': 'mw-ap-banner', 'style': 'margin-bottom:0' }, [
					E('span', { 'style': 'font-size:13px;color:var(--mw-muted)' },
						_('Need custom probe timers, optical uplink device, proxy outbound fwmark pinning, 1D-TCN self-learning knobs, or Auto-Pilot thresholds?')),
					E('button', {
						'class': 'btn cbi-button',
						'click': function() {
							mw.callSaveGlobal({ ui_mode: 'pro' }).then(function() { renderAll('pro'); }, function() { renderAll('pro'); });
						}
					}, _('Switch to Pro Mode →'))
				]);

				/* Consumer Safety & Failover Hero Banner */
				var curIv = Number(g.probe_interval || 5);
				var curDn = Number(g.down_threshold || 3);
				var curUp = Number(g.up_threshold || 2);
				var shieldSvg = self.presetSvg('conservative');
				shieldSvg.setAttribute('width', '24');
				shieldSvg.setAttribute('height', '24');
				var safetyHero = E('div', { 'class': 'mw-hero ' + (g.enabled ? 'is-good' : 'is-warn') }, [
					E('div', { 'class': 'mw-hero-left' }, [
						E('div', { 'class': 'mw-hero-orb' }, shieldSvg),
						E('div', { 'style': 'min-width:0' }, [
							E('div', { 'class': 'mw-hero-title' }, g.enabled ? _('Failover & Safety Protection Active') : _('Safety Guard Ready (Standby)')),
							E('div', { 'class': 'mw-hero-sub' },
								_('Automatic broadband health monitoring, proxy loop prevention, and one-click snapshot recovery keep your home network resilient.')),
							E('div', { 'class': 'mw-hero-pills' }, [
								mw.badge(presetTitle(activePreset), 'accent'),
								mw.badge(g.proxy_compat !== false ? _('Proxy Guard On') : _('Proxy Guard Off'), g.proxy_compat !== false ? 'good' : 'warn'),
								mw.badge(st && st.has_snapshot ? _('Snapshot Ready') : _('No Snapshot Yet'), st && st.has_snapshot ? 'good' : '')
							])
						])
					]),
					E('div', { 'class': 'mw-hero-speeds' }, [
						E('div', { 'class': 'mw-hero-speed' }, [
							E('div', { 'class': 'mw-hero-speed-k' }, _('Switchover Speed')),
							E('div', { 'class': 'mw-hero-speed-v is-down' }, '~' + (curIv * curDn) + 's')
						]),
						E('div', { 'class': 'mw-hero-speed' }, [
							E('div', { 'class': 'mw-hero-speed-k' }, _('Auto-Recover Time')),
							E('div', { 'class': 'mw-hero-speed-v is-up' }, '~' + (curIv * curUp) + 's')
						])
					])
				]);

				rootSlot.appendChild(E('div', { 'class': 'mw-header is-tiered' }, [
					E('div', { 'class': 'mw-header-top' }, [
						E('div', { 'class': 'mw-header-title' }, [
							E('div', { 'class': 'mw-eyebrow' }, _('Consumer Scene Mode · Failover & Backup')),
							E('h2', {}, _('Failover Sensitivity & Safe Backup')),
							E('p', { 'class': 'mw-subtitle' },
								_('Pick how quickly traffic switches when a line drops, toggle everyday protections, or back up and roll back your network safely.'))
						]),
						E('div', { 'class': 'mw-header-pin' }, [ mw.buildModeToggle('scene', renderAll) ])
					]),
					E('div', { 'class': 'mw-header-bar' }, [
						E('div', { 'class': 'mw-actions' }, [
							E('button', { 'class': 'btn cbi-button cbi-button-action', 'click': function() { mw.runApply(reload); } }, _('Apply Now'))
						])
					])
				]));
				rootSlot.appendChild(safetyHero);
				rootSlot.appendChild(sensitivityCard);
				rootSlot.appendChild(essentialsCard);
				rootSlot.appendChild(simpleRollbackCard);
				rootSlot.appendChild(proHintCard);
				return;
			}

			/* ==================== PRO MODE (CCIE / NOC Engineering Control Panel) ==================== */
			function bindText(el, key) {
				el.addEventListener('input', function() { proVals[key] = el.value; });
				el.addEventListener('change', function() { proVals[key] = el.value; });
				return el;
			}

			function buildEngToggle(tag, tone, title, desc, key) {
				var sw = mw.buildToggleSwitch(!!proVals[key], function(on) {
					proVals[key] = on;
				}, title);
				return E('div', { 'class': 'mw-eng-row' }, [
					E('div', { 'class': 'mw-eng-row-main' }, [
						E('div', { 'class': 'mw-eng-row-title', 'style': 'display:flex;align-items:center;gap:6px;flex-wrap:wrap' }, [
							tag ? mw.badge(tag, tone || '') : '',
							E('span', {}, title)
						]),
						desc ? E('div', { 'class': 'mw-eng-row-desc' }, desc) : ''
					]),
					sw
				]);
			}

			function saveAllPro() {
				var igs = String(proVals.learn_ignore || '').split(/[\s,]+/).map(function(x) { return x.trim(); }).filter(Boolean);
				mw.callSaveGlobal({
					enabled: proVals.enabled ? '1' : '0',
					uplink_dev: String(proVals.uplink_dev || '').trim() || 'pon0',
					manage_firewall: proVals.manage_firewall ? '1' : '0',
					probe_interval: String(proVals.probe_interval || '').trim() || '5',
					telemetry_interval: String(proVals.telemetry_interval || '').trim() || '2',
					probe_timeout: String(proVals.probe_timeout || '').trim() || '2',
					down_threshold: String(proVals.down_threshold || '').trim() || '3',
					up_threshold: String(proVals.up_threshold || '').trim() || '2',
					flush_hw_on_failover: proVals.flush_hw_on_failover ? '1' : '0',
					recover_failback: proVals.recover_failback ? '1' : '0',
					allow_lan_lockout: proVals.allow_lan_lockout ? '1' : '0',
					proxy_compat: proVals.proxy_compat ? '1' : '0',
					proxy_outbound_mark: String(proVals.proxy_outbound_mark || '').trim(),
					proxy_outbound_target: proVals.proxy_outbound_target || '',
					learn_enabled: proVals.learn_enabled ? '1' : '0',
					learn_dpi_backfill: proVals.learn_dpi_backfill ? '1' : '0',
					learn_slash24_promote: proVals.learn_slash24_promote ? '1' : '0',
					learn_elephant_p2p: proVals.learn_elephant_p2p ? '1' : '0',
					learn_tcn_enabled: proVals.learn_tcn_enabled ? '1' : '0',
					learn_tcn_finetune: proVals.learn_tcn_finetune ? '1' : '0',
					learn_affinity_probe: proVals.learn_affinity_probe ? '1' : '0',
					learn_ignore: igs,
					autopilot_enabled: proVals.autopilot_enabled ? '1' : '0',
					autopilot_mode: proVals.autopilot_mode || 'auto',
					autopilot_trial_hours: String(proVals.autopilot_trial_hours || '').trim() || '72',
					autopilot_min_samples: String(proVals.autopilot_min_samples || '').trim() || '6',
					autopilot_min_adv_ms: String(proVals.autopilot_min_adv_ms || '').trim() || '15',
					autopilot_probe_budget: String(proVals.autopilot_probe_budget || '').trim() || '3',
					autopilot_max_rules: String(proVals.autopilot_max_rules || '').trim() || '32'
				}).then(function() {
					ui.addNotification(null, E('p', _('Global settings saved.')), 'info');
					reload();
				});
			}

			var ivNum = Number(proVals.probe_interval) || 5;
			var dnNum = Number(proVals.down_threshold) || 3;
			var upNum = Number(proVals.up_threshold) || 2;
			var igLines = String(proVals.learn_ignore || '').split(/[\s,]+/).filter(Boolean);

			var proNocStrip = E('div', { 'class': 'mw-noc-strip' }, [
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (proVals.enabled ? 'is-up' : 'is-warn') }),
					E('span', {}, 'ORCH'),
					E('strong', {}, proVals.enabled ? 'ON' : 'STANDBY')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'UPLINK'),
					E('strong', {}, proVals.uplink_dev || 'pon0')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'FAILOVER'),
					E('strong', {}, '~' + (ivNum * dnNum) + 's (' + ivNum + 's×' + dnNum + ')')
				]),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'RECOVER'),
					E('strong', {}, '~' + (ivNum * upNum) + 's (' + ivNum + 's×' + upNum + ')')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (proVals.proxy_compat ? 'is-up' : 'is-warn') }),
					E('span', {}, 'PROXY'),
					E('strong', {}, proVals.proxy_compat ? 'mangle+5' : 'OFF')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (proVals.learn_enabled && proVals.learn_tcn_enabled ? 'is-up' : '') }),
					E('span', {}, '1D-TCN'),
					E('strong', {}, proVals.learn_enabled && proVals.learn_tcn_enabled ? '362p' : 'OFF')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (st && st.has_snapshot ? 'is-up' : 'is-warn') }),
					E('span', {}, 'SNAPSHOT'),
					E('strong', {}, st && st.has_snapshot ? 'READY' : 'NONE')
				])
			]);

			var proWsDefs = [
				{ id: 'control', label: _('Control Plane & Proxy'), cnt: '~' + (ivNum * dnNum) + 's' },
				{ id: 'ai', label: _('AI & 1D-TCN Engine'), cnt: proVals.learn_enabled ? 'L1–L3' : 'OFF' },
				{ id: 'autopilot', label: _('Auto-Pilot Tuning'), cnt: proVals.autopilot_enabled ? proVals.autopilot_mode : 'OFF' },
				{ id: 'snapshot', label: _('Snapshot & Raw Config'), cnt: st && st.has_snapshot ? 'READY' : '0' }
			];
			var proWsBar = E('div', { 'class': 'mw-pro-ws-tabs', 'role': 'tablist' }, proWsDefs.map(function(ws) {
				return E('button', {
					'type': 'button',
					'role': 'tab',
					'class': 'mw-pro-ws-tab' + (proTab === ws.id ? ' is-active' : ''),
					'click': function() {
						proTab = ws.id;
						renderAll('pro');
					}
				}, [
					E('span', {}, ws.label),
					E('span', { 'class': 'mw-pro-ws-cnt' }, ws.cnt)
				]);
			}));

			function buildControlPane() {
				var fUplink = bindText(E('input', { 'type': 'text', 'value': proVals.uplink_dev, 'placeholder': 'pon0' }), 'uplink_dev');
				var fInterval = bindText(E('input', { 'type': 'number', 'min': '2', 'max': '300', 'value': proVals.probe_interval }), 'probe_interval');
				var fTelInt = bindText(E('input', { 'type': 'number', 'min': '1', 'max': '10', 'value': proVals.telemetry_interval }), 'telemetry_interval');
				var fTimeout = bindText(E('input', { 'type': 'number', 'min': '1', 'max': '30', 'value': proVals.probe_timeout }), 'probe_timeout');
				var fDown = bindText(E('input', { 'type': 'number', 'min': '1', 'max': '20', 'value': proVals.down_threshold }), 'down_threshold');
				var fUp = bindText(E('input', { 'type': 'number', 'min': '1', 'max': '20', 'value': proVals.up_threshold }), 'up_threshold');
				var fProxyMark = bindText(E('input', { 'type': 'text', 'value': proVals.proxy_outbound_mark, 'placeholder': '0x19a2 / 6666 (optional)' }), 'proxy_outbound_mark');
				var routeSvcs = (cfg.services || []).filter(function(s) {
					return s.enabled && mw.isRouteMode(s.mode) && s.defaultroute !== false;
				});
				var proxyTgtOpts = [ E('option', { 'value': '', 'selected': !proVals.proxy_outbound_target ? 'selected' : null }, _('Follow Main Table (Default)')) ];
				routeSvcs.forEach(function(s) {
					proxyTgtOpts.push(E('option', { 'value': s.id, 'selected': proVals.proxy_outbound_target === s.id ? 'selected' : null }, s.name || s.id));
				});
				var fProxyTgt = bindText(E('select', {}, proxyTgtOpts), 'proxy_outbound_target');

				var etaSlot = E('div', { 'class': 'mw-alert is-info', 'style': 'margin-bottom:12px;font-family:var(--mw-mono);font-size:12px' });
				function updateEta() {
					var iv = Number(fInterval.value) || 5;
					var to = Number(fTimeout.value) || 2;
					var dn = Number(fDown.value) || 3;
					var up = Number(fUp.value) || 2;
					etaSlot.textContent = _('Computed Timers · Check every %ds (timeout %ds) · Failover after ~%ds (%d misses) · Failback after ~%ds (%d hits)')
						.format(iv, to, iv * dn, dn, iv * up, up);
				}
				[ fInterval, fTimeout, fDown, fUp ].forEach(function(el) { el.addEventListener('input', updateEta); });
				updateEta();

				return E('div', {}, [
					E('div', { 'class': 'mw-card' }, [
						E('div', { 'class': 'mw-card-head' }, [
							E('h3', { 'class': 'mw-card-title' }, _('Orchestrator, Telemetry & Transparent Proxy Parameters')),
							E('button', { 'class': 'btn cbi-button cbi-button-positive', 'click': saveAllPro }, _('Save Settings'))
						]),
						etaSlot,
						E('div', { 'class': 'mw-form-grid' }, [
							E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Optical Uplink Device')), fUplink ]),
							E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Probe Interval (seconds)')), fInterval ]),
							E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Dashboard Telemetry Interval (seconds)')), fTelInt ]),
							E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Probe Timeout (seconds)')), fTimeout ]),
							E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Offline Failure Threshold')), fDown ]),
							E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Recovery Success Threshold')), fUp ]),
							E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Proxy Outbound Fwmark (Optional Pin)')), fProxyMark ]),
							E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Proxy Outbound Target WAN')), fProxyTgt ])
						]),
						mw.buildBitmaskBar(st),
						E('div', { 'class': 'mw-eng-list' }, [
							buildEngToggle('MASTER', 'good', _('Enable Multi-WAN & Service Orchestrator'),
								_('Master control-plane switch for trackd health daemon, policy routing tables 120–149, and inet airoha_mwan.'), 'enabled'),
							buildEngToggle('PROXY', 'info', _('Transparent Proxy Zero-Conflict Mode'),
								_('Run hook at mangle+5, skip lower-16-bit proxy marks, TUN interfaces, and Fake-IP 198.18.0.0/15.'), 'proxy_compat'),
							buildEngToggle('FW4', 'info', _('Auto-Enlist Managed WANs into Firewall WAN Zone'),
								_('Automatically bind mwan_* interfaces into firewall wan zone on apply.'), 'manage_firewall'),
							buildEngToggle('ASIC', 'good', _('Evict Failed WAN Conntrack & FE Hardware Flows'),
								_('Flush dead conntrack and AN7581 FE hardware flowtable entries during fake-up failover to prevent blackholes.'), 'flush_hw_on_failover'),
							buildEngToggle('FAILBACK', 'info', _('Automatically Switch Back on Primary WAN Recovery'),
								_('Preempt lower-priority standby links once primary WAN passes recovery threshold.'), 'recover_failback'),
							buildEngToggle('DANGER', 'danger', _('Allow Binding All Physical LAN Ports Away from br-lan'),
								_('Dangerous override: disables anti-lockout guard and may lock out WebUI if misconfigured.'), 'allow_lan_lockout')
						])
					])
				]);
			}

			function buildAiPane() {
				var fLearnIgnore = bindText(E('textarea', {
					'style': 'min-height:84px;font-family:var(--mw-mono);font-size:12px',
					'placeholder': 'example.com\n1.2.3.4\n120.55.10.0/24'
				}, proVals.learn_ignore), 'learn_ignore');

				return E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, _('Autonomous Self-Learning & 1D-TCN Congestion Forecaster')),
						E('div', { 'class': 'mw-actions' }, [
							E('button', {
								'class': 'btn cbi-button',
								'click': function() {
									mw.callClearLearned().then(function() {
										ui.addNotification(null, E('p', _('Cleared all autonomous learned sets.')), 'info');
									});
								}
							}, _('Clear Learned')),
							E('button', {
								'class': 'btn cbi-button',
								'click': function() {
									mw.callResetTcn().then(function() {
										ui.addNotification(null, E('p', _('Reset 1D-TCN weights to pretrained base.')), 'info');
									});
								}
							}, _('Reset 1D-TCN')),
							E('button', { 'class': 'btn cbi-button cbi-button-positive', 'click': saveAllPro }, _('Save Settings'))
						])
					]),
					E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:12px' },
						_('All autonomous decisions use bounded TTL nftables dynamic sets and are strictly subordinate to your explicit Policy Steering rules (human-in-the-loop override).')),
					E('div', { 'class': 'mw-eng-list', 'style': 'margin-bottom:12px' }, [
						buildEngToggle('MASTER', 'good', _('Enable Autonomous Self-Learning Engine (Master Switch)'),
							_('Controls L1 DPI backfill, L2 elephant P2P promotion, and L3 1D-TCN forecasting.'), 'learn_enabled'),
						buildEngToggle('L1', 'info', _('DPI Incremental DoH/SNI Backfill & Shared CDN IP Collision Guard'),
							_('Bans /24 promotion and shrinks TTL to 60s when a single IP serves multiple distinct root domains.'), 'learn_dpi_backfill'),
						buildEngToggle('L1', 'info', _('Auto-Promote Clean Non-CDN /24 Subnets'),
							_('Promotes clean /24 clusters (>=3 distinct nodes in 10m) to a 6h TTL dynamic set.'), 'learn_slash24_promote'),
						buildEngToggle('L2', 'warn', _('Elephant Multi-Thread Download Auto-Aggregation'),
							_('Promotes >=4 parallel flows & >=2 MiB into the P2P aggregation pool (Finance/Banking excluded).'), 'learn_elephant_p2p'),
						buildEngToggle('L3', 'accent', _('Pure-C11 Pretrained 1D-TCN 6s Congestion Forecaster'),
							_('362 params (1.4 KB), CBF safety shield [0.25x–1.50x], 10% deadband, and rolling MAE circuit breaker.'), 'learn_tcn_enabled'),
						buildEngToggle('L3', 'accent', _('Idle-Time L2-Anchored Self-Supervised Fine-Tuning'),
							_('Runs only when 1m CPU load < 0.35 using a RAM-only ring buffer (zero flash wear).'), 'learn_tcn_finetune'),
						buildEngToggle('L3', 'warn', _('Active Low-Budget Hot-/24 RTT WAN Affinity Probing'),
							_('<=3 probes/min; promotes winning WAN on >15ms advantage across 2 consecutive wins (24h TTL).'), 'learn_affinity_probe')
					]),
					E('div', { 'class': 'mw-field' }, [
						E('label', {}, _('Self-Learning Exclusion List (domains, IPs or /24 CIDRs, one per line)') + ' (' + igLines.length + ')'),
						fLearnIgnore
					])
				]);
			}

			function buildAutopilotPane() {
				var fApMode = bindText(E('select', {}, [
					E('option', { 'value': 'auto', 'selected': proVals.autopilot_mode !== 'suggest' ? 'selected' : null }, _('Auto-Classify & Steer Winners (Recommended)')),
					E('option', { 'value': 'suggest', 'selected': proVals.autopilot_mode === 'suggest' ? 'selected' : null }, _('Trial & Recommend Only (Manual Promote / Export)'))
				]), 'autopilot_mode');
				var fApHours = bindText(E('input', { 'type': 'number', 'min': '0', 'max': '720', 'value': proVals.autopilot_trial_hours }), 'autopilot_trial_hours');
				var fApSamples = bindText(E('input', { 'type': 'number', 'min': '2', 'max': '50', 'value': proVals.autopilot_min_samples }), 'autopilot_min_samples');
				var fApAdv = bindText(E('input', { 'type': 'number', 'min': '5', 'max': '200', 'value': proVals.autopilot_min_adv_ms }), 'autopilot_min_adv_ms');
				var fApBudget = bindText(E('input', { 'type': 'number', 'min': '1', 'max': '10', 'value': proVals.autopilot_probe_budget }), 'autopilot_probe_budget');
				var fApMax = bindText(E('input', { 'type': 'number', 'min': '4', 'max': '64', 'value': proVals.autopilot_max_rules }), 'autopilot_max_rules');

				return E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, _('Auto-Pilot Smart Trial & Auto-Classification Tuning')),
						E('div', { 'class': 'mw-actions' }, [
							E('button', {
								'class': 'btn cbi-button cbi-button-positive',
								'click': function() {
									mw.callSaveGlobal({
										autopilot_enabled: proVals.autopilot_enabled ? '1' : '0',
										autopilot_mode: proVals.autopilot_mode || 'auto',
										autopilot_trial_hours: String(proVals.autopilot_trial_hours || '').trim() || '72',
										autopilot_min_samples: String(proVals.autopilot_min_samples || '').trim() || '6',
										autopilot_min_adv_ms: String(proVals.autopilot_min_adv_ms || '').trim() || '15',
										autopilot_probe_budget: String(proVals.autopilot_probe_budget || '').trim() || '3',
										autopilot_max_rules: String(proVals.autopilot_max_rules || '').trim() || '32'
									}).then(function() {
										ui.addNotification(null, E('p', _('Auto-Pilot settings saved.')), 'info');
										reload();
									});
								}
							}, _('Save Auto-Pilot')),
							E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openExportModal('autopilot', 'json'); } }, _('Export Auto-Pilot Rules')),
							E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openImportModal(reload); } }, _('Import Fine-Tuned JSON')),
							E('button', {
								'class': 'btn cbi-button cbi-button-negative',
								'click': function() {
									mw.callResetAutopilot().then(function() {
										ui.addNotification(null, E('p', _('Reset Auto-Pilot trial history.')), 'info');
										reload();
									});
								}
							}, _('Reset Trial'))
						])
					]),
					E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:12px' },
						_('Configure multi-WAN TCP handshake trial parameters, minimum samples, latency advantage threshold, and max managed rules. Turning off Auto-Pilot stops live Tier-3a steering immediately while preserving /etc/airoha-multiwan/autopilot.json for export and manual fine-tuning.')),
					E('div', { 'class': 'mw-eng-list', 'style': 'margin-bottom:12px' }, [
						buildEngToggle('TIER 3a', 'good', _('Enable Auto-Pilot Smart Trial & Auto-Classification'),
							_('Runs low-budget TCP handshake trials across routed WANs and automatically populates Tier-3a steering sets.'), 'autopilot_enabled')
					]),
					E('div', { 'class': 'mw-form-grid' }, [
						E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Classification Action Mode')), fApMode ]),
						E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Trial Window Hours (0 = Continuous)')), fApHours ]),
						E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Min Samples Per WAN')), fApSamples ]),
						E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Min Latency Advantage (ms)')), fApAdv ]),
						E('div', { 'class': 'mw-field' }, [ E('label', {}, _('TCP Probe Budget (targets/min)')), fApBudget ]),
						E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Max Auto-Classified Items')), fApMax ])
					])
				]);
			}

			function buildSnapshotPane() {
				var rawJson = JSON.stringify(g, null, 2);
				return E('div', { 'class': 'mw-pro-split-eq' }, [
					E('div', { 'class': 'mw-card', 'style': 'margin-bottom:0' }, [
						E('div', { 'class': 'mw-card-head' }, [
							E('h3', { 'class': 'mw-card-title' }, _('Snapshot Backup & Safe Rollback')),
							mw.badge(st && st.has_snapshot ? _('Snapshot Ready') : _('No Snapshot Yet'), st && st.has_snapshot ? 'good' : '')
						]),
						E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:14px' },
							_('Before applying changes, your original br-lan port list and firewall wan zone members are snapshotted to /etc/airoha-multiwan/snapshot.json. Rolling back disables the orchestrator, deletes only mwan_* managed sections, and restores your original LAN ports.')),
						E('div', { 'class': 'mw-actions' }, [
							E('button', { 'class': 'btn cbi-button', 'click': function() { mw.showPreviewModal(); } }, _('Preview Topology')),
							E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openExportModal('full', 'json'); } }, _('Export Config')),
							E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openImportModal(reload); } }, _('Import Config')),
							E('button', { 'class': 'btn cbi-button cbi-button-negative', 'click': openRollbackModal }, _('Rollback & Clean Managed Sections'))
						])
					]),
					E('div', { 'class': 'mw-card', 'style': 'margin-bottom:0' }, [
						E('div', { 'class': 'mw-card-head' }, [
							E('h3', { 'class': 'mw-card-title' }, _('Effective Global UCI State'))
						]),
						E('div', { 'class': 'mw-term' }, [
							E('div', { 'class': 'mw-term-head' }, [
								E('span', {}, '$ uci show airoha_multiwan.global (normalized)'),
								mw.buildCopyButton(rawJson, _('Copy JSON'))
							]),
							E('pre', { 'class': 'mw-code', 'style': 'max-height:300px' }, rawJson)
						])
					])
				]);
			}

			rootSlot.appendChild(E('div', { 'class': 'mw-header is-tiered' }, [
				E('div', { 'class': 'mw-header-top' }, [
					E('div', { 'class': 'mw-header-title' }, [
						E('div', { 'class': 'mw-eyebrow' }, _('Pro Mode · Safety, AI Engine & Failover Tuning')),
						E('h2', {}, _('Probe Parameters & Safe Rollback')),
						E('p', { 'class': 'mw-subtitle' },
							_('Tune active failover thresholds, hardware flow eviction, 1D-TCN self-learning, Auto-Pilot trial budgets, and snapshot recovery.'))
					]),
					E('div', { 'class': 'mw-header-pin' }, [ mw.buildModeToggle('pro', renderAll) ])
				]),
				E('div', { 'class': 'mw-header-bar' }, [
					E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openExportModal('full', 'json'); } }, _('Export Config')),
						E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openImportModal(reload); } }, _('Import'))
					]),
					E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button cbi-button-positive', 'click': saveAllPro }, _('Save Settings')),
						E('button', { 'class': 'btn cbi-button cbi-button-action', 'click': function() { mw.runApply(reload); } }, _('Apply Now'))
					])
				])
			]));
			rootSlot.appendChild(proNocStrip);
			rootSlot.appendChild(proWsBar);
			if (proTab === 'ai') {
				rootSlot.appendChild(buildAiPane());
			} else if (proTab === 'autopilot') {
				rootSlot.appendChild(buildAutopilotPane());
			} else if (proTab === 'snapshot') {
				rootSlot.appendChild(buildSnapshotPane());
			} else {
				rootSlot.appendChild(buildControlPane());
			}
		}

		renderAll(curMode);
		return rootSlot;
	}
});
