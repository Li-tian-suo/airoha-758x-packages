// SPDX-License-Identifier: GPL-2.0-only
'use strict';
'require view';
'require rpc';
'require ui';
'require dom';
'require poll';
'require airoha-ui.ui as ahui';

var callStatus = rpc.declare({
	object: 'luci.airoha-pon-bridge',
	method: 'status',
	expect: {}
});

var callPreview = rpc.declare({
	object: 'luci.airoha-pon-bridge',
	method: 'preview',
	params: ['config'],
	expect: {}
});

var callSaveConfig = rpc.declare({
	object: 'luci.airoha-pon-bridge',
	method: 'save_config',
	params: ['config'],
	expect: {}
});

var callApply = rpc.declare({
	object: 'luci.airoha-pon-bridge',
	method: 'apply',
	expect: {}
});

var callRollback = rpc.declare({
	object: 'luci.airoha-pon-bridge',
	method: 'rollback',
	expect: {}
});

var PB_CSS_VER = '20261222b';
var PB_CACHE_KEY = 'ah_pon_bridge_v1';

function ensureCss() {
	ahui.loadCss();
	var href = L.resource('airoha-pon-bridge/common.css') + '?v=' + PB_CSS_VER;
	var existing = document.getElementById('airoha-pon-bridge-css');
	if (existing) {
		if (existing.getAttribute('href') !== href)
			existing.setAttribute('href', href);
		return;
	}
	var link = document.createElement('link');
	link.id = 'airoha-pon-bridge-css';
	link.rel = 'stylesheet';
	link.href = href;
	document.head.appendChild(link);
}

function cloneObj(o) {
	return JSON.parse(JSON.stringify(o || {}));
}

function slugifyId(text, existingIds) {
	var base = String(text || 'br').toLowerCase().replace(/[^a-z0-9_]+/g, '_').replace(/^[^a-z]+/, '');
	if (!base)
		base = 'br';
	base = base.slice(0, 8);
	var cand = base;
	var n = 2;
	while (existingIds.indexOf(cand) >= 0) {
		var suf = String(n++);
		cand = base.slice(0, Math.max(1, 10 - suf.length)) + suf;
	}
	return cand;
}

function formatSpeed(port) {
	if (!port || !port.carrier)
		return _('Link Down');
	if (port.speed >= 10000)
		return '10G';
	if (port.speed >= 2500)
		return '2.5G';
	if (port.speed >= 1000)
		return '1G';
	if (port.speed > 0)
		return port.speed + 'M';
	return _('Link Up');
}

function formatBytes(n) {
	var v = Number(n || 0);
	if (v >= 1073741824)
		return (v / 1073741824).toFixed(2) + ' GiB';
	if (v >= 1048576)
		return (v / 1048576).toFixed(1) + ' MiB';
	if (v >= 1024)
		return (v / 1024).toFixed(1) + ' KiB';
	return v + ' B';
}

function translateIssue(item) {
	if (!item)
		return '';
	switch (item.code) {
	case 'MULTIWAN_ACTIVE':
		return _('Multi-WAN plugin is currently enabled. Disable Multi-WAN or configure L2 bridging inside Multi-WAN to avoid conflicting br-lan / pon0 management.');
	case 'LAN_LOCKOUT':
		return _('At least one LAN port must stay in br-lan so you are not locked out of LuCI/SSH (leave one port unassigned or enable the override option).');
	case 'DUP_UPLINK_BRIDGE':
		return _('Multiple bridges share the same uplink %s. Combine their LAN ports into a single bridge rule to avoid kernel -EBUSY.').format(item.uplink || '');
	case 'DUP_PORT_UNTAGGED':
		return _('LAN port %s is assigned untagged to multiple bridges.').format(item.port || '');
	case 'DUP_PORT_TAGGED':
		return _('Tagged VLAN port %s is assigned to multiple bridges.').format(item.token || '');
	case 'IPTV_CONFLICT':
		return item.vid != null
			? _('Bridge %s uses VLAN %s which is managed by active Airoha IPTV.').format(item.bridge || '', String(item.vid))
			: _('LAN port %s is already used by active Airoha IPTV.').format(item.port || '');
	case 'UNMANAGED_BRIDGE_CONFLICT':
		return _('Device %s is already enslaved in unmanaged bridge %s. Remove it in Network -> Interfaces -> Devices first.').format(item.device || '', item.owner || '');
	case 'UNMANAGED_VLAN_CONFLICT':
		return _('Unmanaged 802.1Q device %s conflicts with bridge %s. Remove it first.').format(item.device || '', item.bridge || '');
	case 'BRIDGE_NO_PORTS':
		return _('Bridge %s must have at least one downstream LAN port selected.').format(item.bridge || '');
	case 'BAD_BRIDGE_ID':
		return _('Invalid bridge ID. Use 1-10 lowercase letters, digits, or underscore starting with a letter.');
	case 'DUP_BRIDGE_ID':
		return _('Duplicate bridge ID "%s".').format(item.bridge || '');
	case 'BAD_VID':
		return _('Bridge %s has an invalid VLAN ID (expected 1-4094 or blank).').format(item.bridge || '');
	case 'BAD_PCP':
		return _('Bridge %s has an invalid 802.1p PCP priority (expected 0-7 or blank).').format(item.bridge || '');
	case 'BAD_PORT':
		return _('Bridge %s references unavailable LAN port %s.').format(item.bridge || '', item.port || '');
	case 'BAD_TAGGED_PORT':
		return _('Bridge %s has an invalid tagged port entry "%s" (expected lanX:vid).').format(item.bridge || '', item.token || '');
	case 'TAGGED_NEEDS_VID':
		return _('Bridge %s tagged port %s requires an explicit VLAN ID when uplink is transparent.').format(item.bridge || '', item.port || '');
	case 'NATIVE_WAN_CONFLICT':
		return _('Active interface "%s" still uses %s. Enable auto-disable or disable it manually to avoid DHCP/PPPoE interference.').format(item.iface || '', item.device || '');
	case 'BRIDGE_FW_ZONE_UNMANAGED':
		return _('Firewall wan-zone auto-binding is off. Ensure every pb_* bridge interface belongs to a firewall zone with Hardware Flow Offloading enabled, otherwise L2 bridging falls back to CPU.');
	case 'HW_OFFLOAD_DISABLED':
		return _('Firewall Software/Hardware Flow Offloading is currently disabled. Enable it for 0% CPU hardware L2 bridging.');
	case 'ITU_DSCP_UNMARKED':
		return _('OLT OMCI configured DSCP-to-Pbit mapping (unmarked=1) on a unicast GEM. Upstream L2 flows may safely fall back to CPU while downstream remains hardware-offloaded.');
	case 'NO_ACTIVE_BRIDGES':
		return _('PON L2 Bridge is enabled, but no bridge rules are enabled yet.');
	case 'UPLINK_TRANSPARENT_MIX':
		return _('Uplink %s mixes a transparent bridge with a VLAN-tagged bridge. Prefer separate VLAN bridges when possible.').format(item.uplink || '');
	default:
		return item.message || item.code || '';
	}
}

function hwReasonText(hw) {
	if (!hw)
		return '';
	switch (hw.reason) {
	case 'flowtable_bound':
		return _('All physical ports bound to HW flowtable');
	case 'ports_not_in_flowtable':
		return _('Missing in flowtable: %s').format((hw.missing_ports || []).join(', '));
	case 'hw_flowtable_inactive':
		return _('HW flowtable inactive');
	case 'fe_disabled':
		return _('PPE disabled');
	case 'pon_not_attached':
		return _('PON not attached to PPE');
	default:
		return hw.reason || '';
	}
}

