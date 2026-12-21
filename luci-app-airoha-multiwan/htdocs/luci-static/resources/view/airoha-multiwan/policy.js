// SPDX-License-Identifier: GPL-2.0-or-later
'use strict';
'require view';
'require ui';
'require airoha-multiwan.common as mw';

return view.extend({
	handleSaveApply: null,
	handleSave: null,
	handleReset: null,

	load: function() {
		mw.ensureCss();
		return Promise.all([ mw.callStatus(), mw.callAutopilotStatus() ]);
	},

	sceneSvg: function(kind) {
		var ns = 'http://www.w3.org/2000/svg';
		var paths = {
			smart_agg: 'M4 7h6l3 5-3 5H4M13 12h7M17 9l3 3-3 3',
			isp_direct: 'M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18zM3.6 9h16.8M3.6 15h16.8M12 3c2.5 2.7 3.8 5.8 3.8 9s-1.3 6.3-3.8 9c-2.5-2.7-3.8-5.8-3.8-9s1.3-6.3 3.8-9z',
			gaming_lowlat: 'M13 2L4 14h7l-1 8 9-12h-7l1-8z',
			active_standby: 'M12 3l7 3v5c0 4.5-3 8.2-7 9.8C8 19.2 5 15.5 5 11V6l7-3zm-2.5 9.2l2 2 3.8-4.2',
			overflow_auto: 'M4 17h4v-5H4v5zm6 0h4V9h-4v8zm6 0h4V5h-4v12z'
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
		p.setAttribute('d', paths[kind] || paths.smart_agg);
		svg.appendChild(p);
		return svg;
	},

	openSimpleRuleModal: function(existing, routeSvcs, pools, appCatalog, onSaved) {
		var isEdit = !!existing;
		var r = existing || {
			id: '',
			enabled: true,
			name: '',
			family: 'both',
			src_ip: '',
			proto: 'any',
			dst_port: '',
			match_app_cat: [],
			match_apps: [],
			match_domains: [],
			match_isp: '',
			split_dns: true,
			dom_timeout: 1800,
			target: routeSvcs.length ? routeSvcs[0].id : '',
			sticky: true,
			on_offline: 'fallback'
		};

		var fName = E('input', { 'type': 'text', 'value': r.name || '', 'placeholder': _('e.g. Work Laptop or Gaming -> Telecom') });
		var fSrcIp = E('input', { 'type': 'text', 'value': r.src_ip || '', 'placeholder': _('Optional: LAN device IP (e.g. 192.168.2.50)') });
		var fDomains = E('textarea', { 'style': 'min-height:60px', 'placeholder': _('Optional: one domain per line, e.g. bilibili.com, steampowered.com') }, (r.match_domains || []).join('\n'));
		var fIsp = E('select', {}, [
			E('option', { 'value': '', 'selected': !r.match_isp ? 'selected' : null }, _('None')),
			E('option', { 'value': 'ct', 'selected': r.match_isp === 'ct' ? 'selected' : null }, _('China Telecom (CT)')),
			E('option', { 'value': 'cu', 'selected': r.match_isp === 'cu' ? 'selected' : null }, _('China Unicom (CU)')),
			E('option', { 'value': 'cm', 'selected': r.match_isp === 'cm' ? 'selected' : null }, _('China Mobile (CMCC)')),
			E('option', { 'value': 'cernet', 'selected': r.match_isp === 'cernet' ? 'selected' : null }, _('CERNET')),
			E('option', { 'value': 'cn', 'selected': r.match_isp === 'cn' ? 'selected' : null }, _('Mainland China (CN)'))
		]);

		var tgtOpts = [];
		routeSvcs.filter(function(s) { return s.defaultroute !== false; }).forEach(function(s) {
			tgtOpts.push(E('option', { 'value': s.id, 'selected': r.target === s.id ? 'selected' : null }, _('WAN:') + ' ' + (s.name || s.id)));
		});
		pools.forEach(function(p) {
			tgtOpts.push(E('option', { 'value': 'pool:' + p.id, 'selected': r.target === ('pool:' + p.id) ? 'selected' : null }, _('Pool:') + ' ' + (p.name || p.id)));
		});
		var fTarget = E('select', {}, tgtOpts);
		var fOnOffline = E('select', {}, [
			E('option', { 'value': 'fallback', 'selected': r.on_offline !== 'reject' ? 'selected' : null }, _('Switch to backup WAN smoothly (Recommended)')),
			E('option', { 'value': 'reject', 'selected': r.on_offline === 'reject' ? 'selected' : null }, _('Strict No-Leak (Block traffic if line is offline)'))
		]);
		var fSplitDns = E('input', { 'type': 'checkbox', 'checked': r.split_dns !== false ? 'checked' : null });
		var fDport = E('input', { 'type': 'text', 'value': r.dst_port || '', 'placeholder': '80,443' });

		var cats = (appCatalog && appCatalog.categories) || [];
		var allApps = (appCatalog && appCatalog.apps) || [];
		var selCats = {};
		(r.match_app_cat || []).forEach(function(c) { selCats[c] = true; });
		var selApps = {};
		(r.match_apps || []).forEach(function(a) { selApps[a] = true; });

		var catPills = E('div', { 'class': 'mw-pill-list' }, cats.map(function(c) {
			var chk = E('input', { 'type': 'checkbox', 'checked': selCats[c.id] ? 'checked' : null });
			chk.addEventListener('change', function() {
				if (chk.checked) selCats[c.id] = true; else delete selCats[c.id];
			});
			return E('label', { 'class': 'mw-pill' }, [ chk, E('span', {}, c.name || c.id) ]);
		}));

		var fSearch = E('input', { 'type': 'text', 'placeholder': _('Search 378 apps (e.g. WeChat, Bilibili, Steam, Honor of Kings)...') });
		var appGrid = E('div', { 'class': 'mw-app-list', 'style': 'max-height:140px' });
		function drawApps() {
			var q = (fSearch.value || '').trim().toLowerCase();
			appGrid.innerHTML = '';
			allApps.filter(function(a) {
				if (!q) return !!selApps[a.id];
				return (a.name || '').toLowerCase().indexOf(q) >= 0 || (a.id || '').toLowerCase().indexOf(q) >= 0;
			}).slice(0, 60).forEach(function(a) {
				var chk = E('input', { 'type': 'checkbox', 'checked': selApps[a.id] ? 'checked' : null });
				chk.addEventListener('change', function() {
					if (chk.checked) selApps[a.id] = true; else delete selApps[a.id];
				});
				appGrid.appendChild(E('label', { 'class': 'mw-app-item' }, [ chk, E('span', { 'class': 'mw-app-name' }, a.name || a.id) ]));
			});
			if (!appGrid.childNodes.length) {
				appGrid.appendChild(E('div', { 'class': 'mw-kpi-sub', 'style': 'padding:6px;margin:0' },
					q ? _('No matching app found.') : _('Type an app name above to pick individual apps, or select category pills above.')));
			}
		}
		fSearch.addEventListener('input', drawApps);
		drawApps();

		ui.showModal(isEdit ? _('Edit Traffic Rule') : _('Quick Add Traffic Rule'), [
			E('div', { 'class': 'rtlmw' }, [
				E('div', { 'class': 'mw-form-grid' }, [
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('1. Rule Name')), fName ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('2. Route Via Broadband Line')), fTarget ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('3. If Selected Line Goes Offline')), fOnOffline ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Optional: Specific LAN Device IP')), fSrcIp ])
				]),
				cats.length ? E('div', { 'class': 'mw-field', 'style': 'margin-bottom:8px' }, [
					E('label', {}, _('Match App Categories (Optional)')),
					catPills
				]) : '',
				allApps.length ? E('div', { 'class': 'mw-field', 'style': 'margin-bottom:8px' }, [
					E('label', {}, _('Match Specific Apps')),
					fSearch,
					E('div', { 'style': 'margin-top:6px' }, appGrid)
				]) : '',
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Match Website Domains (Optional)')), fDomains ]),
				E('details', { 'class': 'mw-adv-details' }, [
					E('summary', {}, _('Advanced Match Options (ISP, Ports, Split DNS)')),
					E('div', { 'class': 'mw-form-grid', 'style': 'margin-top:10px;margin-bottom:0' }, [
						E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Destination ISP Network')), fIsp ]),
						E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Destination Ports (TCP/UDP)')), fDport ]),
						E('div', { 'class': 'mw-field', 'style': 'display:flex;align-items:flex-end' }, [
							E('label', { 'class': 'mw-check' }, [ fSplitDns, _('Per-WAN Split DNS (Prevents Shared CDN Collision)') ])
						])
					])
				]),
				E('div', { 'class': 'right', 'style': 'margin-top:14px;display:flex;gap:8px;justify-content:flex-end' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							var rid = isEdit ? r.id : ('user_' + String(Date.now() % 1000000));
							var doms = fDomains.value.split(/[\s,]+/).map(function(x) { return x.trim(); }).filter(Boolean);
							mw.callSaveRule({
								id: rid,
								enabled: '1',
								name: fName.value.trim() || rid,
								family: fIsp.value ? 'ipv4' : 'both',
								src_ip: fSrcIp.value.trim(),
								proto: fDport.value.trim() ? 'tcpudp' : 'any',
								dst_port: fDport.value.trim(),
								match_isp: fIsp.value,
								match_app_cat: Object.keys(selCats),
								match_apps: Object.keys(selApps),
								match_domains: doms,
								split_dns: fSplitDns.checked ? '1' : '0',
								dom_timeout: '1800',
								target: fTarget.value,
								sticky: '1',
								on_offline: fOnOffline.value
							}).then(function(res) {
								if (!res || !res.ok) {
									ui.addNotification(null, E('p', (res && res.error) || _('Save failed')), 'error');
									return;
								}
								ui.hideModal();
								if (onSaved)
									onSaved(true);
							});
						}
					}, _('Save Rule'))
				])
			])
		]);
	},

	openPoolModal: function(existing, routeSvcs, onSaved) {
		var isEdit = !!existing;
		var p = existing || {
			id: '',
			enabled: true,
			name: '',
			policy: 'src_dst_sticky',
			members: [],
			fallback: 'default',
			sticky_timeout: 600,
			overflow_pct: 80,
			overflow_dir: 'any',
			latency_hysteresis_ms: 5
		};
		var effPol = (p.policy === 'balanced') ? 'per_conn' : (p.policy || 'src_dst_sticky');

		var fId = E('input', { 'type': 'text', 'value': p.id || '', 'placeholder': 'main_pool', 'disabled': isEdit ? 'disabled' : null });
		var fName = E('input', { 'type': 'text', 'value': p.name || '', 'placeholder': _('Primary Balanced Pool') });
		var fEnabled = E('input', { 'type': 'checkbox', 'checked': p.enabled !== false ? 'checked' : null });
		var fPolicy = E('select', {}, [
			E('option', { 'value': 'src_dst_sticky', 'selected': effPol === 'src_dst_sticky' ? 'selected' : null }, _('Smart Session Persistence (Src+Dst IP) — Recommended')),
			E('option', { 'value': 'src_sticky', 'selected': effPol === 'src_sticky' ? 'selected' : null }, _('Smart Session Persistence (Src IP)')),
			E('option', { 'value': 'pcc_src_dst', 'selected': effPol === 'pcc_src_dst' ? 'selected' : null }, _('PCC Stateless Hash (Src+Dst IP)')),
			E('option', { 'value': 'per_conn', 'selected': effPol === 'per_conn' ? 'selected' : null }, _('Per-Connection Weighted (P2P Aggregation)')),
			E('option', { 'value': 'overflow', 'selected': effPol === 'overflow' ? 'selected' : null }, _('Bandwidth Overflow (Primary-First)')),
			E('option', { 'value': 'lowest_latency', 'selected': effPol === 'lowest_latency' ? 'selected' : null }, _('Lowest Latency First')),
			E('option', { 'value': 'failover', 'selected': effPol === 'failover' ? 'selected' : null }, _('Failover (Priority Active-Standby)'))
		]);
		var fFallback = E('select', {}, [
			E('option', { 'value': 'default', 'selected': (p.fallback || 'default') === 'default' ? 'selected' : null }, _('Fall back to main routing table')),
			E('option', { 'value': 'unreachable', 'selected': p.fallback === 'unreachable' ? 'selected' : null }, _('Reject traffic when all members offline'))
		]);
		var fStickyTmo = E('input', { 'type': 'number', 'min': '30', 'max': '86400', 'value': String(p.sticky_timeout || 600) });
		var fOverflowPct = E('input', { 'type': 'number', 'min': '30', 'max': '98', 'value': String(p.overflow_pct || 80) });
		var fOverflowDir = E('select', {}, [
			E('option', { 'value': 'any', 'selected': (p.overflow_dir || 'any') === 'any' ? 'selected' : null }, _('Either Downlink or Uplink')),
			E('option', { 'value': 'rx', 'selected': p.overflow_dir === 'rx' ? 'selected' : null }, _('Downlink (RX) Only')),
			E('option', { 'value': 'tx', 'selected': p.overflow_dir === 'tx' ? 'selected' : null }, _('Uplink (TX) Only'))
		]);
		var fLatHyst = E('input', { 'type': 'number', 'min': '1', 'max': '500', 'value': String(p.latency_hysteresis_ms || 5) });

		var stickyBox = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Session Persistence Timeout (s)')), fStickyTmo ]);
		var ovPctBox = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Overflow Trigger Utilization (%)')), fOverflowPct ]);
		var ovDirBox = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Overflow Direction')), fOverflowDir ]);
		var latHystBox = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Latency Hysteresis (ms)')), fLatHyst ]);

		var modeHint = E('div', { 'class': 'mw-alert is-info', 'style': 'margin-bottom:10px' });
		function syncModeVis() {
			var v = fPolicy.value;
			stickyBox.style.display = (v === 'src_dst_sticky' || v === 'src_sticky') ? '' : 'none';
			ovPctBox.style.display = (v === 'overflow') ? '' : 'none';
			ovDirBox.style.display = (v === 'overflow') ? '' : 'none';
			latHystBox.style.display = (v === 'lowest_latency') ? '' : 'none';
			if (v === 'src_dst_sticky')
				modeHint.textContent = _('Pins each (Client IP -> Target IP) to one WAN with sliding timeout renewal (no login/banking drops), while spreading distinct servers & P2P peers across all WANs with zero global rehash on failover.');
			else if (v === 'src_sticky')
				modeHint.textContent = _('Pins all traffic from a LAN client IP to one WAN for maximum stability (ideal for offices and sensitive sessions).');
			else if (v === 'pcc_src_dst')
				modeHint.textContent = _('RouterOS-style stateless jhash(src_ip, dst_ip): zero memory footprint for ultra-high concurrency.');
			else if (v === 'per_conn')
				modeHint.textContent = _('Weighted round-robin per new connection: maximizes multi-WAN bandwidth aggregation for P2P, BT/PT, and multi-thread downloads.');
			else if (v === 'overflow')
				modeHint.textContent = _('Uses the lowest-priority primary WAN until utilization reaches the threshold, then smoothly spills new flows to secondary WANs.');
			else if (v === 'lowest_latency')
				modeHint.textContent = _('Continuously steers traffic to the healthy WAN with the lowest EWMA latency (with hysteresis anti-flapping).');
			else
				modeHint.textContent = _('Active-standby failover strictly ordered by priority (lowest priority number wins).');
		}
		fPolicy.addEventListener('change', syncModeVis);
		syncModeVis();

		/* Visual member table editor (replaces raw service:prio:weight textarea) */
		var existingMem = {};
		(p.members || []).forEach(function(ms) {
			var parts = String(ms).split(':');
			if (parts[0]) {
				existingMem[parts[0]] = {
					priority: parseInt(parts[1], 10) || 10,
					weight: parseInt(parts[2], 10) || 1
				};
			}
		});

		var memberCtrls = [];
		function updatePctLabels() {
			var total = 0;
			memberCtrls.forEach(function(c) {
				if (c.chk.checked)
					total += Math.max(1, parseInt(c.w.value, 10) || 1);
			});
			memberCtrls.forEach(function(c) {
				if (!c.chk.checked) {
					c.pct.textContent = '-';
				} else {
					var wv = Math.max(1, parseInt(c.w.value, 10) || 1);
					c.pct.textContent = total > 0 ? (Math.round((wv * 100) / total) + '%') : '-';
				}
			});
		}

		var memRows = routeSvcs.filter(function(s) { return s.defaultroute !== false; }).map(function(s) {
			var inPool = existingMem[s.id] || (!isEdit && s.enabled ? { priority: s.priority || 10, weight: s.weight || 1 } : null);
			var chk = E('input', { 'type': 'checkbox', 'checked': inPool ? 'checked' : null });
			var fPrio = E('input', { 'type': 'number', 'min': '1', 'max': '1000', 'value': String(inPool ? inPool.priority : (s.priority || 10)) });
			var fW = E('input', { 'type': 'number', 'min': '1', 'max': '100', 'value': String(inPool ? inPool.weight : (s.weight || 1)) });
			var pctSpan = E('span', { 'class': 'mw-mono' }, '-');
			chk.addEventListener('change', updatePctLabels);
			fW.addEventListener('input', updatePctLabels);
			memberCtrls.push({ id: s.id, chk: chk, prio: fPrio, w: fW, pct: pctSpan });
			return E('tr', {}, [
				E('td', {}, E('label', { 'class': 'mw-check' }, [ chk, E('strong', {}, s.name || s.id) ])),
				E('td', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted)' }, s.id + (s.down_mbps ? (' · ' + s.down_mbps + 'M') : '')),
				E('td', {}, fPrio),
				E('td', {}, fW),
				E('td', {}, pctSpan)
			]);
		});
		updatePctLabels();

		var memberSection = memRows.length ? E('div', { 'class': 'mw-field', 'style': 'margin-top:8px' }, [
			E('label', {}, _('Pool WAN Members, Priority & Weight Ratio')),
			E('table', { 'class': 'mw-member-table' }, [
				E('thead', {}, E('tr', {}, [
					E('th', {}, _('WAN Service')),
					E('th', {}, _('ID / Speed')),
					E('th', {}, _('Priority')),
					E('th', {}, _('Weight')),
					E('th', {}, _('Share'))
				])),
				E('tbody', {}, memRows)
			])
		]) : E('div', { 'class': 'mw-alert is-warn' }, _('No routed WAN services with Default Route enabled found. Add WAN services first.'));

		ui.showModal(isEdit ? _('Edit Multi-WAN Pool') : _('Add Multi-WAN Pool'), [
			E('div', { 'class': 'rtlmw' }, [
				E('div', { 'class': 'mw-form-grid' }, [
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Pool ID')), fId ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Display Name')), fName ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Pool Mode')), fPolicy ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('All-Offline Fallback')), fFallback ]),
					stickyBox,
					ovPctBox,
					ovDirBox,
					latHystBox,
					E('div', { 'class': 'mw-field', 'style': 'display:flex;align-items:flex-end' }, [
						E('label', { 'class': 'mw-check' }, [ fEnabled, _('Enabled') ])
					])
				]),
				modeHint,
				memberSection,
				E('div', { 'class': 'right', 'style': 'margin-top:14px;display:flex;gap:8px;justify-content:flex-end' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							var mems = [];
							memberCtrls.forEach(function(c) {
								if (c.chk.checked)
									mems.push(c.id + ':' + (parseInt(c.prio.value, 10) || 10) + ':' + (parseInt(c.w.value, 10) || 1));
							});
							if (!mems.length) {
								ui.addNotification(null, E('p', _('Select at least one WAN member for this pool.')), 'error');
								return;
							}
							mw.callSavePool({
								id: fId.value.trim(),
								enabled: fEnabled.checked ? '1' : '0',
								name: fName.value.trim() || fId.value.trim(),
								policy: fPolicy.value,
								fallback: fFallback.value,
								sticky_timeout: fStickyTmo.value.trim() || '600',
								overflow_pct: fOverflowPct.value.trim() || '80',
								overflow_dir: fOverflowDir.value,
								latency_hysteresis_ms: fLatHyst.value.trim() || '5',
								members: mems
							}).then(function(r) {
								if (!r || !r.ok) {
									ui.addNotification(null, E('p', (r && r.error) || _('Save failed')), 'error');
									return;
								}
								ui.hideModal();
								if (onSaved)
									onSaved();
							});
						}
					}, _('Save Pool'))
				])
			])
		]);
	},

	openRuleModal: function(existing, routeSvcs, pools, ipsets, presentPorts, wanUplinkPorts, appCatalog, ispDb, onSaved) {
		var isEdit = !!existing;
		var r = existing || {
			id: '',
			enabled: true,
			name: '',
			family: 'ipv4',
			in_port: '',
			src_ip: '',
			src_mac: '',
			proto: 'any',
			dst_port: '',
			dst_ip: '',
			dst_ipset: '',
			match_isp: '',
			match_app_cat: [],
			match_apps: [],
			match_domains: [],
			split_dns: true,
			dom_timeout: 1800,
			match_p2p: false,
			target: routeSvcs.length ? routeSvcs[0].id : '',
			sticky: true,
			on_offline: 'fallback'
		};

		var fId = E('input', { 'type': 'text', 'value': r.id || '', 'placeholder': 'r_game', 'disabled': isEdit ? 'disabled' : null });
		var fName = E('input', { 'type': 'text', 'value': r.name || '', 'placeholder': _('Bilibili / Game to Line 1') });
		var fEnabled = E('input', { 'type': 'checkbox', 'checked': r.enabled !== false ? 'checked' : null });
		var fSticky = E('input', { 'type': 'checkbox', 'checked': r.sticky !== false ? 'checked' : null });
		var fMatchP2p = E('input', { 'type': 'checkbox', 'checked': r.match_p2p ? 'checked' : null });
		var fSplitDns = E('input', { 'type': 'checkbox', 'checked': r.split_dns !== false ? 'checked' : null });
		var fDomTimeout = E('input', { 'type': 'number', 'min': '60', 'max': '86400', 'value': String(r.dom_timeout || 1800) });
		var fFamily = E('select', {}, [
			E('option', { 'value': 'ipv4', 'selected': r.family === 'ipv4' ? 'selected' : null }, 'IPv4'),
			E('option', { 'value': 'ipv6', 'selected': r.family === 'ipv6' ? 'selected' : null }, 'IPv6'),
			E('option', { 'value': 'both', 'selected': r.family === 'both' ? 'selected' : null }, _('Dual-Stack (IPv4+IPv6)'))
		]);
		var wanSet = {};
		(wanUplinkPorts || []).forEach(function(p) { wanSet[p] = true; });
		var portOpts = [ E('option', { 'value': '', 'selected': !r.in_port ? 'selected' : null }, _('Any Port')) ];
		presentPorts.forEach(function(p) {
			if (wanSet[p] && r.in_port !== p)
				return;
			var label = wanSet[p] ? (p + ' (' + _('WAN Uplink') + ')') : p;
			portOpts.push(E('option', { 'value': p, 'selected': r.in_port === p ? 'selected' : null }, label));
		});
		var fInPort = E('select', {}, portOpts);
		var fSrcIp = E('input', { 'type': 'text', 'value': r.src_ip || '', 'placeholder': '192.168.1.50 or 192.168.1.0/24' });
		var fSrcMac = E('input', { 'type': 'text', 'value': r.src_mac || '', 'placeholder': 'aa:bb:cc:dd:ee:ff' });
		var fProto = E('select', {}, [
			E('option', { 'value': 'any', 'selected': (r.proto || 'any') === 'any' ? 'selected' : null }, _('Any')),
			E('option', { 'value': 'tcp', 'selected': r.proto === 'tcp' ? 'selected' : null }, 'TCP'),
			E('option', { 'value': 'udp', 'selected': r.proto === 'udp' ? 'selected' : null }, 'UDP'),
			E('option', { 'value': 'tcpudp', 'selected': r.proto === 'tcpudp' ? 'selected' : null }, 'TCP + UDP'),
			E('option', { 'value': 'icmp', 'selected': r.proto === 'icmp' ? 'selected' : null }, 'ICMP')
		]);
		var fDstPort = E('input', { 'type': 'text', 'value': r.dst_port || '', 'placeholder': '80, 443, 7000-8000' });
		var fDstIp = E('input', { 'type': 'text', 'value': r.dst_ip || '', 'placeholder': '1.1.1.0/24' });

		var ipsetOpts = [ E('option', { 'value': '', 'selected': !r.dst_ipset ? 'selected' : null }, _('None')) ];
		ipsets.forEach(function(is) {
			ipsetOpts.push(E('option', { 'value': is.id, 'selected': r.dst_ipset === is.id ? 'selected' : null }, is.name || is.id));
		});
		var fIpset = E('select', {}, ipsetOpts);

		var ispMap = {};
		(ispDb || []).forEach(function(it) { ispMap[it.id] = it; });
		var ispOpts = [ E('option', { 'value': '', 'selected': !r.match_isp ? 'selected' : null }, _('None')) ];
		['ct', 'cu', 'cm', 'cernet', 'cn'].forEach(function(id) {
			var info = ispMap[id];
			var cnt = info ? (' (' + info.count + ')') : '';
			ispOpts.push(E('option', { 'value': id, 'selected': r.match_isp === id ? 'selected' : null }, mw.ispLabel(id) + cnt));
		});
		var fMatchIsp = E('select', {}, ispOpts);

		var tgtOpts = [];
		routeSvcs.forEach(function(s) {
			tgtOpts.push(E('option', { 'value': s.id, 'selected': r.target === s.id ? 'selected' : null }, _('WAN:') + ' ' + (s.name || s.id)));
		});
		pools.forEach(function(p) {
			var pv = 'pool:' + p.id;
			tgtOpts.push(E('option', { 'value': pv, 'selected': r.target === pv ? 'selected' : null }, _('Pool:') + ' ' + (p.name || p.id)));
		});
		var fTarget = E('select', {}, tgtOpts);

		var fOnOffline = E('select', {}, [
			E('option', { 'value': 'fallback', 'selected': (r.on_offline || 'fallback') !== 'reject' ? 'selected' : null }, _('Fallback to next rule / default pool')),
			E('option', { 'value': 'reject', 'selected': r.on_offline === 'reject' ? 'selected' : null }, _('Strict Reject (Kill-Switch: never leak to other WAN)'))
		]);

		/* Stage 2: App Category chips + 378-App searchable multi-select picker + Custom Domains */
		var catList = (appCatalog && appCatalog.categories) || [];
		var appList = (appCatalog && appCatalog.apps) || [];
		var appById = {};
		appList.forEach(function(a) { appById[a.id] = a; });

		var selCats = {};
		(r.match_app_cat || []).forEach(function(c) { selCats[c] = true; });
		var selApps = {};
		(r.match_apps || []).forEach(function(a) { selApps[a] = true; });

		var catWrap = E('div', { 'class': 'mw-cat-grid' });
		function renderCatChips() {
			catWrap.innerHTML = '';
			catList.forEach(function(c) {
				var on = !!selCats[c.id];
				var chip = E('label', { 'class': 'mw-cat-chip' + (on ? ' is-on' : '') }, [
					E('input', {
						'type': 'checkbox',
						'style': 'margin:0',
						'checked': on ? 'checked' : null,
						'change': function(ev) {
							if (ev.target.checked)
								selCats[c.id] = true;
							else
								delete selCats[c.id];
							renderCatChips();
						}
					}),
					E('span', {}, c.name + ' (' + (c.count || 0) + ')')
				]);
				catWrap.appendChild(chip);
			});
		}
		renderCatChips();

		var fAppSearch = E('input', { 'type': 'text', 'placeholder': _('Search apps by name or domain (e.g. Steam, bilibili)...') });
		var fAppCatFilter = E('select', {}, [
			E('option', { 'value': '', 'selected': 'selected' }, _('All Categories') + ' (' + appList.length + ')')
		].concat(catList.map(function(c) {
			return E('option', { 'value': c.id }, c.name + ' (' + (c.count || 0) + ')');
		})));
		var selectedPills = E('div', { 'class': 'mw-pill-list' });
		var appGrid = E('div', { 'class': 'mw-app-list' });

		function renderSelectedPills() {
			selectedPills.innerHTML = '';
			var ids = Object.keys(selApps);
			if (!ids.length)
				return;
			ids.forEach(function(aid) {
				var a = appById[aid];
				var label = a ? a.name : aid;
				selectedPills.appendChild(E('span', { 'class': 'mw-chip' }, [
					E('span', {}, label),
					E('button', {
						'type': 'button',
						'title': _('Remove'),
						'click': function() {
							delete selApps[aid];
							renderSelectedPills();
							renderAppGrid();
						}
					}, '×')
				]));
			});
		}

		function renderAppGrid() {
			var q = (fAppSearch.value || '').trim().toLowerCase();
			var cf = fAppCatFilter.value;
			var matched = appList.filter(function(a) {
				if (cf && a.cat !== cf)
					return false;
				if (!q)
					return true;
				if ((a.name || '').toLowerCase().indexOf(q) >= 0)
					return true;
				if ((a.id || '').toLowerCase().indexOf(q) >= 0)
					return true;
				var doms = a.domains_preview || [];
				for (var i = 0; i < doms.length; i++) {
					if (doms[i].toLowerCase().indexOf(q) >= 0)
						return true;
				}
				return false;
			});
			appGrid.innerHTML = '';
			if (!matched.length) {
				appGrid.appendChild(E('div', { 'class': 'mw-empty', 'style': 'grid-column:1/-1;padding:10px' }, _('No matching applications.')));
				return;
			}
			matched.slice(0, 80).forEach(function(a) {
				var on = !!selApps[a.id];
				var metaTxt = a.dom_cnt ? (a.dom_cnt + 'd') : (a.port_cnt + 'p');
				appGrid.appendChild(E('label', {
					'class': 'mw-app-item',
					'title': a.name + (a.domains_preview && a.domains_preview.length ? (' · ' + a.domains_preview.join(', ')) : '')
				}, [
					E('input', {
						'type': 'checkbox',
						'style': 'margin:0',
						'checked': on ? 'checked' : null,
						'change': function(ev) {
							if (ev.target.checked)
								selApps[a.id] = true;
							else
								delete selApps[a.id];
							renderSelectedPills();
						}
					}),
					E('span', { 'class': 'mw-app-name' }, a.name),
					E('span', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted);font-size:10px;margin-left:auto' }, metaTxt)
				]));
			});
		}

		fAppSearch.addEventListener('input', renderAppGrid);
		fAppCatFilter.addEventListener('change', renderAppGrid);
		renderSelectedPills();
		renderAppGrid();

		var fMatchDomains = E('textarea', {
			'style': 'min-height:68px',
			'placeholder': 'bilibili.com\n*.iqiyi.com\npvp.qq.com'
		}, (r.match_domains || []).join('\n'));

		var appSecBox = E('div', { 'class': 'mw-sec-box' }, [
			E('div', { 'class': 'mw-sec-title' }, [
				E('span', {}, _('Application Signatures & Custom Domains (dnsmasq --nftset)')),
				mw.badge((appCatalog && appCatalog.app_count ? appCatalog.app_count : appList.length) + ' ' +
					(appCatalog && appCatalog.source_kind === 'qos_v2' ? _('apps (QoS v2)') : _('apps (Built-in)')), 'info')
			]),
			E('div', { 'class': 'mw-field', 'style': 'margin-bottom:8px' }, [
				E('label', {}, _('Quick-Select Whole App Categories')),
				catWrap
			]),
			E('div', { 'class': 'mw-field', 'style': 'margin-bottom:8px' }, [
				E('label', {}, _('Pick Specific Applications')),
				E('div', { 'class': 'mw-app-toolbar' }, [ fAppSearch, fAppCatFilter ]),
				selectedPills,
				appGrid
			]),
			E('div', { 'class': 'mw-field', 'style': 'margin-bottom:8px' }, [
				E('label', {}, _('Custom Domain Suffixes (one per line, matches subdomains automatically)')),
				fMatchDomains
			]),
			E('div', { 'class': 'mw-form-grid', 'style': 'margin-bottom:6px' }, [
				E('div', { 'class': 'mw-field', 'style': 'display:flex;align-items:flex-end' }, [
					E('label', { 'class': 'mw-check' }, [ fSplitDns, _('Per-WAN Split DNS (Prevent Shared CDN IP Collisions)') ])
				]),
				E('div', { 'class': 'mw-field' }, [
					E('label', {}, _('Dynamic Domain IP TTL (s)')),
					fDomTimeout
				])
			]),
			E('div', { 'class': 'mw-kpi-sub', 'style': 'margin-top:0' },
				_('When targeting a single WAN with Per-WAN Split DNS enabled, dnsmasq resolves these domains directly via that WAN\'s ISP DNS so Telecom/Unicom/Mobile CDN edge IPs stay physically separated with 0% CPU FE hardware offload.'))
		]);

		ui.showModal(isEdit ? _('Edit Policy Steering Rule') : _('Add Policy Steering Rule'), [
			E('div', { 'class': 'rtlmw' }, [
				E('div', { 'class': 'mw-form-grid' }, [
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Rule ID')), fId ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Rule Name')), fName ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Address Family')), fFamily ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Target Egress')), fTarget ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('On Target WAN Offline')), fOnOffline ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Destination ISP (Built-in CIDR)')), fMatchIsp ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Ingress Port')), fInPort ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Source IP / CIDR')), fSrcIp ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Source MAC')), fSrcMac ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Protocol')), fProto ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Destination Port / Range')), fDstPort ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Destination IP / CIDR')), fDstIp ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Custom Destination IP-Set')), fIpset ]),
					E('div', { 'class': 'mw-field', 'style': 'display:flex;gap:14px;flex-wrap:wrap;align-items:flex-end' }, [
						E('label', { 'class': 'mw-check' }, [ fEnabled, _('Enabled') ]),
						E('label', { 'class': 'mw-check' }, [ fSticky, _('Per-Flow ctmark') ]),
						E('label', { 'class': 'mw-check' }, [ fMatchP2p, _('Match P2P / BT Only') ])
					])
				]),
				appSecBox,
				E('div', { 'class': 'right', 'style': 'margin-top:14px;display:flex;gap:8px;justify-content:flex-end' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							var doms = fMatchDomains.value.split(/[\s,]+/).map(function(x) { return x.trim(); }).filter(function(x) { return x && x.charAt(0) !== '#'; });
							mw.callSaveRule({
								id: fId.value.trim(),
								enabled: fEnabled.checked ? '1' : '0',
								name: fName.value.trim() || fId.value.trim(),
								family: fFamily.value,
								in_port: fInPort.value,
								src_ip: fSrcIp.value.trim(),
								src_mac: fSrcMac.value.trim(),
								proto: fProto.value,
								dst_port: fDstPort.value.trim(),
								dst_ip: fDstIp.value.trim(),
								dst_ipset: fIpset.value,
								match_isp: fMatchIsp.value,
								match_app_cat: Object.keys(selCats),
								match_apps: Object.keys(selApps),
								match_domains: doms,
								split_dns: fSplitDns.checked ? '1' : '0',
								dom_timeout: fDomTimeout.value.trim() || '1800',
								match_p2p: fMatchP2p.checked ? '1' : '0',
								target: fTarget.value,
								sticky: fSticky.checked ? '1' : '0',
								on_offline: fOnOffline.value
							}).then(function(res) {
								if (!res || !res.ok) {
									ui.addNotification(null, E('p', (res && res.error) || _('Save failed')), 'error');
									return;
								}
								ui.hideModal();
								if (onSaved)
									onSaved();
							});
						}
					}, _('Save Rule'))
				])
			])
		]);
	},

	openIspImportModal: function(ispItem, onSaved) {
		var fText = E('textarea', {
			'style': 'min-height:180px',
			'placeholder': '114.114.0.0/16\n202.96.0.0/16\n# One IPv4 CIDR per line'
		});
		ui.showModal(_('Import Custom CIDR List') + ' — ' + mw.ispLabel(ispItem.id), [
			E('div', { 'class': 'rtlmw' }, [
				E('div', { 'class': 'mw-field' }, [
					E('label', {}, _('IPv4 CIDR Entries (overrides built-in baseline for') + ' ' + mw.ispLabel(ispItem.id) + ')'),
					fText
				]),
				E('div', { 'class': 'right', 'style': 'margin-top:14px;display:flex;gap:8px;justify-content:flex-end' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							mw.callSaveIspCustom(ispItem.id, fText.value).then(function(res) {
								if (!res || !res.ok) {
									ui.addNotification(null, E('p', (res && res.error) || _('Import failed')), 'error');
									return;
								}
								ui.hideModal();
								ui.addNotification(null, E('p', _('Imported') + ' ' + res.count + ' ' + _('prefixes for') + ' ' + mw.ispLabel(ispItem.id)), 'info');
								if (onSaved)
									onSaved();
							});
						}
					}, _('Save Custom CIDRs'))
				])
			])
		]);
	},

	openIpsetModal: function(existing, onSaved) {
		var isEdit = !!existing;
		var is = existing || { id: '', enabled: true, name: '', family: 'ipv4', entries: [] };

		var fId = E('input', { 'type': 'text', 'value': is.id || '', 'placeholder': 'isp_cmcc', 'disabled': isEdit ? 'disabled' : null });
		var fName = E('input', { 'type': 'text', 'value': is.name || '', 'placeholder': _('ISP / Custom CIDR Set') });
		var fFamily = E('select', {}, [
			E('option', { 'value': 'ipv4', 'selected': is.family !== 'ipv6' ? 'selected' : null }, 'IPv4'),
			E('option', { 'value': 'ipv6', 'selected': is.family === 'ipv6' ? 'selected' : null }, 'IPv6')
		]);
		var fEnabled = E('input', { 'type': 'checkbox', 'checked': is.enabled !== false ? 'checked' : null });
		var fEntries = E('textarea', { 'placeholder': '114.114.114.0/24\n223.5.5.0/24' }, (is.entries || []).join('\n'));

		ui.showModal(isEdit ? _('Edit IP-Set') : _('Add IP-Set'), [
			E('div', { 'class': 'rtlmw' }, [
				E('div', { 'class': 'mw-form-grid' }, [
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('IP-Set ID')), fId ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Display Name')), fName ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Address Family')), fFamily ]),
					E('div', { 'class': 'mw-field', 'style': 'display:flex;align-items:flex-end' }, [
						E('label', { 'class': 'mw-check' }, [ fEnabled, _('Enabled') ])
					])
				]),
				E('div', { 'class': 'mw-field' }, [
					E('label', {}, _('CIDR / IP Entries (one per line)')),
					fEntries
				]),
				E('div', { 'class': 'right', 'style': 'margin-top:14px;display:flex;gap:8px;justify-content:flex-end' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							var ents = fEntries.value.split(/\r?\n/).map(function(x) { return x.trim(); }).filter(function(x) { return x && x.charAt(0) !== '#'; });
							mw.callSaveIpset({
								id: fId.value.trim(),
								enabled: fEnabled.checked ? '1' : '0',
								name: fName.value.trim() || fId.value.trim(),
								family: fFamily.value,
								entries: ents
							}).then(function(res) {
								if (!res || !res.ok) {
									ui.addNotification(null, E('p', (res && res.error) || _('Save failed')), 'error');
									return;
								}
								ui.hideModal();
								if (onSaved)
									onSaved();
							});
						}
					}, _('Save IP-Set'))
				])
			])
		]);
	},

	render: function(initial) {
		var self = this;
		var st = (initial && initial[0]) || {};
		var apData = (initial && initial[1]) || { ok: false, items: [], summary: {} };
		var appCatalogCache = null;
		function withAppCatalog(cb) {
			if (appCatalogCache) {
				cb(appCatalogCache);
				return;
			}
			mw.callListAppCatalog().then(function(cat) {
				appCatalogCache = cat || { categories: [], apps: [], app_count: 0 };
				cb(appCatalogCache);
			}, function() {
				cb({ categories: [], apps: [], app_count: 0 });
			});
		}
		var cfg = (st && st.config) || {};
		var g = cfg.global || {};
		var services = cfg.services || [];
		var pools = cfg.pools || [];
		var rules = cfg.rules || [];
		var ipsets = cfg.ipsets || [];
		var ispDb = (st && st.isp_db) || [];
		var presentPorts = (st && st.present_ports) || ['lan1', 'lan2', 'lan3', 'lan4'];
		var wanUplinkPorts = (st && st.wan_uplink_ports) || [];
		var routeSvcs = services.filter(function(s) { return mw.isRouteMode(s.mode); });
		var activeRouteSvcs = routeSvcs.filter(function(s) { return s.enabled && s.defaultroute !== false; });
		var unboundExisting = ((st && st.existing_wans) || []).filter(function(ew) { return !ew.bound_service_id; });
		var svcNameMap = {};
		services.forEach(function(s) { svcNameMap[s.id] = s.name || s.id; });
		var poolNameMap = {};
		pools.forEach(function(p) { poolNameMap[p.id] = p.name || p.id; });

		var curMode = mw.getUiMode(st);
		var hasPending = false;
		try { hasPending = window.sessionStorage.getItem('airoha_mwan_pending') === '1'; } catch (e) {}

		var markPending = function(dirty) {
			try {
				if (dirty) window.sessionStorage.setItem('airoha_mwan_pending', '1');
				else window.sessionStorage.removeItem('airoha_mwan_pending');
			} catch (e) {}
		};
		var reload = function(setDirty) {
			if (setDirty === true) markPending(true);
			else if (setDirty === false) markPending(false);
			window.location.reload();
		};
		var doApply = function() {
			markPending(false);
			mw.runApply(function() { window.location.reload(); });
		};

		var rootSlot = E('div', { 'class': 'rtlmw' });
		var proTab = 'rules';
		var ruleQuery = '';

		function renderAll(mode) {
			curMode = mode;
			rootSlot.className = 'rtlmw' + (mode === 'pro' ? ' is-pro' : '');
			rootSlot.innerHTML = '';

			var pendingBanner = hasPending ? E('div', { 'class': 'mw-pending-bar' }, [
				E('div', { 'style': 'font-size:13px;font-weight:600' }, _('You have saved changes that are not yet active in the kernel data plane.')),
				E('button', { 'class': 'btn cbi-button cbi-button-action', 'click': doApply }, _('Apply Changes Now'))
			]) : '';

			if (mode === 'scene') {
				/* ==================== SCENE MODE (Consumer Flagship UX) ==================== */
				var selectedPreset = (g.scene_preset && g.scene_preset !== 'custom') ? g.scene_preset : 'smart_agg';
				var drawerSlot = E('div', { 'class': 'mw-scene-drawer' });

				var sceneDefs = [
					{
						id: 'smart_agg',
						title: _('Smart Balanced + Aggregation'),
						badge: _('Recommended'),
						tone: 'good',
						desc: _('Keeps daily web, banking & gaming rock-solid with Smart Session Persistence while automatically aggregating BT/multi-thread downloads across all lines.')
					},
					{
						id: 'isp_direct',
						title: _('ISP-Aware Direct Routing'),
						badge: _('Dual ISP'),
						tone: 'info',
						desc: _('Automatically steers Telecom, Unicom, Mobile & CERNET destinations out their matching broadband line, balancing all remaining traffic cleanly.')
					},
					{
						id: 'gaming_lowlat',
						title: _('Gaming & Low-Latency First'),
						badge: _('Low Ping'),
						tone: 'accent',
						desc: _('Continuously picks the lowest-latency healthy broadband line with anti-flapping hysteresis and prioritizes gaming traffic automatically.')
					},
					{
						id: 'active_standby',
						title: _('Active-Standby Failover'),
						badge: _('High Avail.'),
						tone: 'warn',
						desc: _('Routes all traffic via your chosen primary broadband line and switches seamlessly to backup lines within seconds if the primary drops or fake-ups.')
					},
					{
						id: 'overflow_auto',
						title: _('Primary Bandwidth Overflow'),
						badge: _('Smart Spill'),
						tone: 'info',
						desc: _('Prioritizes your main broadband line until load hits the threshold (e.g. 80%), then smoothly overflows new connections onto backup lines.')
					}
				];

				var sceneWeights = {};
				activeRouteSvcs.forEach(function(s) { sceneWeights[s.id] = s.weight || 1; });
				var mainPool = pools.filter(function(p) { return p.id === (g.default_pool || 'main_pool'); })[0];
				if (mainPool && mainPool.members) {
					mainPool.members.forEach(function(ms) {
						var pp = String(ms).split(':');
						if (pp[0] && pp[2]) sceneWeights[pp[0]] = parseInt(pp[2], 10) || 1;
					});
				}
				var scenePrimary = activeRouteSvcs.length ? activeRouteSvcs[0].id : '';
				var sceneIspMap = {};
				rules.forEach(function(r) {
					if (r.match_isp && r.target && r.target.indexOf('pool:') !== 0)
						sceneIspMap[r.target] = r.match_isp;
				});
				var sceneOvPct = (mainPool && mainPool.overflow_pct) ? mainPool.overflow_pct : 80;
				var sceneP2p = (g.p2p_accel_enabled !== false && (g.p2p_accel_enabled || selectedPreset === 'smart_agg'));
				var sceneFailback = (g.recover_failback !== false);

				var cardEls = {};
				function drawSceneDrawer() {
					Object.keys(cardEls).forEach(function(k) {
						cardEls[k].className = 'mw-scene-card' + (k === selectedPreset ? ' is-selected' : '');
					});
					drawerSlot.innerHTML = '';

					if (!activeRouteSvcs.length) {
						var emptyNodes = [
							unboundExisting.length
								? (_('Detected existing OpenWrt WAN interface(s):') + ' ' + unboundExisting.map(function(ew) { return ew.iface; }).join(', ') + ' — ' + _('bind them with one click (zero-drop) in WAN Services & Port Binding first.'))
								: _('No active routed WAN services found yet. Add your broadband lines in Services & Port Binding first.'),
							' ',
							E('a', { 'href': L.url('admin/network/airoha-multiwan/services'), 'style': 'font-weight:700;text-decoration:underline' }, _('Go to WAN Services →'))
						];
						drawerSlot.appendChild(E('div', { 'class': 'mw-alert is-warn', 'style': 'margin:0' }, emptyNodes));
						return;
					}

					var controls = [];
					if (selectedPreset === 'smart_agg') {
						var ratioItems = activeRouteSvcs.map(function(s) {
							var inp = E('input', { 'type': 'number', 'min': '1', 'max': '100', 'value': String(sceneWeights[s.id] || 1), 'style': 'width:76px' });
							inp.addEventListener('input', function() { sceneWeights[s.id] = Math.max(1, parseInt(inp.value, 10) || 1); });
							return E('div', { 'style': 'display:flex;align-items:center;gap:8px;padding:6px 10px;border-radius:8px;background:var(--mw-surface);border:1px solid var(--mw-border)' }, [
								E('strong', {}, s.name || s.id),
								E('span', { 'style': 'font-size:12px;color:var(--mw-muted)' }, _('Weight')),
								inp
							]);
						});
						var fP2pChk = E('input', { 'type': 'checkbox', 'checked': sceneP2p ? 'checked' : null });
						fP2pChk.addEventListener('change', function() { sceneP2p = !!fP2pChk.checked; });
						controls.push(E('div', { 'class': 'mw-scene-row' }, [
							E('div', { 'style': 'display:flex;flex-wrap:wrap;gap:8px;align-items:center' }, ratioItems),
							E('label', { 'class': 'mw-check' }, [ fP2pChk, _('Enable BT / Multi-Thread Download Bandwidth Aggregation') ])
						]));
					} else if (selectedPreset === 'isp_direct') {
						var ispRowsScene = activeRouteSvcs.map(function(s) {
							var curIsp = sceneIspMap[s.id] || '';
							var sel = E('select', { 'style': 'max-width:190px' }, [
								E('option', { 'value': '', 'selected': curIsp === '' ? 'selected' : null }, _('General / Balanced Only')),
								E('option', { 'value': 'ct', 'selected': curIsp === 'ct' ? 'selected' : null }, _('China Telecom (CT)')),
								E('option', { 'value': 'cu', 'selected': curIsp === 'cu' ? 'selected' : null }, _('China Unicom (CU)')),
								E('option', { 'value': 'cm', 'selected': curIsp === 'cm' ? 'selected' : null }, _('China Mobile (CMCC)')),
								E('option', { 'value': 'cernet', 'selected': curIsp === 'cernet' ? 'selected' : null }, _('CERNET'))
							]);
							sel.addEventListener('change', function() { sceneIspMap[s.id] = sel.value; });
							return E('div', { 'style': 'display:flex;align-items:center;gap:8px;padding:6px 10px;border-radius:8px;background:var(--mw-surface);border:1px solid var(--mw-border)' }, [
								E('strong', {}, s.name || s.id),
								E('span', { 'style': 'font-size:12px;color:var(--mw-muted)' }, '→'),
								sel
							]);
						});
						controls.push(E('div', { 'style': 'display:flex;flex-wrap:wrap;gap:10px' }, ispRowsScene));
					} else if (selectedPreset === 'active_standby') {
						var selPri = E('select', { 'style': 'max-width:220px' }, activeRouteSvcs.map(function(s) {
							return E('option', { 'value': s.id, 'selected': s.id === scenePrimary ? 'selected' : null }, s.name || s.id);
						}));
						selPri.addEventListener('change', function() { scenePrimary = selPri.value; });
						var fFb = E('input', { 'type': 'checkbox', 'checked': sceneFailback ? 'checked' : null });
						fFb.addEventListener('change', function() { sceneFailback = !!fFb.checked; });
						controls.push(E('div', { 'class': 'mw-scene-row' }, [
							E('div', { 'style': 'display:flex;align-items:center;gap:8px' }, [
								E('strong', {}, _('Primary Broadband Line:')),
								selPri
							]),
							E('label', { 'class': 'mw-check' }, [ fFb, _('Automatically switch back when primary recovers') ])
						]));
					} else if (selectedPreset === 'overflow_auto') {
						var selPriOv = E('select', { 'style': 'max-width:220px' }, activeRouteSvcs.map(function(s) {
							return E('option', { 'value': s.id, 'selected': s.id === scenePrimary ? 'selected' : null }, s.name || s.id);
						}));
						selPriOv.addEventListener('change', function() { scenePrimary = selPriOv.value; });
						var ovValSpan = E('strong', { 'class': 'mw-mono' }, sceneOvPct + '%');
						var fRange = E('input', { 'type': 'range', 'min': '40', 'max': '95', 'value': String(sceneOvPct), 'style': 'width:160px' });
						fRange.addEventListener('input', function() {
							sceneOvPct = parseInt(fRange.value, 10) || 80;
							ovValSpan.textContent = sceneOvPct + '%';
						});
						controls.push(E('div', { 'class': 'mw-scene-row' }, [
							E('div', { 'style': 'display:flex;align-items:center;gap:8px' }, [
								E('strong', {}, _('Primary Line:')),
								selPriOv
							]),
							E('div', { 'style': 'display:flex;align-items:center;gap:8px' }, [
								E('span', { 'style': 'font-size:12px;color:var(--mw-muted)' }, _('Overflow Trigger Load:')),
								fRange,
								ovValSpan
							])
						]));
					} else {
						controls.push(E('div', { 'class': 'mw-kpi-sub', 'style': 'margin:0' },
							_('Automatically monitors EWMA latency across all online broadband lines and dynamically routes gaming & general traffic via the lowest-ping path.')));
					}

					var applySceneBtn = E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							ui.showModal(_('Applying Scene Preset'), [
								E('p', { 'class': 'spinning' }, _('Generating pools, rules and applying to kernel data plane...'))
							]);
							mw.callApplyScenePreset(
								selectedPreset, scenePrimary, sceneWeights, sceneIspMap,
								sceneOvPct, !!sceneP2p, !!sceneFailback, true
							).then(function(res) {
								ui.hideModal();
								if (!res || !res.ok) {
									ui.addNotification(null, E('p', (res && res.error) || _('Apply scene failed')), 'error');
									return;
								}
								markPending(false);
								ui.addNotification(null, E('p', _('Scene activated:') + ' ' + mw.scenePresetLabel(res.preset)), 'info');
								window.location.reload();
							}, function(err) {
								ui.hideModal();
								ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
							});
						}
					}, _('Activate This Scene'));

					drawerSlot.appendChild(E('div', { 'class': 'mw-scene-row' }, [
						E('div', { 'style': 'flex:1 1 320px' }, controls),
						applySceneBtn
					]));
				}

				var sceneCardsGrid = E('div', { 'class': 'mw-scene-grid' }, sceneDefs.map(function(sd) {
					var isCur = (g.scene_preset === sd.id);
					var selectCard = function() {
						selectedPreset = sd.id;
						drawSceneDrawer();
					};
					var el = E('div', {
						'role': 'button',
						'tabindex': '0',
						'class': 'mw-scene-card' + (selectedPreset === sd.id ? ' is-selected' : ''),
						'click': selectCard,
						'keydown': function(ev) {
							if (ev.key === 'Enter' || ev.key === ' ') {
								ev.preventDefault();
								selectCard();
							}
						}
					}, [
						E('div', { 'class': 'mw-scene-head' }, [
							E('span', { 'class': 'mw-scene-title' }, [
								E('span', { 'class': 'mw-scene-ico' }, self.sceneSvg(sd.id)),
								E('span', {}, sd.title)
							]),
							isCur ? mw.badge(_('Active'), 'good') : mw.badge(sd.badge, sd.tone)
						]),
						E('div', { 'class': 'mw-scene-desc' }, sd.desc)
					]);
					cardEls[sd.id] = el;
					return el;
				}));
				drawSceneDrawer();

				/* Consumer Routing Hero Banner */
				var sceneApSum = (apData && apData.summary) || {};
				var sceneOrbSvg = self.sceneSvg(g.scene_preset || 'smart_agg');
				sceneOrbSvg.setAttribute('width', '24');
				sceneOrbSvg.setAttribute('height', '24');
				var policyHero = E('div', { 'class': 'mw-hero ' + (g.enabled ? 'is-good' : 'is-warn') }, [
					E('div', { 'class': 'mw-hero-left' }, [
						E('div', { 'class': 'mw-hero-orb' }, sceneOrbSvg),
						E('div', { 'style': 'min-width:0' }, [
							E('div', { 'class': 'mw-hero-title' }, mw.scenePresetLabel(g.scene_preset)),
							E('div', { 'class': 'mw-hero-sub' },
								_('Your multi-broadband traffic follows this smart scenario automatically, with Auto-Pilot optimizing popular apps in the background.')),
							E('div', { 'class': 'mw-hero-pills' }, [
								mw.badge(g.enabled ? _('Active') : _('Standby'), g.enabled ? 'good' : 'warn'),
								mw.badge(_('Active Broadband') + ': ' + activeRouteSvcs.length, activeRouteSvcs.length ? 'info' : ''),
								mw.badge(g.autopilot_enabled ? _('Auto-Pilot On') : _('Auto-Pilot Off'), g.autopilot_enabled ? 'good' : '')
							])
						])
					]),
					E('div', { 'class': 'mw-hero-speeds' }, [
						E('div', { 'class': 'mw-hero-speed' }, [
							E('div', { 'class': 'mw-hero-speed-k' }, _('Auto-Optimized Apps')),
							E('div', { 'class': 'mw-hero-speed-v is-down' }, String(sceneApSum.classified || 0))
						]),
						E('div', { 'class': 'mw-hero-speed' }, [
							E('div', { 'class': 'mw-hero-speed-k' }, _('Custom Pin Rules')),
							E('div', { 'class': 'mw-hero-speed-v is-up' }, String(rules.length))
						])
					])
				]);

				var sceneCard = E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, _('1. Choose Your Multi-WAN Scenario')),
						mw.badge(_('Current:') + ' ' + mw.scenePresetLabel(g.scene_preset), 'accent')
					]),
					sceneCardsGrid,
					drawerSlot
				]);

				/* Auto-Pilot Card (Scene consumer edition) */
				var apCard = mw.buildAutopilotCard(apData, st, { mode: 'scene', onRefresh: reload });

				/* Clean Consumer App & Device Pin List */
				var simpleRuleItems = rules.map(function(r) {
					var parts = [];
					if (r.match_isp) parts.push(mw.ispLabel(r.match_isp));
					if (r.match_app_cat && r.match_app_cat.length) parts.push(_('Categories:') + ' ' + r.match_app_cat.join(', '));
					if (r.match_apps && r.match_apps.length) parts.push(r.match_apps.length + ' ' + _('apps'));
					if (r.match_domains && r.match_domains.length) parts.push(r.match_domains.slice(0, 3).join(', ') + (r.match_domains.length > 3 ? '…' : ''));
					if (r.src_ip) parts.push(_('Device') + ' ' + r.src_ip);
					if (r.in_port) parts.push(_('Port') + ' ' + r.in_port);
					var tgtLabel = r.target || '-';
					if (tgtLabel.indexOf('pool:') === 0) {
						var pid = tgtLabel.slice(5);
						tgtLabel = _('Pool:') + ' ' + (poolNameMap[pid] || pid);
					} else if (svcNameMap[tgtLabel]) {
						tgtLabel = svcNameMap[tgtLabel];
					}
					return E('div', { 'class': 'mw-eng-row', 'style': 'padding:12px 14px;border-radius:var(--mw-radius)' }, [
						E('div', { 'class': 'mw-eng-row-main' }, [
							E('div', { 'style': 'display:flex;align-items:center;gap:8px;flex-wrap:wrap' }, [
								E('strong', { 'style': 'font-size:13.5px' }, r.name || r.id),
								mw.badge('→ ' + tgtLabel, 'accent'),
								r.on_offline === 'reject' ? mw.badge(_('Strict No-Leak'), 'danger') : mw.badge(_('Auto Fallback'), 'good')
							]),
							E('div', { 'class': 'mw-eng-row-desc' }, parts.join(' · ') || _('All Traffic'))
						]),
						E('div', { 'class': 'mw-actions' }, [
							E('button', { 'class': 'btn cbi-button', 'click': function() { withAppCatalog(function(cat) { self.openSimpleRuleModal(r, routeSvcs, pools, cat, reload); }); } }, _('Edit')),
							E('button', { 'class': 'btn cbi-button cbi-button-negative', 'click': function() { mw.callDeleteRule(r.id).then(function() { reload(true); }); } }, _('Delete'))
						])
					]);
				});

				var simpleRuleCard = E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, _('3. Custom App & Device Routing Rules')),
						E('button', {
							'class': 'btn cbi-button cbi-button-positive',
							'click': function() { withAppCatalog(function(cat) { self.openSimpleRuleModal(null, routeSvcs, pools, cat, reload); }); }
						}, _('+ Add Routing Rule'))
					]),
					simpleRuleItems.length
						? E('div', { 'class': 'mw-eng-list' }, simpleRuleItems)
						: E('div', { 'class': 'mw-empty' }, _('No custom routing rules yet. Your chosen Scenario & Auto-Pilot handle all traffic automatically — add a rule only when you want to pin a specific app, website, or device to one broadband line.'))
				]);

				var proHintCard = E('div', { 'class': 'mw-ap-banner', 'style': 'margin-bottom:0' }, [
					E('span', { 'style': 'font-size:13px;color:var(--mw-muted)' },
						_('Need custom Multi-WAN pools, PCC/Overflow algorithms, China ISP CIDR updates, or raw IP-Sets?')),
					E('button', {
						'class': 'btn cbi-button',
						'click': function() {
							mw.callSaveGlobal({ ui_mode: 'pro' }).then(function() { renderAll('pro'); }, function() { renderAll('pro'); });
						}
					}, _('Switch to Pro Mode →'))
				]);

				rootSlot.appendChild(E('div', { 'class': 'mw-header is-tiered' }, [
					E('div', { 'class': 'mw-header-top' }, [
						E('div', { 'class': 'mw-header-title' }, [
							E('div', { 'class': 'mw-eyebrow' }, _('Consumer Scene Mode · Smart Multi-WAN')),
							E('h2', {}, _('Multi-WAN Scenarios & Auto-Pilot Steering')),
							E('p', { 'class': 'mw-subtitle' },
								_('Pick a ready-made multi-broadband scenario in one click, let Auto-Pilot trial-run and steer apps to the fastest line, or pin favorite apps & devices effortlessly.'))
						]),
						E('div', { 'class': 'mw-header-pin' }, [ mw.buildModeToggle('scene', renderAll) ])
					]),
					E('div', { 'class': 'mw-header-bar' }, [
						E('div', { 'class': 'mw-actions' }, [
							E('button', { 'class': 'btn cbi-button cbi-button-action', 'click': doApply }, _('Apply Now'))
						])
					])
				]));
				if (pendingBanner) rootSlot.appendChild(pendingBanner);
				rootSlot.appendChild(policyHero);
				rootSlot.appendChild(sceneCard);
				rootSlot.appendChild(apCard);
				rootSlot.appendChild(simpleRuleCard);
				rootSlot.appendChild(proHintCard);
				return;
			}

			/* ==================== PRO MODE (CCIE / Senior NetOps Console) ==================== */
			var defPoolOpts = [ E('option', { 'value': '', 'selected': !g.default_pool ? 'selected' : null }, _('None (use main route metric)')) ];
			pools.forEach(function(p) {
				defPoolOpts.push(E('option', { 'value': p.id, 'selected': g.default_pool === p.id ? 'selected' : null }, p.name || p.id));
			});
			var selDefPool = E('select', { 'style': 'max-width:240px' }, defPoolOpts);

			var poolRows = pools.map(function(p) {
				var extra = '';
				if (p.policy === 'src_dst_sticky' || p.policy === 'src_sticky')
					extra = _('TTL') + ' ' + (p.sticky_timeout || 600) + 's';
				else if (p.policy === 'overflow')
					extra = '≥ ' + (p.overflow_pct || 80) + '% (' + (p.overflow_dir || 'any') + ')';
				else if (p.policy === 'lowest_latency')
					extra = '±' + (p.latency_hysteresis_ms || 5) + ' ms';
				return E('tr', {}, [
					E('td', {}, [ E('strong', {}, p.name || p.id), E('div', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted)' }, p.id) ]),
					E('td', {}, [
						mw.policyBadge(p.policy),
						extra ? E('div', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted);margin-top:3px;font-size:11px' }, extra) : ''
					]),
					E('td', { 'class': 'mw-mono' }, (p.members || []).join(', ') || '-'),
					E('td', {}, p.fallback === 'unreachable' ? mw.badge(_('Reject'), 'danger') : mw.badge(_('Main Table'), '')),
					E('td', {}, E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button', 'click': function() { self.openPoolModal(p, routeSvcs, function() { reload(true); }); } }, _('Edit')),
						E('button', { 'class': 'btn cbi-button cbi-button-negative', 'click': function() { mw.callDeletePool(p.id).then(function() { reload(true); }); } }, _('Delete'))
					]))
				]);
			});

			var poolCard = E('div', { 'class': 'mw-card' }, [
				E('div', { 'class': 'mw-card-head' }, [
					E('h3', { 'class': 'mw-card-title' }, _('1. Multi-WAN Pools & Smart Session Persistence')),
					E('div', { 'class': 'mw-actions' }, [
						selDefPool,
						E('button', {
							'class': 'btn cbi-button',
							'click': function() {
								mw.callSaveGlobal({ default_pool: selDefPool.value, scene_preset: 'custom' }).then(function() {
									ui.addNotification(null, E('p', _('Default pool updated.')), 'info');
									reload(true);
								});
							}
						}, _('Set Default Pool')),
						E('button', {
							'class': 'btn cbi-button cbi-button-positive',
							'click': function() { self.openPoolModal(null, routeSvcs, function() { reload(true); }); }
						}, _('Add Pool'))
					])
				]),
				poolRows.length ? E('div', { 'class': 'mw-table-wrap' }, [
					E('table', { 'class': 'mw-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, _('Pool')),
							E('th', {}, _('Policy / Tuning')),
							E('th', {}, _('Members (id:prio:weight)')),
							E('th', {}, _('Fallback')),
							E('th', {}, _('Actions'))
						])),
						E('tbody', {}, poolRows)
					])
				]) : E('div', { 'class': 'mw-empty' }, _('No pools configured yet. Add a Smart Session Persistence or P2P Aggregation pool.'))
			]);

			var p2pOn = !!g.p2p_accel_enabled;
			var p2pPoolOpts = [ E('option', { 'value': '', 'selected': !g.p2p_accel_pool ? 'selected' : null }, _('Select P2P Aggregation Pool...')) ];
			pools.forEach(function(p) {
				p2pPoolOpts.push(E('option', { 'value': p.id, 'selected': g.p2p_accel_pool === p.id ? 'selected' : null }, (p.name || p.id) + ' (' + p.policy + ')'));
			});
			var selP2pPool = E('select', { 'style': 'max-width:280px' }, p2pPoolOpts);
			var p2pSw = mw.buildToggleSwitch(p2pOn, function(on) { p2pOn = on; }, _('Enable P2P / Multi-Thread Acceleration (DPI BT Mark + P2P Endpoints)'));
			var p2pCard = E('div', { 'class': 'mw-card' }, [
				E('div', { 'class': 'mw-card-head' }, [
					E('h3', { 'class': 'mw-card-title' }, _('Tier 2 · P2P / Multi-Thread Aggregation Synergy')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							mw.callSaveGlobal({
								p2p_accel_enabled: p2pOn ? '1' : '0',
								p2p_accel_pool: selP2pPool.value
							}).then(function() {
								ui.addNotification(null, E('p', _('P2P acceleration settings saved. Click Apply Now to activate.')), 'info');
								reload(true);
							});
						}
					}, _('Save P2P Synergy'))
				]),
				E('div', { 'class': 'mw-eng-row' }, [
					E('div', { 'class': 'mw-eng-row-main' }, [
						E('div', { 'class': 'mw-eng-row-title' }, _('Enable P2P / Multi-Thread Acceleration (DPI BT Mark + P2P Endpoints)')),
						E('div', { 'class': 'mw-eng-row-desc' },
							_('Keep daily web/banking/gaming traffic rock-solid on a Smart Session Persistence pool while automatically bypassing persistence for DPI-identified BT/P2P swarms into a Per-Connection Aggregation pool.'))
					]),
					E('div', { 'class': 'mw-actions' }, [ selP2pPool, p2pSw ])
				])
			]);

			function moveRule(idx, delta) {
				var targetIdx = idx + delta;
				if (targetIdx < 0 || targetIdx >= rules.length)
					return;
				var ids = rules.map(function(x) { return x.id; });
				var tmp = ids[idx];
				ids[idx] = ids[targetIdx];
				ids[targetIdx] = tmp;
				mw.callReorderRules(ids).then(function() { reload(true); });
			}

			var ruleTableSlot = E('div');
			function renderRuleTable() {
				ruleTableSlot.innerHTML = '';
				var q = (ruleQuery || '').trim().toLowerCase();
				var filtered = [];
				rules.forEach(function(r, idx) {
					var matchParts = [];
					if (r.in_port) matchParts.push('in=' + r.in_port);
					if (r.src_ip) matchParts.push('src=' + r.src_ip);
					if (r.src_mac) matchParts.push('mac=' + r.src_mac);
					if (r.proto && r.proto !== 'any') matchParts.push(r.proto + (r.dst_port ? (':' + r.dst_port) : ''));
					if (r.dst_ip) matchParts.push('dst=' + r.dst_ip);
					if (r.dst_ipset) matchParts.push('set=@' + r.dst_ipset);
					if (r.match_isp) matchParts.push('ISP:' + r.match_isp.toUpperCase());
					if (r.match_app_cat && r.match_app_cat.length) matchParts.push(_('Cats:') + r.match_app_cat.join(','));
					if (r.match_apps && r.match_apps.length) matchParts.push(_('Apps:') + r.match_apps.length);
					if (r.match_domains && r.match_domains.length) matchParts.push(_('Dom:') + r.match_domains.length);
					if (r.match_p2p) matchParts.push('P2P/BT');
					if (q) {
						var hay = [ r.name, r.id, r.target, matchParts.join(' '), (r.match_domains || []).join(' ') ].join(' ').toLowerCase();
						if (hay.indexOf(q) < 0) return;
					}
					filtered.push({ r: r, idx: idx, matchParts: matchParts });
				});
				if (!rules.length) {
					ruleTableSlot.appendChild(E('div', { 'class': 'mw-empty' }, _('No policy steering rules defined. All traffic follows the Default Multi-WAN Pool or main routing table.')));
					return;
				}
				if (!filtered.length) {
					ruleTableSlot.appendChild(E('div', { 'class': 'mw-empty' }, _('No rules matched your filter.')));
					return;
				}
				var rows = filtered.map(function(entry) {
					var r = entry.r, idx = entry.idx, matchParts = entry.matchParts;
					var hasDomOrApp = (r.match_app_cat && r.match_app_cat.length) || (r.match_apps && r.match_apps.length) || (r.match_domains && r.match_domains.length);
					var splitActive = hasDomOrApp && r.split_dns !== false && r.target && r.target.indexOf('pool:') !== 0;
					return E('tr', {}, [
						E('td', {}, E('div', { 'class': 'mw-order-btns' }, [
							E('button', {
								'class': 'btn cbi-button',
								'disabled': idx === 0 ? 'disabled' : null,
								'title': _('Move Up'),
								'click': function() { moveRule(idx, -1); }
							}, '▲'),
							E('button', {
								'class': 'btn cbi-button',
								'disabled': idx === rules.length - 1 ? 'disabled' : null,
								'title': _('Move Down'),
								'click': function() { moveRule(idx, 1); }
							}, '▼')
						])),
						E('td', {}, [ E('strong', {}, r.name || r.id), E('div', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted)' }, '#' + (idx + 1) + ' · ' + r.id) ]),
						E('td', {}, mw.badge(r.enabled ? _('Enabled') : _('Disabled'), r.enabled ? 'good' : '')),
						E('td', { 'class': 'mw-mono' }, [
							E('div', {}, matchParts.join(' · ') || _('All Traffic')),
							splitActive ? E('div', { 'style': 'margin-top:3px' }, mw.badge(_('Per-WAN Split DNS'), 'info')) : ''
						]),
						E('td', {}, mw.badge(r.target || '-', 'accent')),
						E('td', {}, r.on_offline === 'reject' ? mw.badge(_('Strict Reject'), 'danger') : mw.badge(_('Fallback'), '')),
						E('td', {}, E('div', { 'class': 'mw-actions' }, [
							E('button', { 'class': 'btn cbi-button', 'click': function() { withAppCatalog(function(cat) { self.openRuleModal(r, routeSvcs, pools, ipsets, presentPorts, wanUplinkPorts, cat, ispDb, function() { reload(true); }); }); } }, _('Edit')),
							E('button', { 'class': 'btn cbi-button cbi-button-negative', 'click': function() { mw.callDeleteRule(r.id).then(function() { reload(true); }); } }, _('Delete'))
						]))
					]);
				});
				ruleTableSlot.appendChild(E('div', { 'class': 'mw-table-wrap' }, [
					E('table', { 'class': 'mw-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, _('Order')),
							E('th', {}, _('Rule')),
							E('th', {}, _('Status')),
							E('th', {}, _('Match Criteria')),
							E('th', {}, _('Target')),
							E('th', {}, _('On Offline')),
							E('th', {}, _('Actions'))
						])),
						E('tbody', {}, rows)
					])
				]));
			}

			var fRuleSearch = E('input', {
				'type': 'text',
				'value': ruleQuery,
				'placeholder': _('Filter rules by name, IP, domain, ISP, or target...')
			});
			fRuleSearch.addEventListener('input', function() {
				ruleQuery = fRuleSearch.value;
				renderRuleTable();
			});
			renderRuleTable();

			var ruleCard = E('div', { 'class': 'mw-card' }, [
				E('div', { 'class': 'mw-card-head' }, [
					E('h3', { 'class': 'mw-card-title' }, _('Tier 1 · Explicit Policy Steering Rules (Highest Priority)')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() { withAppCatalog(function(cat) { self.openRuleModal(null, routeSvcs, pools, ipsets, presentPorts, wanUplinkPorts, cat, ispDb, function() { reload(true); }); }); }
					}, _('Add Rule'))
				]),
				E('div', { 'class': 'mw-filter-bar' }, [
					fRuleSearch,
					E('span', { 'class': 'mw-mono', 'style': 'font-size:11.5px;color:var(--mw-muted)' },
						_('Evaluated top-to-bottom before P2P, Auto-Pilot & Pools'))
				]),
				ruleTableSlot
			]);

			var proApCard = mw.buildAutopilotCard(apData, st, { mode: 'pro', onRefresh: reload });

			function triggerIspUpdate(ispId) {
				ui.showModal(_('Updating ISP CIDR Database'), [
					E('p', { 'class': 'spinning' }, _('Downloading and validating latest BGP/APNIC CIDR prefixes...'))
				]);
				mw.callUpdateIspDb(ispId).then(function(res) {
					ui.hideModal();
					if (res && (res.ok || res.partial_ok)) {
						ui.addNotification(null, E('p', _('ISP CIDR database updated successfully.')), 'info');
						reload(false);
					} else {
						ui.addNotification(null, E('p', (res && res.error) || _('ISP CIDR update failed (offline built-in pack remains active).')), 'error');
					}
				}, function(err) {
					ui.hideModal();
					ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
				});
			}

			var ispRows = ispDb.map(function(it) {
				var srcBadge = it.source === 'custom'
					? mw.badge(_('Updated / Custom'), 'good')
					: (it.source === 'builtin' ? mw.badge(_('Offline Built-in'), 'info') : mw.badge(_('Missing'), 'danger'));
				var updDate = it.mtime ? new Date(it.mtime * 1000).toISOString().slice(0, 10) : '-';
				return E('tr', {}, [
					E('td', {}, [ E('strong', {}, mw.ispLabel(it.id)), E('div', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted)' }, '@mwan_isp_' + it.id + '_v4') ]),
					E('td', { 'class': 'mw-mono' }, String(it.count || 0) + ' ' + _('prefixes')),
					E('td', {}, srcBadge),
					E('td', { 'class': 'mw-mono' }, updDate),
					E('td', {}, E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button', 'click': function() { triggerIspUpdate(it.id); } }, _('Update Online')),
						E('button', { 'class': 'btn cbi-button', 'click': function() { self.openIspImportModal(it, reload); } }, _('Manual Import')),
						it.has_custom ? E('button', {
							'class': 'btn cbi-button cbi-button-negative',
							'click': function() { mw.callResetIspDb(it.id).then(reload); }
						}, _('Reset')) : ''
					]))
				]);
			});

			var ispCard = E('div', { 'class': 'mw-card' }, [
				E('div', { 'class': 'mw-card-head' }, [
					E('h3', { 'class': 'mw-card-title' }, _('4. Built-in China ISP CIDR Database')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() { triggerIspUpdate('all'); }
					}, _('Update All ISPs Online'))
				]),
				E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:12px' },
					_('Offline aggregated China Telecom / Unicom / Mobile / CERNET / Mainland China prefixes ready out of the box. Reference any ISP directly inside a steering rule above; sets load on-demand into nftables interval tables.')),
				ispRows.length ? E('div', { 'class': 'mw-table-wrap' }, [
					E('table', { 'class': 'mw-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, _('ISP Database')),
							E('th', {}, _('Prefixes')),
							E('th', {}, _('Source')),
							E('th', {}, _('Updated')),
							E('th', {}, _('Actions'))
						])),
						E('tbody', {}, ispRows)
					])
				]) : E('div', { 'class': 'mw-empty' }, _('No built-in ISP CIDR files found.'))
			]);

			var ipsetRows = ipsets.map(function(is) {
				return E('tr', {}, [
					E('td', {}, [ E('strong', {}, is.name || is.id), E('div', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted)' }, is.id) ]),
					E('td', {}, mw.badge((is.family || 'ipv4').toUpperCase(), 'info')),
					E('td', { 'class': 'mw-mono' }, (is.entries || []).length + ' ' + _('entries')),
					E('td', {}, E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button', 'click': function() { self.openIpsetModal(is, function() { reload(true); }); } }, _('Edit')),
						E('button', { 'class': 'btn cbi-button cbi-button-negative', 'click': function() { mw.callDeleteIpset(is.id).then(function() { reload(true); }); } }, _('Delete'))
					]))
				]);
			});

			var ipsetCard = E('div', { 'class': 'mw-card' }, [
				E('div', { 'class': 'mw-card-head' }, [
					E('h3', { 'class': 'mw-card-title' }, _('5. Custom CIDR IP-Sets')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() { self.openIpsetModal(null, function() { reload(true); }); }
					}, _('Add IP-Set'))
				]),
				ipsetRows.length ? E('div', { 'class': 'mw-table-wrap' }, [
					E('table', { 'class': 'mw-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, _('IP-Set')),
							E('th', {}, _('Family')),
							E('th', {}, _('Entries')),
							E('th', {}, _('Actions'))
						])),
						E('tbody', {}, ipsetRows)
					])
				]) : E('div', { 'class': 'mw-empty' }, _('No custom IP-Sets defined yet. Use the built-in ISP databases above or add custom CIDR blocks for company/server subnets.'))
			]);

			var enabledRulesCnt = rules.filter(function(r) { return r.enabled; }).length;
			var totalIspPrefixes = ispDb.reduce(function(acc, it) { return acc + (Number(it.count) || 0); }, 0);
			var apSum = (apData && apData.summary) || {};
			var defPoolName = g.default_pool ? (poolNameMap[g.default_pool] || g.default_pool) : _('Main Table');

			var proNocStrip = E('div', { 'class': 'mw-noc-strip' }, [
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (enabledRulesCnt > 0 ? 'is-up' : '') }),
					E('span', {}, 'T1 RULES'),
					E('strong', {}, enabledRulesCnt + '/' + rules.length)
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (g.p2p_accel_enabled ? 'is-up' : '') }),
					E('span', {}, 'T2 P2P'),
					E('strong', {}, g.p2p_accel_enabled ? (g.p2p_accel_pool || 'ON') : 'OFF')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (g.autopilot_enabled ? 'is-up' : '') }),
					E('span', {}, 'T3 AUTOPILOT'),
					E('strong', {}, g.autopilot_enabled ? ((apSum.classified || 0) + ' ' + _('steered')) : 'OFF')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'T4 DEFAULT'),
					E('strong', {}, defPoolName)
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'ISP CIDRs'),
					E('strong', {}, mw.fmtCount(totalIspPrefixes))
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'IP-SETS'),
					E('strong', {}, String(ipsets.length))
				])
			]);

			var tierBar = E('div', { 'class': 'mw-tier-bar' }, [
				E('button', {
					'type': 'button',
					'class': 'mw-tier-step' + (proTab === 'rules' ? ' is-active' : ''),
					'click': function() { proTab = 'rules'; renderAll('pro'); }
				}, [
					E('span', { 'class': 'mw-tier-tag' }, 'TIER 1 →'),
					E('span', { 'class': 'mw-tier-name' }, _('Explicit Steering Rules')),
					E('span', { 'class': 'mw-tier-meta' }, enabledRulesCnt + ' ' + _('active') + ' · ' + _('Highest Priority'))
				]),
				E('button', {
					'type': 'button',
					'class': 'mw-tier-step' + (proTab === 'pools' ? ' is-active' : ''),
					'click': function() { proTab = 'pools'; renderAll('pro'); }
				}, [
					E('span', { 'class': 'mw-tier-tag' }, 'TIER 2 →'),
					E('span', { 'class': 'mw-tier-name' }, _('P2P / BT Aggregation')),
					E('span', { 'class': 'mw-tier-meta' }, g.p2p_accel_enabled ? (_('Pool:') + ' ' + (g.p2p_accel_pool || '-')) : _('Disabled'))
				]),
				E('button', {
					'type': 'button',
					'class': 'mw-tier-step' + (proTab === 'autopilot' ? ' is-active' : ''),
					'click': function() { proTab = 'autopilot'; renderAll('pro'); }
				}, [
					E('span', { 'class': 'mw-tier-tag' }, 'TIER 3a/3b →'),
					E('span', { 'class': 'mw-tier-name' }, _('Auto-Pilot & /24 Affinity')),
					E('span', { 'class': 'mw-tier-meta' }, g.autopilot_enabled ? ((apSum.classified || 0) + ' ' + _('routed')) : _('Standby'))
				]),
				E('button', {
					'type': 'button',
					'class': 'mw-tier-step' + (proTab === 'pools' ? ' is-active' : ''),
					'click': function() { proTab = 'pools'; renderAll('pro'); }
				}, [
					E('span', { 'class': 'mw-tier-tag' }, 'TIER 4'),
					E('span', { 'class': 'mw-tier-name' }, _('Pools & Persistence')),
					E('span', { 'class': 'mw-tier-meta' }, pools.length + ' ' + _('pools') + ' · ' + defPoolName)
				])
			]);

			var proWsDefs = [
				{ id: 'rules', label: _('Explicit Rules'), cnt: String(rules.length) },
				{ id: 'pools', label: _('Pools & P2P Agg'), cnt: String(pools.length) },
				{ id: 'autopilot', label: _('Auto-Pilot Matrix'), cnt: String(apSum.classified || 0) },
				{ id: 'sets', label: _('ISP CIDR & IP-Sets'), cnt: ispDb.length + '/' + ipsets.length }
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

			rootSlot.appendChild(E('div', { 'class': 'mw-header is-tiered' }, [
				E('div', { 'class': 'mw-header-top' }, [
					E('div', { 'class': 'mw-header-title' }, [
						E('div', { 'class': 'mw-eyebrow' }, _('Pro Mode · Policy Engine & Data Plane')),
						E('h2', {}, _('Multi-WAN Pools, App/Domain Rules & ISP Databases')),
						E('p', { 'class': 'mw-subtitle' },
							_('Combine dynamic sliding-timeout Session Persistence, 378-app & wildcard domain rules with Per-WAN Split DNS, built-in China ISP CIDRs, and P2P aggregation at 0% CPU FE hardware offload.'))
					]),
					E('div', { 'class': 'mw-header-pin' }, [ mw.buildModeToggle('pro', renderAll) ])
				]),
				E('div', { 'class': 'mw-header-bar' }, [
					E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openExportModal('full', 'json'); } }, _('Export Config')),
						E('button', { 'class': 'btn cbi-button', 'click': function() { mw.openImportModal(reload); } }, _('Import')),
						E('button', { 'class': 'btn cbi-button', 'click': function() { mw.showPreviewModal(); } }, _('Preview Ruleset'))
					]),
					E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button cbi-button-action', 'click': doApply }, _('Apply Now'))
					])
				])
			]));
			if (pendingBanner) rootSlot.appendChild(pendingBanner);
			rootSlot.appendChild(proNocStrip);
			rootSlot.appendChild(tierBar);
			rootSlot.appendChild(proWsBar);
			if (proTab === 'pools') {
				rootSlot.appendChild(poolCard);
				rootSlot.appendChild(p2pCard);
			} else if (proTab === 'autopilot') {
				rootSlot.appendChild(proApCard);
			} else if (proTab === 'sets') {
				rootSlot.appendChild(ispCard);
				rootSlot.appendChild(ipsetCard);
			} else {
				rootSlot.appendChild(ruleCard);
			}
		}

		renderAll(curMode);
		return rootSlot;
	}
});