function bridgesEqual(a, b) {
	if (!a || !b)
		return false;
	return JSON.stringify({
		id: a.id,
		enabled: !!a.enabled,
		name: a.name || '',
		uplink_dev: a.uplink_dev || 'pon0',
		vid: String(a.vid == null ? '' : a.vid),
		pcp: String(a.pcp == null ? '' : a.pcp),
		untagged_ports: a.untagged_ports || [],
		tagged_ports: a.tagged_ports || [],
		isolate: !!a.isolate,
		igmp_snooping: !!a.igmp_snooping
	}) === JSON.stringify({
		id: b.id,
		enabled: !!b.enabled,
		name: b.name || '',
		uplink_dev: b.uplink_dev || 'pon0',
		vid: String(b.vid == null ? '' : b.vid),
		pcp: String(b.pcp == null ? '' : b.pcp),
		untagged_ports: b.untagged_ports || [],
		tagged_ports: b.tagged_ports || [],
		isolate: !!b.isolate,
		igmp_snooping: !!b.igmp_snooping
	});
}

function pill(text, tone, noDot) {
	var cls = 'pb-pill' + (tone ? (' is-' + tone) : '') + (noDot ? ' no-dot' : '');
	return E('span', { 'class': cls }, text);
}

return view.extend({
	handleSaveApply: null,
	handleSave: null,
	handleReset: null,

	load: function() {
		ensureCss();
		var cached = ahui.cacheGet(PB_CACHE_KEY, 300000);
		if (cached && cached.ok)
			return Promise.resolve({ data: cached, fromCache: true });
		return callStatus().then(function(res) {
			if (res && res.ok)
				ahui.cacheSet(PB_CACHE_KEY, res);
			return { data: res, fromCache: false };
		});
	},

	getDiscoveredVlanItems: function() {
		var pon = (this.data && this.data.pon) || {};
		if (Array.isArray(pon.discovered_vlans))
			return pon.discovered_vlans;
		var seen = {};
		var out = [];
		((pon.data_path && pon.data_path.vlans) || []).forEach(function(v) {
			if (!seen[v]) {
				seen[v] = true;
				out.push({ vid: v, source: 'omci', iface: '' });
			}
		});
		(pon.existing_vlans || []).forEach(function(v) {
			if (!seen[v]) {
				seen[v] = true;
				out.push({ vid: v, source: 'uci_dev', iface: '' });
			}
		});
		return out;
	},

	vlanSourceLabel: function(item) {
		if (!item)
			return '';
		if (item.source === 'omci')
			return 'OLT OMCI';
		if (item.source === 'uci_iface' && item.iface)
			return _('Local %s').format(item.iface);
		return _('Local UCI');
	},

	detectPresetDefaults: function() {
		var ports = (this.data && this.data.ports) || [];
		var primary = 'lan1';
		var bestSpeed = -1;
		for (var i = 0; i < ports.length; i++) {
			if ((ports[i].speed || 0) > bestSpeed) {
				bestSpeed = ports[i].speed || 0;
				primary = ports[i].name;
			}
		}
		if (bestSpeed <= 0 && ports.length > 0)
			primary = ports[0].name;

		var secondary = null;
		if (ports.length >= 3) {
			for (var j = 0; j < ports.length; j++) {
				if (ports[j].name !== primary) {
					secondary = ports[j].name;
					break;
				}
			}
		}

		var items = this.getDiscoveredVlanItems();
		var vid1 = items.length > 0 ? String(items[0].vid) : '';
		var vid2 = items.length > 1 ? String(items[1].vid) : '';
		return {
			primary: primary,
			secondary: secondary,
			vid1: vid1,
			vid2: vid2
		};
	},

	applyPresetConfig: function(kind, opts) {
		var primary = opts.primary;
		var secondary = opts.secondary;
		var vid1 = String(opts.vid1 || '').trim();
		var vid2 = String(opts.vid2 || '').trim();

		this.selectedPreset = kind;
		this.draft.global.enabled = true;
		this.draft.global.manage_firewall = true;
		this.draft.global.ensure_hw_offload = true;
		this.draft.global.disable_native_wan = true;

		if (kind === 'broadband') {
			this.draft.bridges = [{
				id: 'internet',
				enabled: true,
				name: _('Broadband Bridge'),
				uplink_dev: 'pon0',
				vid: vid1,
				pcp: '',
				untagged_ports: [primary],
				tagged_ports: [],
				isolate: true,
				igmp_snooping: false
			}];
		} else if (kind === 'transparent') {
			this.draft.bridges = [{
				id: 'allpass',
				enabled: true,
				name: _('Full Transparent Bridge'),
				uplink_dev: 'pon0',
				vid: '',
				pcp: '',
				untagged_ports: [primary],
				tagged_ports: [],
				isolate: true,
				igmp_snooping: false
			}];
		} else if (kind === 'singleline') {
			this.draft.bridges = [
				{
					id: 'internet',
					enabled: true,
					name: _('Broadband Bridge'),
					uplink_dev: 'pon0',
					vid: vid1,
					pcp: '',
					untagged_ports: [primary],
					tagged_ports: [],
					isolate: true,
					igmp_snooping: false
				},
				{
					id: 'iptv',
					enabled: true,
					name: _('IPTV Tagged Mux'),
					uplink_dev: 'pon0',
					vid: vid2,
					pcp: '',
					untagged_ports: [],
					tagged_ports: [primary + ':' + vid2],
					isolate: true,
					igmp_snooping: true
				}
			];
		} else if (kind === 'dualport' && secondary) {
			this.draft.bridges = [
				{
					id: 'internet',
					enabled: true,
					name: _('Broadband Bridge'),
					uplink_dev: 'pon0',
					vid: vid1,
					pcp: '',
					untagged_ports: [primary],
					tagged_ports: [],
					isolate: true,
					igmp_snooping: false
				},
				{
					id: 'iptv',
					enabled: true,
					name: _('IPTV Dedicated Port'),
					uplink_dev: 'pon0',
					vid: vid2,
					pcp: '',
					untagged_ports: [secondary],
					tagged_ports: [],
					isolate: true,
					igmp_snooping: true
				}
			];
		}

		this.dirty = true;
		this.renderAll();
		ui.addNotification(null, E('p', {},
			_('Preset loaded into draft. Verify the VLAN IDs and LAN ports, then click "Save & Apply" to activate.')), 'info');
	},

	openPresetModal: function(kind) {
		var self = this;
		var def = this.detectPresetDefaults();
		if (kind === 'transparent') {
			this.applyPresetConfig('transparent', def);
			return;
		}
		var ports = (this.data && this.data.ports) || [
			{ name: 'lan1', speed: 0, carrier: false },
			{ name: 'lan2', speed: 0, carrier: false }
		];
		var vlanItems = this.getDiscoveredVlanItems();
		var needIptv = (kind === 'singleline' || kind === 'dualport');
		var needSecondPort = (kind === 'dualport');

		var fVid1 = E('input', {
			'type': 'text',
			'value': def.vid1,
			'placeholder': _('Enter your ISP broadband VLAN (1-4094)')
		});
		var fVid2 = E('input', {
			'type': 'text',
			'value': def.vid2,
			'placeholder': _('Enter your ISP IPTV VLAN (1-4094)')
		});
		var fPort1 = E('select', {}, ports.map(function(p) {
			return E('option', {
				'value': p.name,
				'selected': p.name === def.primary ? 'selected' : null
			}, p.name + ' (' + formatSpeed(p) + ')');
		}));
		var fPort2 = E('select', {}, ports.map(function(p) {
			return E('option', {
				'value': p.name,
				'selected': p.name === def.secondary ? 'selected' : null
			}, p.name + ' (' + formatSpeed(p) + ')');
		}));
		var errBox = E('div', { 'class': 'pb-banner is-danger', 'style': 'display:none;margin-bottom:0;' });

		function makeChips(targetInput) {
			if (!vlanItems.length)
				return null;
			return E('div', { 'class': 'pb-chip-row', 'style': 'margin-top:2px;' }, vlanItems.map(function(it) {
				return E('button', {
					'type': 'button',
					'class': 'pb-chip',
					'click': function() { targetInput.value = String(it.vid); }
				}, 'VLAN ' + it.vid + ' · ' + self.vlanSourceLabel(it));
			}));
		}

		var fields = [
			E('div', { 'class': 'pb-field' }, [
				E('label', {}, _('Broadband VLAN ID (ISP)')),
				fVid1,
				makeChips(fVid1),
				E('small', {}, _('ISP VLAN varies by region and carrier. Check your original ONT or click a detected VLAN above.'))
			]),
			E('div', { 'class': 'pb-field' }, [
				E('label', {}, _('Primary Bridge LAN Port')),
				fPort1,
				E('small', {}, _('Detached from br-lan to connect to your main router WAN port.'))
			])
		];
		if (needIptv) {
			fields.push(E('div', { 'class': 'pb-field' }, [
				E('label', {}, _('IPTV VLAN ID (ISP)')),
				fVid2,
				makeChips(fVid2),
				E('small', {}, _('Must differ from the broadband VLAN ID.'))
			]));
		}
		if (needSecondPort) {
			fields.push(E('div', { 'class': 'pb-field' }, [
				E('label', {}, _('Dedicated IPTV LAN Port')),
				fPort2,
				E('small', {}, _('Must differ from the broadband port and leave at least one port in br-lan.'))
			]));
		}

		var titles = {
			broadband: _('Configure Broadband Pure Bridge Preset'),
			singleline: _('Configure Internet + IPTV Single-Line Preset'),
			dualport: _('Configure Internet + Dedicated IPTV Preset')
		};

		self.modalOpen = true;
		ui.showModal(titles[kind] || _('Configure Bridge Preset'), [
			E('div', { 'class': 'ah-pb' }, [
				E('div', { 'class': 'pb-form' }, [
					errBox,
					E('div', { 'class': 'pb-form-grid' }, fields),
					E('div', { 'class': 'pb-modal-footer' }, [
						E('button', {
							'type': 'button',
							'class': 'pb-btn pb-btn-ghost',
							'click': function() {
								self.modalOpen = false;
								ui.hideModal();
							}
						}, _('Cancel')),
						E('button', {
							'type': 'button',
							'class': 'pb-btn pb-btn-primary',
							'click': function() {
								var v1 = fVid1.value.trim();
								if (!/^[0-9]+$/.test(v1) || Number(v1) < 1 || Number(v1) > 4094) {
									errBox.style.display = 'flex';
									errBox.textContent = _('Please enter a valid broadband VLAN ID (1-4094).');
									return;
								}
								var vid2 = fVid2.value.trim();
								if (needIptv) {
									if (!/^[0-9]+$/.test(vid2) || Number(vid2) < 1 || Number(vid2) > 4094) {
										errBox.style.display = 'flex';
										errBox.textContent = _('Please enter a valid IPTV VLAN ID (1-4094).');
										return;
									}
									if (Number(v1) === Number(vid2)) {
										errBox.style.display = 'flex';
										errBox.textContent = _('Broadband VLAN ID and IPTV VLAN ID must be different.');
										return;
									}
								}
								if (needSecondPort && fPort1.value === fPort2.value) {
									errBox.style.display = 'flex';
									errBox.textContent = _('Broadband port and dedicated IPTV port must be different.');
									return;
								}
								self.modalOpen = false;
								ui.hideModal();
								self.applyPresetConfig(kind, {
									primary: fPort1.value,
									secondary: needSecondPort ? fPort2.value : null,
									vid1: String(Number(v1)),
									vid2: needIptv ? String(Number(vid2)) : ''
								});
							}
						}, _('Load into Draft'))
					])
				])
			])
		]);
	},

	refreshStatus: function(resetDraft) {
		var self = this;
		if (self._refreshInFlight)
			return self._refreshInFlight;
		self._refreshInFlight = callStatus().then(function(res) {
			if (res && res.ok) {
				ahui.cacheSet(PB_CACHE_KEY, res);
				self.data = res;
				if (resetDraft || !self.dirty) {
					self.draft = cloneObj(res.config);
					self.dirty = false;
					self.selectedPreset = null;
				}
				self.renderAll();
			}
		}).catch(function() {}).finally(function() {
			self._refreshInFlight = null;
		});
		return self._refreshInFlight;
	},

	schedulePostApplyRefreshes: function() {
		var self = this;
		window.setTimeout(function() { self.refreshStatus(false); }, 3500);
		window.setTimeout(function() { self.refreshStatus(false); }, 7000);
	},

	doSaveAndApply: function() {
		var self = this;
		if (self.busy)
			return;
		self.busy = true;
		self.renderAll();

		callSaveConfig(self.draft).then(function(sres) {
			if (!sres || !sres.ok) {
				var msgs = (sres && sres.errors && sres.errors.length)
					? sres.errors.map(translateIssue)
					: [sres && sres.error ? sres.error : _('Failed to save configuration')];
				ui.addNotification(_('Validation Failed'), E('ul', {}, msgs.map(function(m) {
					return E('li', {}, m);
				})), 'error');
				self.busy = false;
				self.renderAll();
				return;
			}
			return callApply().then(function(ares) {
				self.busy = false;
				if (!ares || !ares.ok) {
					var emsgs = (ares && ares.errors && ares.errors.length)
						? ares.errors.map(translateIssue)
						: [_('Failed to apply bridge configuration')];
					ui.addNotification(_('Apply Failed'), E('ul', {}, emsgs.map(function(m) {
						return E('li', {}, m);
					})), 'error');
					self.refreshStatus(false);
					return;
				}
				self.dirty = false;
				self.selectedPreset = null;
				ui.addNotification(null, E('p', {},
					ares.enabled
						? _('PON L2 Bridge configuration applied. Network and firewall are reloading; hardware flowtable status will refresh automatically.')
						: _('PON L2 Bridge disabled and managed network/firewall changes have been cleaned up.')), 'info');
				self.refreshStatus(true);
				self.schedulePostApplyRefreshes();
			});
		}).catch(function(err) {
			self.busy = false;
			ui.addNotification(_('Error'), E('p', {}, String(err)), 'error');
			self.renderAll();
		});
	},

	doRollback: function() {
		var self = this;
		if (self.busy)
			return;
		self.modalOpen = true;
		ui.showModal(_('Confirm Rollback'), [
			E('div', { 'class': 'ah-pb' }, [
				E('p', { 'class': 'pb-subtitle', 'style': 'color:var(--pb-text);' },
					_('This will disable PON L2 Bridge, remove all pb_* managed bridges/interfaces, and restore br-lan ports, firewall settings, and disabled WAN interfaces from the saved snapshot.')),
				E('div', { 'class': 'pb-modal-footer' }, [
					E('button', {
						'type': 'button',
						'class': 'pb-btn pb-btn-ghost',
						'click': function() {
							self.modalOpen = false;
							ui.hideModal();
						}
					}, _('Cancel')),
					E('button', {
						'type': 'button',
						'class': 'pb-btn pb-btn-danger',
						'click': function() {
							self.modalOpen = false;
							ui.hideModal();
							self.busy = true;
							self.renderAll();
							callRollback().then(function() {
								self.busy = false;
								self.dirty = false;
								self.selectedPreset = null;
								ui.addNotification(null, E('p', {},
									_('Original network and firewall configuration restored. Reloading services...')), 'info');
								self.refreshStatus(true);
								self.schedulePostApplyRefreshes();
							}).catch(function(err) {
								self.busy = false;
								ui.addNotification(_('Error'), E('p', {}, String(err)), 'error');
								self.renderAll();
							});
						}
					}, _('Restore Original Config'))
				])
			])
		]);
	},

	openPreviewModal: function() {
		var self = this;
		self.modalOpen = true;
		ui.showModal(_('Preview Generated Configuration'), [
			E('div', { 'class': 'ah-pb' }, [
				E('p', { 'class': 'spinning' }, _('Compiling UCI network and firewall plan...'))
			])
		]);

		callPreview(self.draft).then(function(res) {
			var body = [];
			if (res.errors && res.errors.length) {
				body.push(E('div', { 'class': 'pb-banner is-danger' }, [
					E('div', { 'class': 'pb-banner-body' }, [
						E('div', { 'class': 'pb-banner-title' }, _('Validation Errors')),
						E('ul', { 'style': 'margin:4px 0 0 18px;padding:0;' }, res.errors.map(function(e) {
							return E('li', {}, translateIssue(e));
						}))
					])
				]));
			}
			if (res.warnings && res.warnings.length) {
				body.push(E('div', { 'class': 'pb-banner is-warn' }, [
					E('div', { 'class': 'pb-banner-body' }, [
						E('div', { 'class': 'pb-banner-title' }, _('Warnings')),
						E('ul', { 'style': 'margin:4px 0 0 18px;padding:0;' }, res.warnings.map(function(w) {
							return E('li', {}, translateIssue(w));
						}))
					])
				]));
			}

			var plan = res.plan || {};
			var lines = [];
			lines.push('# /etc/config/network (managed devices)');
			(plan.devices || []).forEach(function(d) {
				lines.push('config device ' + d.id);
				lines.push('  option type ' + d.type);
				lines.push('  option name ' + d.name);
				if (d.ifname)
					lines.push('  option ifname ' + d.ifname);
				if (d.vid)
					lines.push('  option vid ' + d.vid);
				if (d.egress_qos_mapping && d.egress_qos_mapping.length)
					lines.push('  list egress_qos_mapping ' + d.egress_qos_mapping.join(', '));
				if (d.ports && d.ports.length)
					d.ports.forEach(function(p) { lines.push('  list ports ' + p); });
				if (d.vlan_filtering != null)
					lines.push('  option vlan_filtering ' + d.vlan_filtering);
				if (d.igmp_snooping != null)
					lines.push('  option igmp_snooping ' + d.igmp_snooping);
				lines.push('');
			});
			lines.push('# /etc/config/network (managed bridge interfaces)');
			(plan.interfaces || []).forEach(function(it) {
				lines.push('config interface ' + it.id);
				lines.push('  option proto ' + it.proto);
				lines.push('  option device ' + it.device);
				lines.push('  option auto ' + it.auto);
				lines.push('');
			});
			lines.push('# Management br-lan physical ports kept: ' + ((plan.lan_ports || []).join(', ') || '(none)'));
			lines.push('# Firewall wan zone additions: ' + ((plan.wan_zone_ifaces || []).join(', ') || '(none)'));
			lines.push('# Firewall HW flow offloading: ' + (plan.ensure_hw_offload ? 'force flow_offloading=1 & flow_offloading_hw=1' : 'unchanged'));
			lines.push('# Native WAN interfaces to disable: ' + ((plan.disable_ifaces || []).join(', ') || '(none)'));
			lines.push('# Isolated downstream bridge ports: ' + ((plan.isolated_ports || []).join(', ') || '(none)'));
			lines.push('# Hardware IPTV multicast (IGMP snooping): ' + (plan.need_mcast_hw ? 'enabled' : 'not required'));

			body.push(E('pre', { 'class': 'pb-code' }, lines.join('\n')));

			var footerBtns = [
				E('button', {
					'type': 'button',
					'class': 'pb-btn pb-btn-ghost',
					'click': function() {
						self.modalOpen = false;
						ui.hideModal();
					}
				}, _('Close'))
			];
			if (res.ok) {
				footerBtns.push(E('button', {
					'type': 'button',
					'class': 'pb-btn pb-btn-primary',
					'click': function() {
						self.modalOpen = false;
						ui.hideModal();
						self.doSaveAndApply();
					}
				}, _('Save & Apply Now')));
			}
			body.push(E('div', { 'class': 'pb-modal-footer' }, footerBtns));

			ui.showModal(_('Preview Generated Configuration'), [ E('div', { 'class': 'ah-pb' }, body) ]);
		}).catch(function(err) {
			self.modalOpen = false;
			ui.hideModal();
			ui.addNotification(_('Error'), E('p', {}, String(err)), 'error');
		});
	},

	openBridgeModal: function(editIdx, prefill) {
		var self = this;
		var isEdit = (editIdx != null && editIdx >= 0);
		var existingIds = (self.draft.bridges || []).map(function(b, idx) {
			return idx === editIdx ? '' : b.id;
		});
		var src = isEdit ? cloneObj(self.draft.bridges[editIdx]) : Object.assign({
			id: slugifyId((prefill && prefill.id) || 'br', existingIds),
			enabled: true,
			name: (prefill && prefill.name) || '',
			uplink_dev: 'pon0',
			vid: (prefill && prefill.vid != null) ? String(prefill.vid) : '',
			pcp: '',
			untagged_ports: [],
			tagged_ports: [],
			isolate: true,
			igmp_snooping: false
		}, prefill || {});

		var ports = (self.data && self.data.ports) || [
			{ name: 'lan1', speed: 0, carrier: false },
			{ name: 'lan2', speed: 0, carrier: false },
			{ name: 'lan3', speed: 0, carrier: false },
			{ name: 'lan4', speed: 0, carrier: false }
		];
		var detectedVlans = self.getDiscoveredVlanItems();
		var taggedList = (src.tagged_ports || []).slice();

		var idInput = E('input', { 'type': 'text', 'value': src.id || '', 'placeholder': 'internet' });
		var nameInput = E('input', { 'type': 'text', 'value': src.name || '', 'placeholder': _('e.g. Broadband Bridge') });
		var uplinkInput = E('input', { 'type': 'text', 'value': src.uplink_dev || 'pon0', 'placeholder': 'pon0' });
		var vidInput = E('input', { 'type': 'text', 'value': src.vid || '', 'placeholder': _('1-4094 (blank = transparent)') });
		var pcpInput = E('input', { 'type': 'text', 'value': src.pcp || '', 'placeholder': _('0-7 (optional)') });
		var enCheck = E('input', { 'type': 'checkbox', 'checked': src.enabled ? 'checked' : null });
		var isoCheck = E('input', { 'type': 'checkbox', 'checked': src.isolate ? 'checked' : null });
		var igmpCheck = E('input', { 'type': 'checkbox', 'checked': src.igmp_snooping ? 'checked' : null });

		var untaggedChecks = {};
		var untaggedWrap = E('div', { 'class': 'pb-port-checks' }, ports.map(function(p) {
			var cb = E('input', {
				'type': 'checkbox',
				'checked': (src.untagged_ports || []).indexOf(p.name) >= 0 ? 'checked' : null
			});
			untaggedChecks[p.name] = cb;
			return E('label', { 'class': 'pb-port-check' }, [
				cb,
				E('span', { 'class': 'pb-mono' }, p.name),
				pill(formatSpeed(p), p.carrier ? 'good' : '', true)
			]);
		}));

		var tagPortSel = E('select', { 'style': 'width:auto;min-width:96px;' },
			ports.map(function(p) { return E('option', { 'value': p.name }, p.name); })
		);
		var tagVidInput = E('input', {
			'type': 'text',
			'style': 'width:110px;',
			'value': src.vid || '',
			'placeholder': _('VLAN ID')
		});
		var tagChipsEl = E('div', { 'class': 'pb-chip-row', 'style': 'margin-top:4px;' });
		var errBox = E('div', { 'class': 'pb-banner is-danger', 'style': 'display:none;margin-bottom:0;' });

		function renderTagChips() {
			dom.content(tagChipsEl, taggedList.length ? taggedList.map(function(tok, idx) {
				return E('span', { 'class': 'pb-tag-pill' }, [
					tok,
					E('button', {
						'type': 'button',
						'title': _('Remove'),
						'click': function() {
							taggedList.splice(idx, 1);
							renderTagChips();
						}
					}, '×')
				]);
			}) : E('small', {}, _('No tagged LAN ports added.')));
		}
		renderTagChips();

		vidInput.addEventListener('input', function() {
			if (!tagVidInput.value.trim())
				tagVidInput.value = vidInput.value.trim();
		});

		var vidFieldChildren = [
			E('label', {}, _('Uplink VLAN ID')),
			vidInput
		];
		if (detectedVlans.length) {
			vidFieldChildren.push(E('div', { 'class': 'pb-chip-row', 'style': 'margin-top:2px;' }, [
				E('small', {}, _('Detected VLANs:'))
			].concat(detectedVlans.map(function(it) {
				return E('button', {
					'type': 'button',
					'class': 'pb-chip',
					'click': function() {
						vidInput.value = String(it.vid);
						if (!tagVidInput.value.trim())
							tagVidInput.value = String(it.vid);
						if (!nameInput.value.trim())
							nameInput.value = 'VLAN ' + it.vid;
					}
				}, 'VLAN ' + it.vid + ' · ' + self.vlanSourceLabel(it));
			}))));
		}
		vidFieldChildren.push(E('small', {}, _('Leave blank for full transparent pass-through (all VLANs).')));

		self.modalOpen = true;
		ui.showModal(isEdit ? _('Edit Bridge Rule') : _('Add Bridge Rule'), [
			E('div', { 'class': 'ah-pb' }, [
				E('div', { 'class': 'pb-form' }, [
					errBox,
					E('div', { 'class': 'pb-form-grid' }, [
						E('div', { 'class': 'pb-field' }, [
							E('label', {}, _('Bridge ID')),
							idInput,
							E('small', {}, _('1-10 lowercase letters, digits or underscore (creates br-pb_<id>).'))
						]),
						E('div', { 'class': 'pb-field' }, [
							E('label', {}, _('Display Name')),
							nameInput,
							E('small', {}, _('Friendly label shown in the bridge table.'))
						])
					]),
					E('div', { 'class': 'pb-form-grid' }, [
						E('div', { 'class': 'pb-field' }, [
							E('label', {}, _('Uplink Device')),
							uplinkInput,
							E('small', {}, _('Usually pon0 for Airoha AN7581/AN7583 optical uplink.'))
						]),
						E('div', { 'class': 'pb-field' }, vidFieldChildren),
						E('div', { 'class': 'pb-field' }, [
							E('label', {}, _('802.1p Priority (PCP)')),
							pcpInput,
							E('small', {}, _('Optional egress QoS mapping (0-7), e.g. 0 or 4.'))
						])
					]),
					E('div', { 'class': 'pb-field' }, [
						E('label', {}, _('Untagged Downstream LAN Ports (Stripped / Access)')),
						untaggedWrap,
						E('small', {}, _('Selected ports are detached from br-lan and connected directly to this bridge (e.g. main router WAN port).'))
					]),
					E('div', { 'class': 'pb-field' }, [
						E('label', {}, _('Tagged Downstream LAN Ports (Single-Line Multiplexing)')),
						E('div', { 'class': 'pb-tag-editor' }, [
							tagPortSel,
							E('span', { 'class': 'pb-mono' }, ':'),
							tagVidInput,
							E('button', {
								'type': 'button',
								'class': 'pb-btn pb-btn-ghost pb-btn-sm',
								'click': function() {
									var lp = tagPortSel.value;
									var lv = (tagVidInput.value || vidInput.value || '').trim();
									if (!/^[0-9]+$/.test(lv) || Number(lv) < 1 || Number(lv) > 4094) {
										errBox.style.display = 'flex';
										errBox.textContent = _('Enter a valid VLAN ID (1-4094) for the tagged LAN port.');
										return;
									}
									errBox.style.display = 'none';
									var tok = lp + ':' + Number(lv);
									if (taggedList.indexOf(tok) < 0) {
										taggedList.push(tok);
										renderTagChips();
									}
								}
							}, _('Add Tagged Port'))
						]),
						tagChipsEl,
						E('small', {}, _('Creates <lanX>.<vid> so one cable can carry Internet untagged + IPTV tagged (or keep a port in br-lan while trunking a VLAN).'))
					]),
					E('div', { 'class': 'pb-opt-grid' }, [
						E('label', { 'class': 'pb-opt-item' }, [
							enCheck,
							E('div', { 'class': 'pb-opt-body' }, [
								E('div', { 'class': 'pb-opt-title' }, _('Enable this bridge rule')),
								E('div', { 'class': 'pb-opt-desc' }, _('Uncheck to keep the rule saved without activating it.'))
							])
						]),
						E('label', { 'class': 'pb-opt-item' }, [
							igmpCheck,
							E('div', { 'class': 'pb-opt-body' }, [
								E('div', { 'class': 'pb-opt-title' }, _('IGMP Snooping & IPTV HW Multicast')),
								E('div', { 'class': 'pb-opt-desc' }, _('Recommended for IPTV bridges; sets igmp_snooping=1 and enables IGMP snooping.'))
							])
						]),
						E('label', { 'class': 'pb-opt-item' }, [
							isoCheck,
							E('div', { 'class': 'pb-opt-body' }, [
								E('div', { 'class': 'pb-opt-title' }, _('Downstream Port Isolation')),
								E('div', { 'class': 'pb-opt-desc' }, _('Isolates multiple downstream LAN ports on the same bridge from each other.'))
							])
						])
					]),
					E('div', { 'class': 'pb-modal-footer' }, [
						E('button', {
							'type': 'button',
							'class': 'pb-btn pb-btn-ghost',
							'click': function() {
								self.modalOpen = false;
								ui.hideModal();
							}
						}, _('Cancel')),
						E('button', {
							'type': 'button',
							'class': 'pb-btn pb-btn-primary',
							'click': function() {
								var bid = idInput.value.trim();
								if (!/^[a-z][a-z0-9_]{0,9}$/.test(bid)) {
									errBox.style.display = 'flex';
									errBox.textContent = _('Invalid bridge ID. Use 1-10 lowercase letters, digits, or underscore starting with a letter.');
									return;
								}
								if (existingIds.indexOf(bid) >= 0) {
									errBox.style.display = 'flex';
									errBox.textContent = _('Duplicate bridge ID "%s".').format(bid);
									return;
								}
								var vidStr = vidInput.value.trim();
								if (vidStr !== '' && (!/^[0-9]+$/.test(vidStr) || Number(vidStr) < 1 || Number(vidStr) > 4094)) {
									errBox.style.display = 'flex';
									errBox.textContent = _('Bridge %s has an invalid VLAN ID (expected 1-4094 or blank).').format(bid);
									return;
								}
								var pcpStr = pcpInput.value.trim();
								if (pcpStr !== '' && !/^[0-7]$/.test(pcpStr)) {
									errBox.style.display = 'flex';
									errBox.textContent = _('Bridge %s has an invalid 802.1p PCP priority (expected 0-7 or blank).').format(bid);
									return;
								}
								var selUntagged = [];
								Object.keys(untaggedChecks).forEach(function(pk) {
									if (untaggedChecks[pk].checked)
										selUntagged.push(pk);
								});
								if (selUntagged.length === 0 && taggedList.length === 0) {
									errBox.style.display = 'flex';
									errBox.textContent = _('Bridge %s must have at least one downstream LAN port selected.').format(bid);
									return;
								}

								var entry = {
									id: bid,
									enabled: !!enCheck.checked,
									name: nameInput.value.trim() || bid,
									uplink_dev: uplinkInput.value.trim() || 'pon0',
									vid: vidStr,
									pcp: pcpStr,
									untagged_ports: selUntagged,
									tagged_ports: taggedList.slice(),
									isolate: !!isoCheck.checked,
									igmp_snooping: !!igmpCheck.checked
								};
								if (isEdit)
									self.draft.bridges[editIdx] = entry;
								else
									self.draft.bridges.push(entry);
								self.dirty = true;
								self.selectedPreset = null;
								self.modalOpen = false;
								ui.hideModal();
								self.renderAll();
							}
						}, isEdit ? _('Update Rule') : _('Add Rule'))
					])
				])
			])
		]);
	},

	renderAlerts: function() {
		var nodes = [];
		var d = this.data || {};
		if (d.multiwan && d.multiwan.enabled) {
			nodes.push(E('div', { 'class': 'pb-banner is-danger' }, [
				E('div', { 'class': 'pb-banner-body' }, [
					E('div', { 'class': 'pb-banner-title' }, _('Multi-WAN Conflict Detected')),
					E('div', {}, [
						_('luci-app-airoha-multiwan is currently enabled and manages br-lan / pon0. Use Multi-WAN for bridging or disable it before activating this plugin. '),
						E('a', { 'href': L.url('admin/network/airoha-multiwan/services') }, _('Open Multi-WAN'))
					])
				])
			]));
		}
		if (this.dirty) {
			nodes.push(E('div', { 'class': 'pb-banner is-info' }, [
				E('div', { 'class': 'pb-banner-body' }, [
					E('div', { 'class': 'pb-banner-title' }, _('Unsaved Changes')),
					E('div', {}, _('Review your bridge rules below, then click "Preview Plan" or "Save & Apply" to activate.'))
				])
			]));
		}
		var val = d.validation || {};
		if (!this.dirty) {
			(val.errors || []).forEach(function(e) {
				if (e.code === 'MULTIWAN_ACTIVE')
					return;
				nodes.push(E('div', { 'class': 'pb-banner is-danger' }, [
					E('div', { 'class': 'pb-banner-body' }, [
						E('div', { 'class': 'pb-banner-title' }, _('Validation Error')),
						E('div', {}, translateIssue(e))
					])
				]));
			});
			(val.warnings || []).forEach(function(w) {
				nodes.push(E('div', { 'class': 'pb-banner is-warn' }, [
					E('div', { 'class': 'pb-banner-body' }, [
						E('div', { 'class': 'pb-banner-title' }, _('Notice')),
						E('div', {}, translateIssue(w))
					])
				]));
			});
			var swFallbacks = (d.bridges || []).filter(function(b) { return b.accel === 'sw_bridge'; });
			if (swFallbacks.length > 0) {
				nodes.push(E('div', { 'class': 'pb-banner is-warn' }, [
					E('div', { 'class': 'pb-banner-body' }, [
						E('div', { 'class': 'pb-banner-title' }, _('Hardware Bridge Offload Incomplete')),
						E('div', {}, swFallbacks.map(function(b) {
							return b.name + ' (' + hwReasonText(b.hw) + ')';
						}).join('; '))
					])
				]));
			}
		}
		return nodes.length ? E('div', {}, nodes) : null;
	},

	renderKpiStrip: function() {
		var d = this.data || {};
		var pon = d.pon || {};
		var dp = pon.data_path || {};
		var fe = (d.fe && d.fe.state) || {};
		var ft = d.flowtables || {};
		var ports = d.ports || [];

		var upPorts = ports.filter(function(p) { return p.carrier; });
		var hwReady = !!(ft.hw_offload && (!fe.available || (fe.enabled && fe.bindings > 0)));
		var bridgeCount = (d.fe && d.fe.flows && d.fe.flows.bridge_count) || fe.bridge_flows || 0;
		var mcastOn = !!(d.fe && d.fe.mcast_hw);

		var ponSub = (pon.in_flowtable ? _('In Flowtable') : _('Not in FT')) +
			' · ' + formatBytes(pon.rx_bytes) + ' / ' + formatBytes(pon.tx_bytes) +
			(dp.available && dp.paths > 0 ? (' · ' + _('%d unicast / %d multicast').format(dp.unicast_paths || 0, dp.mcast_paths || 0)) : '');

		var feSub = (ft.hw_offload ? _('HW Active') : _('HW Inactive')) +
			(fe.available ? (' · ' + _('Bindings %d').format(fe.bindings || 0) + ' · ' + _('Total %d').format(fe.flows || 0)) : '');

		var portSub = upPorts.length
			? upPorts.map(function(p) { return p.name + ' (' + formatSpeed(p) + ' · ' + (p.master || _('Unassigned')) + ')'; }).join(', ')
			: _('No LAN link detected');

		return E('div', { 'class': 'pb-kpi-grid' }, [
			E('div', { 'class': 'pb-kpi ' + (pon.carrier ? 'is-good' : 'is-warn') }, [
				E('div', { 'class': 'pb-kpi-head' }, [
					E('span', { 'class': 'pb-kpi-label' }, _('PON Optical Uplink')),
					pill(pon.exists ? (pon.carrier ? _('Link UP') : _('Link DOWN')) : _('Absent'), pon.carrier ? 'good' : 'warn')
				]),
				E('div', { 'class': 'pb-kpi-value' }, 'pon0'),
				E('div', { 'class': 'pb-kpi-sub' }, ponSub)
			]),
			E('div', { 'class': 'pb-kpi ' + (hwReady ? 'is-good' : 'is-warn') }, [
				E('div', { 'class': 'pb-kpi-head' }, [
					E('span', { 'class': 'pb-kpi-label' }, _('PPE Hardware Offload')),
					pill(hwReady ? _('HW Ready') : _('Not Ready'), hwReady ? 'good' : 'warn')
				]),
				E('div', { 'class': 'pb-kpi-value' }, _('%d bridge flows').format(bridgeCount)),
				E('div', { 'class': 'pb-kpi-sub' }, feSub)
			]),
			E('div', { 'class': 'pb-kpi ' + (mcastOn ? 'is-info' : '') }, [
				E('div', { 'class': 'pb-kpi-head' }, [
					E('span', { 'class': 'pb-kpi-label' }, _('IPTV HW Multicast')),
					pill(mcastOn ? _('Enabled') : _('Disabled'), mcastOn ? 'info' : '')
				]),
				E('div', { 'class': 'pb-kpi-value' }, mcastOn ? 'IGMP snooping' : 'mcast_hw=0'),
				E('div', { 'class': 'pb-kpi-sub' }, _('L2 IGMP snooping hardware replication'))
			]),
			E('div', { 'class': 'pb-kpi ' + (upPorts.length > 0 ? 'is-accent' : '') }, [
				E('div', { 'class': 'pb-kpi-head' }, [
					E('span', { 'class': 'pb-kpi-label' }, _('Physical LAN Ports')),
					pill(_('%d LAN ports').format(ports.length), 'accent', true)
				]),
				E('div', { 'class': 'pb-kpi-value' }, upPorts.length + ' / ' + ports.length + ' UP'),
				E('div', { 'class': 'pb-kpi-sub' }, portSub)
			])
		]);
	},

	renderPresetsAndPorts: function() {
		var self = this;
		var d = this.data || {};
		var ports = d.ports || [];
		var def = this.detectPresetDefaults();
		var detectedVlans = this.getDiscoveredVlanItems();

		var presets = [
			{
				id: 'broadband',
				title: _('Broadband Pure Bridge'),
				badge: 'L2 ASIC',
				tone: 'good',
				desc: _('Bridge your ISP broadband VLAN untagged to a LAN port (e.g. %s) for main router PPPoE/DHCP dialing while keeping remaining ports in br-lan.').format(def.primary)
			},
			{
				id: 'transparent',
				title: _('Full Transparent Bridge'),
				badge: _('Transparent'),
				tone: 'accent',
				desc: _('Pass raw pon0 (all VLANs intact) straight to %s so your main router handles all local ISP VLAN tags without configuring VLAN IDs here.').format(def.primary)
			},
			{
				id: 'singleline',
				title: _('Internet + IPTV Single-Line'),
				badge: _('Trunk'),
				tone: 'info',
				desc: _('Carry broadband VLAN untagged + IPTV VLAN tagged over one port (%s) with IGMP snooping & IGMP snooping.').format(def.primary)
			}
		];
		if (def.secondary) {
			presets.push({
				id: 'dualport',
				title: _('Internet + Dedicated IPTV'),
				badge: 'L2 ASIC',
				tone: 'good',
				desc: _('Bridge broadband VLAN to %s and IPTV VLAN to %s separately with hardware multicast enabled while keeping management ports safe.').format(def.primary, def.secondary)
			});
		}

		var presetCards = presets.map(function(p) {
			var sel = self.selectedPreset === p.id;
			return E('button', {
				'type': 'button',
				'class': 'pb-mode-card' + (sel ? ' is-selected' : ''),
				'click': function() { self.openPresetModal(p.id); }
			}, [
				E('div', { 'class': 'pb-mode-head' }, [
					E('span', { 'class': 'pb-mode-title' }, p.title),
					pill(p.badge, p.tone, true)
				]),
				E('span', { 'class': 'pb-mode-desc' }, p.desc)
			]);
		});

		var vlanStrip = E('div', { 'class': 'pb-strip-row' }, [
			E('span', { 'class': 'pb-strip-label' }, _('Detected PON VLANs (OLT OMCI / Local Config):'))
		].concat(detectedVlans.length ? detectedVlans.map(function(it) {
			return E('button', {
				'type': 'button',
				'class': 'pb-chip',
				'title': _('Click to create a bridge rule for this VLAN'),
				'click': function() {
					self.openBridgeModal(-1, { id: 'v' + it.vid, name: 'VLAN ' + it.vid, vid: String(it.vid) });
				}
			}, '+ VLAN ' + it.vid + ' (' + self.vlanSourceLabel(it) + ')');
		}) : [ E('span', { 'class': 'pb-card-desc', 'style': 'margin:0;' }, _('No VLAN reported by OLT OMCI or local config (normal for EPON / TR-069); enter your ISP VLAN manually.')) ]));

		var portStrip = E('div', { 'class': 'pb-port-grid' }, ports.map(function(p) {
			var masterLabel = p.master || _('Unassigned');
			var isPb = masterLabel.indexOf('br-pb_') === 0;
			return E('div', { 'class': 'pb-port-box' + (p.carrier ? ' is-up' : '') }, [
				E('div', { 'class': 'pb-port-top' }, [
					E('span', { 'class': 'pb-port-name' }, [
						E('span', { 'class': 'pb-led' + (p.carrier ? ' is-up' : '') }),
						p.name
					]),
					pill(formatSpeed(p), p.carrier ? 'good' : '', true)
				]),
				E('div', { 'class': 'pb-port-bot' }, [
					E('span', { 'class': 'pb-port-master' + (isPb ? ' is-pb' : '') }, masterLabel),
					E('span', {
						'class': 'pb-pill no-dot' + (p.in_flowtable ? ' is-good' : ''),
						'title': p.in_flowtable ? _('Bound in HW flowtable') : _('Not in HW flowtable')
					}, 'FT')
				])
			]);
		}));

		return E('div', { 'class': 'pb-card' }, [
			E('div', { 'class': 'pb-card-head' }, [
				E('div', {}, [
					E('h3', { 'class': 'pb-card-title' }, _('Quick Bridge Presets & Port Topology')),
					E('p', { 'class': 'pb-card-desc' }, _('Pick a one-click topology template or click a detected VLAN below, then inspect live physical port & flowtable bindings.'))
				])
			]),
			E('div', { 'class': 'pb-mode-grid' }, presetCards),
			vlanStrip,
			portStrip
		]);
	},

	renderBridgeTable: function() {
		var self = this;
		var liveById = {};
		((this.data && this.data.bridges) || []).forEach(function(b) { liveById[b.id] = b; });
		var savedById = {};
		((this.data && this.data.config && this.data.config.bridges) || []).forEach(function(b) { savedById[b.id] = b; });

		var rows = (this.draft.bridges || []).map(function(b, idx) {
			var live = liveById[b.id];
			var sameAsSaved = !self.dirty && savedById[b.id] && bridgesEqual(b, savedById[b.id]);
			var accelBadge;
			if (!b.enabled) {
				accelBadge = pill(_('Disabled'), '');
			} else if (!sameAsSaved || !self.draft.global.enabled) {
				accelBadge = pill(self.draft.global.enabled ? _('Pending Apply') : _('Standby'), 'accent');
			} else if (live && live.accel === 'hw_bridge') {
				accelBadge = E('span', { 'title': hwReasonText(live.hw) }, [ pill(_('HW Bridge Learning'), 'good') ]);
			} else if (live && live.accel === 'sw_bridge') {
				accelBadge = E('div', {}, [
					pill(_('SW Fallback'), 'warn'),
					E('div', { 'class': 'pb-sub-mono' }, hwReasonText(live.hw))
				]);
			} else {
				accelBadge = pill(_('HW Inactive'), '');
			}

			var uplinkLabel = b.vid ? ((b.uplink_dev || 'pon0') + '.' + b.vid) : ((b.uplink_dev || 'pon0') + ' (' + _('Transparent') + ')');
			var portBadges = [];
			(b.untagged_ports || []).forEach(function(p) {
				portBadges.push(pill(p + ' · ' + _('Untag'), 'accent', true));
			});
			(b.tagged_ports || []).forEach(function(t) {
				portBadges.push(pill(t + ' · ' + _('Tag'), 'info', true));
			});

			var optBadges = [];
			if (b.igmp_snooping)
				optBadges.push(pill(_('IGMP / HW-MC'), 'good', true));
			if (b.isolate)
				optBadges.push(pill(_('Isolate'), '', true));

			return E('tr', {}, [
				E('td', {}, [
					E('strong', {}, b.name || b.id),
					E('div', { 'class': 'pb-sub-mono' }, 'br-pb_' + String(b.id || '').slice(0, 9))
				]),
				E('td', {}, [
					E('span', { 'class': 'pb-mono' }, uplinkLabel),
					(b.pcp !== '' && b.pcp != null) ? E('div', { 'class': 'pb-sub-mono' }, 'PCP ' + b.pcp) : null
				]),
				E('td', {}, E('div', { 'class': 'pb-chip-row' }, portBadges.length ? portBadges : [ E('span', { 'class': 'pb-sub-mono' }, '—') ])),
				E('td', {}, E('div', { 'class': 'pb-chip-row' }, optBadges.length ? optBadges : [ E('span', { 'class': 'pb-sub-mono' }, '—') ])),
				E('td', {}, accelBadge),
				E('td', { 'style': 'white-space:nowrap;' }, E('div', { 'class': 'pb-actions' }, [
					E('button', {
						'type': 'button',
						'class': 'pb-btn pb-btn-ghost pb-btn-sm',
						'click': function() {
							self.draft.bridges[idx].enabled = !self.draft.bridges[idx].enabled;
							self.dirty = true;
							self.renderAll();
						}
					}, b.enabled ? _('Disable') : _('Enable')),
					E('button', {
						'type': 'button',
						'class': 'pb-btn pb-btn-ghost pb-btn-sm',
						'click': function() { self.openBridgeModal(idx); }
					}, _('Edit')),
					E('button', {
						'type': 'button',
						'class': 'pb-btn pb-btn-danger pb-btn-sm',
						'click': function() {
							self.draft.bridges.splice(idx, 1);
							self.dirty = true;
							self.selectedPreset = null;
							self.renderAll();
						}
					}, _('Delete'))
				]))
			]);
		});

		return E('div', { 'class': 'pb-card' }, [
			E('div', { 'class': 'pb-card-head' }, [
				E('div', {}, [
					E('h3', { 'class': 'pb-card-title' }, _('Bridge Rules')),
					E('p', { 'class': 'pb-card-desc' }, _('Each rule compiles a vlan_filtering=0 hardware bridge, proto=none interface, and firewall4 wan-zone flowtable binding.'))
				]),
				E('button', {
					'type': 'button',
					'class': 'pb-btn pb-btn-primary pb-btn-sm',
					'click': function() { self.openBridgeModal(-1); }
				}, '+ ' + _('Add Bridge Rule'))
			]),
			rows.length ? E('div', { 'class': 'pb-table-wrap' }, [
				E('table', { 'class': 'pb-table' }, [
					E('thead', {}, E('tr', {}, [
						E('th', {}, _('Bridge')),
						E('th', {}, _('Uplink')),
						E('th', {}, _('Downstream LAN Ports')),
						E('th', {}, _('Features')),
						E('th', {}, _('Offload Status')),
						E('th', {}, _('Actions'))
					])),
					E('tbody', {}, rows)
				])
			]) : E('div', { 'class': 'pb-empty' },
				_('No bridge rules configured yet. Pick a Quick Preset above or click "+ Add Bridge Rule" to get started.'))
		]);
	},

	renderGlobalOptions: function() {
		var self = this;
		var g = this.draft.global;

		function makeOpt(key, title, desc) {
			var cb = E('input', {
				'type': 'checkbox',
				'checked': g[key] ? 'checked' : null,
				'change': function() {
					g[key] = !!cb.checked;
					self.dirty = true;
					self.renderAll();
				}
			});
			return E('label', { 'class': 'pb-opt-item' }, [
				cb,
				E('div', { 'class': 'pb-opt-body' }, [
					E('div', { 'class': 'pb-opt-title' }, title),
					E('div', { 'class': 'pb-opt-desc' }, desc)
				])
			]);
		}

		return E('div', { 'class': 'pb-card' }, [
			E('div', { 'class': 'pb-card-head' }, [
				E('div', {}, [
					E('h3', { 'class': 'pb-card-title' }, _('Hardware Offload & Safety Options')),
					E('p', { 'class': 'pb-card-desc' }, _('Controls automatic firewall4 flowtable enrollment, native WAN conflict handling, and LAN lockout protection.'))
				])
			]),
			E('div', { 'class': 'pb-opt-grid' }, [
				makeOpt('manage_firewall',
					_('Auto-bind bridges to firewall wan zone'),
					_('Required on Airoha AN7581/AN7583 so firewall4 puts pon0 and bridged LAN ports into the hardware flowtable (airoha_ppe_offload).')),
				makeOpt('ensure_hw_offload',
					_('Auto-enable Firewall HW Flow Offloading'),
					_('Automatically ensures flow_offloading=1 and flow_offloading_hw=1 in /etc/config/firewall.')),
				makeOpt('disable_native_wan',
					_('Auto-disable conflicting native WAN interfaces'),
					_('Safely disables default wan/wan6 sharing the bridged PON uplink (backed up for one-click Rollback).')),
				makeOpt('allow_lan_lockout',
					_('Allow removing all management ports from br-lan'),
					_('Dangerous: only enable if you manage this ONU via Wi-Fi, serial console, or a tagged management VLAN.'))
			])
		]);
	},

	renderLiveFlows: function() {
		var d = this.data || {};
		var flows = (d.fe && d.fe.flows) || {};
		var entries = flows.entries || [];
		var enabled = !!(d.config && d.config.global && d.config.global.enabled);
		var cnt = flows.bridge_count || entries.length || 0;

		return E('div', { 'class': 'pb-card' }, [
			E('div', { 'class': 'pb-card-head' }, [
				E('div', {}, [
					E('h3', { 'class': 'pb-card-title' }, _('Live PPE Hardware Bridge Flows')),
					E('p', { 'class': 'pb-card-desc' }, _('Real-time L2 bridge entries currently offloaded in Airoha PPE ASIC (auto-refreshes every 5s).'))
				]),
				pill(_('%d bridge flows').format(cnt), cnt > 0 ? 'good' : '')
			]),
			entries.length ? E('div', { 'class': 'pb-table-wrap' }, [
				E('table', { 'class': 'pb-table' }, [
					E('thead', {}, E('tr', {}, [
						E('th', {}, _('Direction')),
						E('th', {}, _('Source MAC')),
						E('th', {}, _('Destination MAC')),
						E('th', {}, _('Mode')),
						E('th', {}, _('Hash'))
					])),
					E('tbody', {}, entries.map(function(f) {
						var badges = [];
						if (f.mcast)
							badges.push(pill('Mcast MCE #' + f.mce, 'info', true));
						else
							badges.push(pill(_('L2 Unicast'), 'good', true));
						if (f.deepq)
							badges.push(pill('DeepQ', '', true));

						return E('tr', {}, [
							E('td', { 'class': 'pb-mono' }, (f.in_dev || '?') + ' → ' + (f.out_dev || '?')),
							E('td', { 'class': 'pb-mono' }, f.src_mac || '—'),
							E('td', { 'class': 'pb-mono' }, f.dst_mac || '—'),
							E('td', {}, E('div', { 'class': 'pb-chip-row' }, badges)),
							E('td', { 'class': 'pb-mono' }, String(f.hash || 0))
						]);
					}))
				])
			]) : E('div', { 'class': 'pb-empty' },
				enabled
					? _('No active hardware L2 bridge flows yet. Once traffic (such as PPPoE or IPTV) flows through a bridged port, PPE will automatically learn and display hardware bridge entries here.')
					: _('Enable PON L2 Bridge and apply a rule to monitor real-time hardware L2 bridge flows here.'))
		]);
	},

	renderAll: function() {
		var self = this;
		if (!this.rootEl)
			return;
		var d = this.data || {};
		var g = this.draft.global;

		var masterCb = E('input', {
			'type': 'checkbox',
			'checked': g.enabled ? 'checked' : null,
			'change': function() {
				g.enabled = !!masterCb.checked;
				self.dirty = true;
				self.renderAll();
			}
		});

		var showRollback = !!(d.has_snapshot || (d.config && d.config.global && d.config.global.enabled));

		var leftActions = [
			E('button', {
				'type': 'button',
				'class': 'pb-btn pb-btn-ghost',
				'disabled': this.busy ? 'disabled' : null,
				'click': function() { self.openBridgeModal(-1); }
			}, '+ ' + _('Add Bridge Rule')),
			E('button', {
				'type': 'button',
				'class': 'pb-btn pb-btn-ghost',
				'disabled': this.busy ? 'disabled' : null,
				'click': function() { self.openPreviewModal(); }
			}, _('Preview Plan'))
		];

		var rightActions = [
			E('button', {
				'type': 'button',
				'class': 'pb-btn pb-btn-ghost',
				'disabled': this.busy ? 'disabled' : null,
				'click': function() { self.refreshStatus(false); }
			}, _('Refresh'))
		];
		if (this.dirty) {
			rightActions.push(E('button', {
				'type': 'button',
				'class': 'pb-btn pb-btn-ghost',
				'disabled': this.busy ? 'disabled' : null,
				'click': function() {
					self.draft = cloneObj(self.data.config);
					self.dirty = false;
					self.selectedPreset = null;
					self.renderAll();
				}
			}, _('Discard')));
		}
		if (showRollback) {
			rightActions.push(E('button', {
				'type': 'button',
				'class': 'pb-btn pb-btn-danger',
				'disabled': this.busy ? 'disabled' : null,
				'click': function() { self.doRollback(); }
			}, _('Rollback')));
		}
		rightActions.push(E('button', {
			'type': 'button',
			'class': 'pb-btn pb-btn-primary',
			'disabled': this.busy ? 'disabled' : null,
			'click': function() { self.doSaveAndApply(); }
		}, this.busy ? _('Applying...') : _('Save & Apply')));

		var header = E('div', { 'class': 'pb-header' }, [
			E('div', { 'class': 'pb-header-top' }, [
				E('div', { 'class': 'pb-header-title' }, [
					E('div', { 'class': 'pb-eyebrow' }, 'Airoha AN7581/AN7583 · PON L2 HARDWARE BRIDGE'),
					E('h2', {}, _('PON L2 Hardware Bridge')),
					E('p', { 'class': 'pb-subtitle' },
						_('Zero-pitfall hardware-accelerated PON to LAN L2 bridge configurator for Airoha AN7581/AN7583 ONUs.'))
				]),
				E('div', { 'class': 'pb-header-pin' }, [
					E('label', { 'class': 'pb-switch-pill' + (g.enabled ? ' is-on' : '') }, [
						masterCb,
						E('span', {}, g.enabled ? _('Bridge Enabled') : _('Bridge Disabled'))
					])
				])
			]),
			E('div', { 'class': 'pb-header-bar' }, [
				E('div', { 'class': 'pb-actions' }, leftActions),
				E('div', { 'class': 'pb-actions' }, rightActions)
			])
		]);

		dom.content(this.rootEl, E('div', { 'class': 'ah-pb' }, [
			header,
			this.renderAlerts(),
			this.renderKpiStrip(),
			this.renderPresetsAndPorts(),
			this.renderBridgeTable(),
			this.renderGlobalOptions(),
			this.renderLiveFlows()
		]));
	},

	render: function(initialLoaded) {
		var self = this;
		ensureCss();
		var fromCache = !!(initialLoaded && initialLoaded.fromCache);
		var initialData = (initialLoaded && initialLoaded.data !== undefined) ? initialLoaded.data : initialLoaded;
		this.data = initialData || { config: { global: {}, bridges: [] } };
		this.draft = cloneObj(this.data.config || {
			global: {
				enabled: false,
				manage_firewall: true,
				ensure_hw_offload: true,
				disable_native_wan: true,
				allow_lan_lockout: false
			},
			bridges: []
		});
		this.dirty = false;
		this.busy = false;
		this.modalOpen = false;
		this.selectedPreset = null;
		this.rootEl = E('div', {});
		this.renderAll();

		if (fromCache)
			this.refreshStatus(false);

		poll.add(function() {
			if ((typeof document !== 'undefined' && document.hidden) || self.modalOpen || self.busy)
				return;
			return self.refreshStatus(false);
		}, 5);
		ahui.onVisible(function() {
			if (!self.modalOpen && !self.busy)
				self.refreshStatus(false);
		});

		return this.rootEl;
	}
});
