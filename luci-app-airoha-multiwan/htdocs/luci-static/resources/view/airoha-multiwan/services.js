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
		return mw.callStatus();
	},

	openServiceModal: function(existing, presentPorts, defaultUplink, existingWans, onSaved) {
		var isEdit = !!existing;
		var defUp = defaultUplink || 'pon0';
		var ewList = existingWans || [];
		var s = existing || {
			id: '',
			enabled: true,
			name: '',
			type: 'internet',
			mode: 'pppoe',
			bind_iface: '',
			replace_iface: '',
			uplink_dev: '',
			vid: '',
			pcp: '',
			macaddr: '',
			username: '',
			password: '',
			ipaddr: '',
			netmask: '255.255.255.0',
			gateway: '',
			split_dns: '',
			mtu: '',
			ipv6: 'auto',
			defaultroute: true,
			peerdns: true,
			dhcp_clientid_mode: 'auto',
			dhcp_clientid: '',
			dhcp_vendorid: '',
			dhcp_opt60_hex: '',
			dhcp_hostname: '',
			dhcp_reqopts: '',
			dhcp_broadcast: false,
			dhcp_customroutes: '',
			table_id: '',
			mark_id: '',
			weight: 1,
			priority: 10,
			down_mbps: 0,
			up_mbps: 0,
			degraded_loss_pct: 20,
			degraded_latency_ms: 150,
			isolate: true,
			probe_enabled: true,
			probe_method: 'ping',
			probe_targets: ['223.5.5.5', '119.29.29.29']
		};

		var fId = E('input', { 'type': 'text', 'value': s.id || '', 'placeholder': 'wan1 / wan_eth', 'disabled': isEdit ? 'disabled' : null });
		var fName = E('input', { 'type': 'text', 'value': s.name || '', 'placeholder': _('Broadband Line 1') });
		var fEnabled = E('input', { 'type': 'checkbox', 'checked': s.enabled !== false ? 'checked' : null });
		var fType = E('select', {}, [
			E('option', { 'value': 'internet', 'selected': s.type === 'internet' ? 'selected' : null }, _('Internet')),
			E('option', { 'value': 'iptv', 'selected': s.type === 'iptv' ? 'selected' : null }, _('IPTV')),
			E('option', { 'value': 'voip', 'selected': s.type === 'voip' ? 'selected' : null }, _('VOIP')),
			E('option', { 'value': 'other', 'selected': s.type === 'other' ? 'selected' : null }, _('Other'))
		]);
		var fMode = E('select', {}, [
			E('option', { 'value': 'existing', 'selected': s.mode === 'existing' ? 'selected' : null }, _('Bind Existing OpenWrt Interface (Zero-Drop)')),
			E('option', { 'value': 'pppoe', 'selected': s.mode === 'pppoe' ? 'selected' : null }, _('PPPoE Dial (Router)')),
			E('option', { 'value': 'dhcp', 'selected': s.mode === 'dhcp' ? 'selected' : null }, _('DHCP / IPoE (Router)')),
			E('option', { 'value': 'static', 'selected': s.mode === 'static' ? 'selected' : null }, _('Static IP (Router)')),
			E('option', { 'value': 'bridge', 'selected': s.mode === 'bridge' ? 'selected' : null }, _('L2 Bridge Pass-Through')),
			E('option', { 'value': 'iptv_v2', 'selected': s.mode === 'iptv_v2' ? 'selected' : null }, _('Delegate to IPTV v2'))
		]);

		var curBind = s.bind_iface || '';
		var bindOpts = [];
		var knownBinds = {};
		ewList.forEach(function(ew) {
			knownBinds[ew.iface] = true;
			var label = ew.iface + ' (' + ew.proto.toUpperCase() + (ew.device ? (' · ' + ew.device) : '') + (ew.up ? (' · ' + _('Online')) : '') + ')';
			bindOpts.push(E('option', { 'value': ew.iface, 'selected': curBind === ew.iface ? 'selected' : null }, label));
		});
		if (curBind && !knownBinds[curBind])
			bindOpts.push(E('option', { 'value': curBind, 'selected': 'selected' }, curBind));
		if (!bindOpts.length)
			bindOpts.push(E('option', { 'value': '', 'selected': 'selected' }, _('No unmanaged OpenWrt WAN interface detected')));
		var fBindIface = E('select', {}, bindOpts);

		var curUp = s.uplink_dev || '';
		var upOpts = [
			E('option', { 'value': '', 'selected': curUp === '' ? 'selected' : null }, _('Default Uplink') + ' (' + defUp + ')')
		];
		var knownUps = {};
		knownUps[''] = true;
		if (defUp !== 'pon0') {
			knownUps['pon0'] = true;
			upOpts.push(E('option', { 'value': 'pon0', 'selected': curUp === 'pon0' ? 'selected' : null }, 'pon0 — ' + _('Optical PON')));
		}
		(presentPorts || ['lan1', 'lan2', 'lan3', 'lan4']).forEach(function(p) {
			if (p === defUp)
				return;
			knownUps[p] = true;
			upOpts.push(E('option', { 'value': p, 'selected': curUp === p ? 'selected' : null },
				p.toUpperCase() + ' — ' + _('Ethernet Port (WAN Uplink)')));
		});
		if (curUp && !knownUps[curUp]) {
			upOpts.push(E('option', { 'value': curUp, 'selected': 'selected' }, curUp));
		}
		var fUplink = E('select', {}, upOpts);

		var fVid = E('input', { 'type': 'text', 'value': s.vid != null ? String(s.vid) : '', 'placeholder': '41 (blank = untagged)' });
		var fPcp = E('input', { 'type': 'text', 'value': s.pcp || '', 'placeholder': '0-7 (optional)' });
		var fMac = E('input', { 'type': 'text', 'value': s.macaddr || '', 'placeholder': 'aa:bb:cc:dd:ee:ff (optional)' });
		var fUser = E('input', { 'type': 'text', 'value': s.username || '', 'placeholder': _('PPPoE account') });
		var fPass = E('input', { 'type': 'password', 'value': '', 'placeholder': isEdit ? _('(leave blank to keep unchanged)') : _('PPPoE password') });
		var fIp = E('input', { 'type': 'text', 'value': s.ipaddr || '', 'placeholder': '192.168.100.2' });
		var fMask = E('input', { 'type': 'text', 'value': s.netmask || '255.255.255.0', 'placeholder': '255.255.255.0' });
		var fGw = E('input', { 'type': 'text', 'value': s.gateway || '', 'placeholder': '192.168.100.1' });
		var fSplitDns = E('input', { 'type': 'text', 'value': s.split_dns || '', 'placeholder': _('202.96.128.86 (blank = auto ISP Peer DNS)') });
		var fMtu = E('input', { 'type': 'text', 'value': s.mtu || '', 'placeholder': '1492 / 1500' });
		var fIpv6 = E('select', {}, [
			E('option', { 'value': 'auto', 'selected': (s.ipv6 || 'auto') !== '0' ? 'selected' : null }, _('Auto (DHCPv6 / SLAAC)')),
			E('option', { 'value': '0', 'selected': s.ipv6 === '0' ? 'selected' : null }, _('Disabled (IPv4 Only)'))
		]);
		var fDefaultRoute = E('input', { 'type': 'checkbox', 'checked': s.defaultroute !== false ? 'checked' : null });
		var fPeerDns = E('input', { 'type': 'checkbox', 'checked': s.peerdns !== false ? 'checked' : null });
		var fClientIdMode = E('select', {}, [
			E('option', { 'value': 'auto', 'selected': (s.dhcp_clientid_mode || 'auto') === 'auto' ? 'selected' : null }, _('Auto (Clone MAC / Hardware for IPTV)')),
			E('option', { 'value': 'clone_mac', 'selected': s.dhcp_clientid_mode === 'clone_mac' ? 'selected' : null }, _('Clone MAC as Option 61 (01 + MAC)')),
			E('option', { 'value': 'hardware', 'selected': s.dhcp_clientid_mode === 'hardware' ? 'selected' : null }, _('Hardware MAC (Bypass DUID)')),
			E('option', { 'value': 'custom', 'selected': s.dhcp_clientid_mode === 'custom' ? 'selected' : null }, _('Custom Option 61 (Hex / ASCII)')),
			E('option', { 'value': 'none', 'selected': s.dhcp_clientid_mode === 'none' ? 'selected' : null }, _('Disable Option 61 (-C)'))
		]);
		var fClientId = E('input', { 'type': 'text', 'value': s.dhcp_clientid || '', 'placeholder': '01:aa:bb:cc:dd:ee:ff' });
		var fVendorId = E('input', { 'type': 'text', 'value': s.dhcp_vendorid || '', 'placeholder': 'CTCIPTV / CUIPTV (optional)' });
		var fOpt60Hex = E('input', { 'type': 'text', 'value': s.dhcp_opt60_hex || '', 'placeholder': '0x3c:435443... (overrides Vendor ID)' });
		var fDhcpHost = E('input', { 'type': 'text', 'value': s.dhcp_hostname || '', 'placeholder': _('STB hostname or * to omit') });
		var fReqOpts = E('input', { 'type': 'text', 'value': s.dhcp_reqopts || '', 'placeholder': '1 3 6 15 28 33 121 249' });
		var fCustomRoutes = E('input', { 'type': 'text', 'value': s.dhcp_customroutes || '', 'placeholder': '10.0.0.0/8 182.138.0.0/16' });
		var fBroadcast = E('input', { 'type': 'checkbox', 'checked': s.dhcp_broadcast ? 'checked' : null });
		var fWeight = E('input', { 'type': 'number', 'min': '1', 'max': '100', 'value': String(s.weight || 1) });
		var fPrio = E('input', { 'type': 'number', 'min': '1', 'max': '1000', 'value': String(s.priority || 10) });
		var fDownMbps = E('input', { 'type': 'number', 'min': '0', 'max': '100000', 'value': String(s.down_mbps || 0), 'placeholder': '1000 (0 = unset)' });
		var fUpMbps = E('input', { 'type': 'number', 'min': '0', 'max': '100000', 'value': String(s.up_mbps || 0), 'placeholder': '100 (0 = unset)' });
		var fDegLoss = E('input', { 'type': 'number', 'min': '1', 'max': '100', 'value': String(s.degraded_loss_pct || 20) });
		var fDegLat = E('input', { 'type': 'number', 'min': '0', 'max': '5000', 'value': String(s.degraded_latency_ms != null ? s.degraded_latency_ms : 150) });
		var fIsolate = E('input', { 'type': 'checkbox', 'checked': s.isolate !== false ? 'checked' : null });
		var fProbeEn = E('input', { 'type': 'checkbox', 'checked': s.probe_enabled !== false ? 'checked' : null });
		var fProbeMethod = E('select', {}, [
			E('option', { 'value': 'ping', 'selected': (s.probe_method || 'ping') === 'ping' ? 'selected' : null }, _('ICMP Ping')),
			E('option', { 'value': 'tcp', 'selected': s.probe_method === 'tcp' ? 'selected' : null }, _('TCP Connect (host:port)'))
		]);
		var fProbeTargets = E('input', {
			'type': 'text',
			'value': (s.probe_targets && s.probe_targets.length ? s.probe_targets : ['223.5.5.5', '119.29.29.29']).join(', '),
			'placeholder': '223.5.5.5, 119.29.29.29'
		});

		var pppoeBox = E('div', { 'class': 'mw-form-grid' }, [
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('PPPoE Username')), fUser ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('PPPoE Password')), fPass ])
		]);
		var staticBox = E('div', { 'class': 'mw-form-grid' }, [
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Static IPv4')), fIp ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Netmask')), fMask ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Gateway')), fGw ])
		]);
		var routeBox = E('div', { 'class': 'mw-form-grid' }, [
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('MTU')), fMtu ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('IPv6 Mode')), fIpv6 ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Load Weight')), fWeight ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Failover Priority (lower = higher)')), fPrio ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Nominal Downlink (Mbps, for Overflow/Dashboard)')), fDownMbps ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Nominal Uplink (Mbps, for Overflow/Dashboard)')), fUpMbps ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Degraded Loss Threshold (%)')), fDegLoss ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Degraded Latency Threshold (ms, 0=off)')), fDegLat ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Probe Method')), fProbeMethod ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Probe Targets (comma-separated)')), fProbeTargets ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Per-WAN Split DNS IPv4 (Anti-Shared-CDN)')), fSplitDns ]),
			E('div', { 'class': 'mw-field', 'style': 'display:flex;gap:14px;flex-wrap:wrap;align-items:flex-end' }, [
				E('label', { 'class': 'mw-check' }, [ fDefaultRoute, _('Default Route / Policy Table') ]),
				E('label', { 'class': 'mw-check' }, [ fPeerDns, _('Use ISP Peer DNS') ]),
				E('label', { 'class': 'mw-check' }, [ fProbeEn, _('Enable Health Probe') ])
			])
		]);

		function applyIptvDhcpPreset(vendor, pcp) {
			fType.value = 'iptv';
			fMode.value = 'dhcp';
			if (pcp && !fPcp.value.trim())
				fPcp.value = pcp;
			fClientIdMode.value = 'clone_mac';
			fVendorId.value = vendor || '';
			fReqOpts.value = '1 3 6 15 28 33 121 249';
			fDefaultRoute.checked = false;
			fPeerDns.checked = false;
			fIpv6.value = '0';
			fProbeEn.checked = false;
			syncVis();
		}

		var clientIdField = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Custom Option 61 (Client-ID)')), fClientId ]);
		var dhcpBox = E('div', { 'style': 'margin-bottom:10px' }, [
			E('div', { 'style': 'display:flex;gap:6px;flex-wrap:wrap;align-items:center;margin-bottom:8px' }, [
				E('span', { 'class': 'mw-kpi-sub', 'style': 'margin:0' }, _('MAC-Bound IPTV DHCP Presets') + ':'),
				E('button', { 'type': 'button', 'class': 'btn cbi-button', 'click': function() { applyIptvDhcpPreset('CTCIPTV', '4'); } }, _('Telecom (CTCIPTV)')),
				E('button', { 'type': 'button', 'class': 'btn cbi-button', 'click': function() { applyIptvDhcpPreset('CUIPTV', '4'); } }, _('Unicom (CUIPTV)')),
				E('button', { 'type': 'button', 'class': 'btn cbi-button', 'click': function() { applyIptvDhcpPreset('', ''); } }, _('Mobile / Generic MAC-DHCP'))
			]),
			E('div', { 'class': 'mw-form-grid' }, [
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('DHCP Option 61 (Client-ID) Mode')), fClientIdMode ]),
				clientIdField,
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('DHCP Option 60 (Vendor ID ASCII)')), fVendorId ]),
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('DHCP Option 60 (Raw Hex)')), fOpt60Hex ]),
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('DHCP Option 12 (STB Hostname)')), fDhcpHost ]),
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('DHCP Option 55 (Request Options)')), fReqOpts ]),
				E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Static Routes via DHCP Gateway (CIDR)')), fCustomRoutes ]),
				E('div', { 'class': 'mw-field', 'style': 'display:flex;align-items:flex-end' }, [
					E('label', { 'class': 'mw-check' }, [ fBroadcast, _('Broadcast DHCP Flag (-B)') ])
				])
			])
		]);

		var existingBox = E('div', { 'class': 'mw-form-grid', 'style': 'margin-bottom:10px' }, [
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Bound OpenWrt Interface')), fBindIface ])
		]);
		var existingHint = E('div', { 'class': 'mw-alert is-info', 'style': 'display:none;margin-bottom:10px' },
			_('Zero-disruption binding: keeps your existing OpenWrt interface intact without dropping PPPoE/DHCP or altering /etc/config/network. Multi-WAN mirrors its live routes into an isolated policy table for failover, load balancing, Auto-Pilot, and port steering.'));
		var bridgeBox = E('div', { 'class': 'mw-field', 'style': 'margin-bottom:10px' }, [
			E('label', { 'class': 'mw-check' }, [ fIsolate, _('Isolate downstream LAN ports on shared bridge (recommended)') ])
		]);
		var ethHint = E('div', { 'class': 'mw-alert is-info', 'style': 'display:none;margin-bottom:10px' },
			_('Ethernet WAN selected: this physical port will be automatically detached from br-lan and used for upstream PPPoE / DHCP / Static IP or bridge pass-through. Leave VLAN ID blank for direct untagged upstream devices.'));
		var iptvDhcpHint = E('div', { 'class': 'mw-alert is-info', 'style': 'display:none;margin-bottom:10px' },
			_('MAC-bound IPTV DHCP: enter the STB MAC in Custom MAC Address above. Option 61 automatically clones that MAC (bypassing OpenWrt DUID), and Default Route / Peer DNS stay off so Option 121/249 IPTV routes never hijack Internet traffic.'));

		var fUplinkWrap = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Uplink Physical Port')), fUplink ]);
		var fVidWrap = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Uplink VLAN ID')), fVid ]);
		var fPcpWrap = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('802.1p Priority (PCP)')), fPcp ]);
		var fMacWrap = E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Custom MAC Address')), fMac ]);

		function syncVis() {
			var m = fMode.value;
			var t = fType.value;
			var isExisting = (m === 'existing');
			var isEth = !isExisting && fUplink.value !== '' && fUplink.value !== 'pon0' && m !== 'iptv_v2';
			fUplinkWrap.style.display = isExisting ? 'none' : '';
			fVidWrap.style.display = isExisting ? 'none' : '';
			fPcpWrap.style.display = isExisting ? 'none' : '';
			fMacWrap.style.display = isExisting ? 'none' : '';
			existingBox.style.display = isExisting ? '' : 'none';
			existingHint.style.display = isExisting ? '' : 'none';
			pppoeBox.style.display = (m === 'pppoe') ? '' : 'none';
			staticBox.style.display = (m === 'static') ? '' : 'none';
			dhcpBox.style.display = (m === 'dhcp') ? '' : 'none';
			clientIdField.style.display = (fClientIdMode.value === 'custom') ? '' : 'none';
			routeBox.style.display = mw.isRouteMode(m) ? '' : 'none';
			bridgeBox.style.display = (m === 'bridge') ? '' : 'none';
			ethHint.style.display = isEth ? '' : 'none';
			iptvDhcpHint.style.display = (t === 'iptv' && m === 'dhcp') ? '' : 'none';
		}

		fType.addEventListener('change', function() {
			if (!isEdit) {
				var isIntranet = (fType.value === 'iptv' || fType.value === 'voip');
				fDefaultRoute.checked = !isIntranet;
				fPeerDns.checked = !isIntranet;
				fIpv6.value = isIntranet ? '0' : 'auto';
				fProbeEn.checked = !isIntranet;
				if (fType.value === 'iptv' && fMode.value === 'dhcp' && !fReqOpts.value.trim())
					fReqOpts.value = '1 3 6 15 28 33 121 249';
			}
			syncVis();
		});
		fMode.addEventListener('change', function() {
			if (!isEdit && fType.value === 'iptv' && fMode.value === 'dhcp' && !fReqOpts.value.trim())
				fReqOpts.value = '1 3 6 15 28 33 121 249';
			syncVis();
		});
		fUplink.addEventListener('change', syncVis);
		fClientIdMode.addEventListener('change', syncVis);
		syncVis();

		ui.showModal(isEdit ? _('Edit WAN Service') : _('Add WAN Service'), [
			E('div', { 'class': 'rtlmw' }, [
				E('div', { 'class': 'mw-form-grid' }, [
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Service ID')), fId ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Display Name')), fName ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Service Type')), fType ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Operating Mode')), fMode ]),
					fUplinkWrap,
					fVidWrap,
					fPcpWrap,
					fMacWrap,
					E('div', { 'class': 'mw-field', 'style': 'display:flex;align-items:flex-end' }, [
						E('label', { 'class': 'mw-check' }, [ fEnabled, _('Enabled') ])
					])
				]),
				existingBox,
				existingHint,
				ethHint,
				iptvDhcpHint,
				pppoeBox,
				staticBox,
				dhcpBox,
				routeBox,
				bridgeBox,
				E('div', { 'class': 'right', 'style': 'margin-top:14px;display:flex;gap:8px;justify-content:flex-end' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							var targets = fProbeTargets.value.split(/[\s,]+/).filter(Boolean);
							var payload = {
								id: fId.value.trim(),
								enabled: fEnabled.checked ? '1' : '0',
								name: fName.value.trim() || fId.value.trim(),
								type: fType.value,
								mode: fMode.value,
								bind_iface: (fMode.value === 'existing') ? fBindIface.value : '',
								replace_iface: (fMode.value !== 'existing' && s.replace_iface) ? s.replace_iface : '',
								uplink_dev: (fMode.value === 'existing') ? '' : fUplink.value,
								vid: (fMode.value === 'existing') ? '' : fVid.value.trim(),
								pcp: (fMode.value === 'existing') ? '' : fPcp.value.trim(),
								macaddr: (fMode.value === 'existing') ? '' : fMac.value.trim(),
								username: fUser.value,
								password: fPass.value,
								ipaddr: fIp.value.trim(),
								netmask: fMask.value.trim(),
								gateway: fGw.value.trim(),
								split_dns: fSplitDns.value.trim(),
								mtu: fMtu.value.trim(),
								ipv6: fIpv6.value,
								defaultroute: fDefaultRoute.checked ? '1' : '0',
								peerdns: fPeerDns.checked ? '1' : '0',
								dhcp_clientid_mode: fClientIdMode.value,
								dhcp_clientid: fClientId.value.trim(),
								dhcp_vendorid: fVendorId.value.trim(),
								dhcp_opt60_hex: fOpt60Hex.value.trim(),
								dhcp_hostname: fDhcpHost.value.trim(),
								dhcp_reqopts: fReqOpts.value.trim(),
								dhcp_broadcast: fBroadcast.checked ? '1' : '0',
								dhcp_customroutes: fCustomRoutes.value.trim(),
								weight: fWeight.value.trim() || '1',
								priority: fPrio.value.trim() || '10',
								down_mbps: fDownMbps.value.trim() || '0',
								up_mbps: fUpMbps.value.trim() || '0',
								degraded_loss_pct: fDegLoss.value.trim() || '20',
								degraded_latency_ms: fDegLat.value.trim() || '0',
								isolate: fIsolate.checked ? '1' : '0',
								probe_enabled: fProbeEn.checked ? '1' : '0',
								probe_method: fProbeMethod.value,
								probe_targets: targets
							};
							mw.callSaveService(payload).then(function(r) {
								if (!r || !r.ok) {
									ui.addNotification(null, E('p', (r && r.error) || _('Save failed')), 'error');
									return;
								}
								ui.hideModal();
								if (onSaved)
									onSaved();
							}, function(err) {
								ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
							});
						}
					}, _('Save Service'))
				])
			])
		]);
	},

	openExistingWanModal: function(ew, onSaved) {
		var curProto = ew.proto || 'dhcp';
		var fProto = E('select', {}, [
			E('option', { 'value': 'dhcp', 'selected': curProto === 'dhcp' ? 'selected' : null }, 'DHCP / IPoE'),
			E('option', { 'value': 'pppoe', 'selected': curProto === 'pppoe' ? 'selected' : null }, 'PPPoE'),
			E('option', { 'value': 'static', 'selected': curProto === 'static' ? 'selected' : null }, _('Static Address'))
		]);
		var fDev = E('input', { 'type': 'text', 'value': ew.device || '', 'placeholder': 'pon0 / pon0.41' });
		var fUser = E('input', { 'type': 'text', 'value': ew.username || '', 'placeholder': _('PPPoE account') });
		var fPass = E('input', { 'type': 'password', 'value': '', 'placeholder': _('(leave blank to keep unchanged)') });
		var curV6 = ew.ipv6_cfg || 'auto';
		var fIpv6 = E('select', {}, [
			E('option', { 'value': 'auto', 'selected': (curV6 !== '0' && curV6 !== '1') ? 'selected' : null }, _('Auto')),
			E('option', { 'value': '0', 'selected': curV6 === '0' ? 'selected' : null }, _('Off')),
			E('option', { 'value': '1', 'selected': curV6 === '1' ? 'selected' : null }, _('Manual'))
		]);
		var fIp = E('input', { 'type': 'text', 'value': ew.ipaddr_cfg || '', 'placeholder': '192.168.100.2' });
		var fMask = E('input', { 'type': 'text', 'value': ew.netmask_cfg || '255.255.255.0', 'placeholder': '255.255.255.0' });
		var fGw = E('input', { 'type': 'text', 'value': ew.gateway_cfg || '', 'placeholder': '192.168.100.1' });
		var fMtu = E('input', { 'type': 'text', 'value': ew.mtu || '', 'placeholder': curProto === 'pppoe' ? '1492' : '1500' });

		var pppoeBox = E('div', { 'class': 'mw-form-grid' }, [
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('PPPoE Username')), fUser ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('PPPoE Password')), fPass ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('PPPoE IPv6 Negotiation')), fIpv6 ])
		]);
		var staticBox = E('div', { 'class': 'mw-form-grid' }, [
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Static IPv4')), fIp ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Netmask')), fMask ]),
			E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Gateway')), fGw ])
		]);

		function syncVis() {
			var p = fProto.value;
			pppoeBox.style.display = (p === 'pppoe') ? '' : 'none';
			staticBox.style.display = (p === 'static') ? '' : 'none';
			fMtu.placeholder = (p === 'pppoe') ? '1492' : '1500';
		}
		fProto.addEventListener('change', syncVis);
		syncVis();

		ui.showModal(_('Edit Native OpenWrt WAN') + ' (' + ew.iface + ')', [
			E('div', { 'class': 'rtlmw' }, [
				E('div', { 'class': 'mw-alert is-info', 'style': 'margin-bottom:10px' },
					_('Edits native /etc/config/network directly without enabling Multi-WAN or altering LAN ports or the firewall. Saving reloads this interface.')),
				E('div', { 'class': 'mw-form-grid' }, [
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('Protocol')), fProto ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('WAN Device')), fDev ]),
					E('div', { 'class': 'mw-field' }, [ E('label', {}, _('MTU')), fMtu ])
				]),
				pppoeBox,
				staticBox,
				E('div', { 'class': 'right', 'style': 'margin-top:14px;display:flex;gap:8px;justify-content:flex-end' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
					E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() {
							mw.callSaveExistingWan(
								ew.iface,
								fProto.value,
								fDev.value.trim(),
								fUser.value,
								fPass.value,
								fIp.value.trim(),
								fMask.value.trim(),
								fGw.value.trim(),
								fMtu.value.trim(),
								fIpv6.value
							).then(function(r) {
								if (!r || !r.ok) {
									ui.addNotification(null, E('p', (r && r.error) || _('Save failed')), 'error');
									return;
								}
								ui.hideModal();
								ui.addNotification(null, E('p', _('Native interface') + ' ' + ew.iface + ' ' + _('saved and reloading.')), 'info');
								if (onSaved)
									onSaved();
							}, function(err) {
								ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
							});
						}
					}, _('Save & Reload Interface'))
				])
			])
		]);
	},

	render: function(st) {
		var self = this;
		var cfg = (st && st.config) || {};
		var g = cfg.global || {};
		var defaultUplink = g.uplink_dev || 'pon0';
		var services = cfg.services || [];
		var svcStates = (st && st.services) || [];
		var existingWans = (st && st.existing_wans) || [];
		var portBinds = cfg.port_binds || [];
		var presentPorts = (st && st.present_ports) || ['lan1', 'lan2', 'lan3', 'lan4'];
		var wanOwnersMap = (st && st.wan_uplink_port_owners) || {};
		var val = (st && st.validation) || {};

		var reload = function() { window.location.reload(); };

		var stateMap = {};
		svcStates.forEach(function(ss) { stateMap[ss.id] = ss; });
		var bindMap = {};
		portBinds.forEach(function(pb) { bindMap[pb.port || pb.id] = pb; });

		var bridgeSvcs = services.filter(function(s) { return s.enabled && s.mode === 'bridge'; });
		var routeSvcs = services.filter(function(s) { return s.enabled && mw.isRouteMode(s.mode); });
		var hasCustomPortBinds = portBinds.some(function(pb) {
			return (pb.untagged && pb.untagged !== 'lan') || (pb.tagged && pb.tagged.length > 0);
		});
		var standbyNeedsEnable = !g.enabled && (services.length > 0 || hasCustomPortBinds);

		var alerts = [];
		(val.errors || []).forEach(function(e) {
			alerts.push(E('div', { 'class': 'mw-alert is-danger' }, e.message));
		});
		(val.warnings || []).forEach(function(w) {
			alerts.push(E('div', { 'class': 'mw-alert is-warn' }, w.message));
		});
		if (standbyNeedsEnable) {
			alerts.push(E('div', { 'class': 'mw-alert is-info' },
				_('Multi-WAN Orchestrator is currently in Standby (disabled). Click Enable & Apply to activate your configured services and port bindings.')));
		}

		/* Layer 0: Auto-discovered Existing OpenWrt WAN Interfaces */
		function doAdopt(ew, adoptMode) {
			mw.callAdoptExistingWan(ew.iface, adoptMode, '', '', 1, 10, 0, 0).then(function(r) {
				if (!r || !r.ok) {
					ui.addNotification(null, E('p', (r && r.error) || _('Operation failed')), 'error');
					return;
				}
				ui.addNotification(null, E('p', adoptMode === 'bind'
					? (_('Bound existing interface') + ' ' + ew.iface + ' (' + _('zero-drop') + '). ' + _('Click Apply Now to activate routing policies.'))
					: (_('Imported') + ' ' + ew.iface + ' ' + _('as managed service') + ' ' + r.id + '. ' + _('Click Apply Now to switch over.'))), 'info');
				reload();
			}, function(err) {
				ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
			});
		}

		function confirmImport(ew) {
			ui.showModal(_('Import Existing Broadband as Managed Line'), [
				E('div', { 'class': 'rtlmw' }, [
					E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:10px' },
						_('This copies dial settings (VLAN, PPPoE/DHCP/Static credentials) from OpenWrt interface') + ' "' + ew.iface + '" ' +
						_('into Multi-WAN. When you click Apply Now, the original native interface will be temporarily disabled to avoid duplicate dial conflicts (automatically restored on Rollback). Use this only when you need same-VLAN L2 bridge pass-through; otherwise Zero-Drop Bind is recommended.')),
					E('div', { 'class': 'right', 'style': 'display:flex;gap:8px;justify-content:flex-end;margin-top:12px' }, [
						E('button', { 'class': 'btn cbi-button', 'click': ui.hideModal }, _('Cancel')),
						E('button', {
							'class': 'btn cbi-button cbi-button-action',
							'click': function() { ui.hideModal(); doAdopt(ew, 'import'); }
						}, _('Confirm Import'))
					])
				])
			]);
		}

		var existingCard = null;
		if (existingWans.length) {
			var ewRows = existingWans.map(function(ew) {
				var devSub = ew.l3_device && ew.l3_device !== ew.device ? (' → ' + ew.l3_device) : '';
				var addrLines = [];
				if (ew.ipv4) addrLines.push(E('div', {}, ew.ipv4 + (ew.gateway4 ? (' · gw ' + ew.gateway4) : '')));
				if (ew.ipv6) addrLines.push(E('div', { 'style': 'color:var(--mw-muted);font-size:11px' }, ew.ipv6));
				if (!addrLines.length) addrLines.push(E('div', { 'style': 'color:var(--mw-muted)' }, '-'));

				var actionCell;
				if (ew.bound_service_id) {
					var boundItems = [
						mw.badge(
							(ew.bound_mode === 'import' ? _('Imported →') : _('Bound →')) + ' ' + ew.bound_service_id,
							'good'
						)
					];
					if (ew.editable) {
						boundItems.push(E('button', {
							'class': 'btn cbi-button',
							'click': function() { self.openExistingWanModal(ew, reload); }
						}, _('Edit Native')));
					}
					actionCell = E('div', { 'class': 'mw-actions' }, boundItems);
				} else {
					var btns = [];
					if (ew.editable) {
						btns.push(E('button', {
							'class': 'btn cbi-button',
							'click': function() { self.openExistingWanModal(ew, reload); }
						}, _('Edit Native')));
					}
					btns.push(E('button', {
						'class': 'btn cbi-button cbi-button-positive',
						'click': function() { doAdopt(ew, 'bind'); }
					}, _('One-Click Bind (Zero-Drop)')));
					if (ew.importable) {
						btns.push(E('button', {
							'class': 'btn cbi-button',
							'click': function() { confirmImport(ew); }
						}, _('Import as Managed')));
					}
					actionCell = E('div', { 'class': 'mw-actions' }, btns);
				}

				return E('tr', {}, [
					E('td', {}, [
						E('strong', { 'class': 'mw-mono' }, ew.iface),
						ew.username ? E('div', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted);font-size:11px' }, ew.username) : ''
					]),
					E('td', {}, [
						mw.badge(ew.proto.toUpperCase(), 'accent'),
						' ',
						mw.badge(ew.up ? _('Online') : _('Offline'), ew.up ? 'good' : 'warn'),
						ew.in_wan_zone ? '' : E('div', { 'style': 'margin-top:3px' }, mw.badge(_('Not in wan zone'), 'warn'))
					]),
					E('td', { 'class': 'mw-mono' }, [
						E('div', {}, (ew.device || '-') + devSub),
						ew.vid != null ? E('div', { 'style': 'color:var(--mw-muted);font-size:11px' }, (ew.phys_uplink || '') + ' · VID ' + ew.vid) : ''
					]),
					E('td', { 'class': 'mw-mono' }, addrLines),
					E('td', {}, actionCell)
				]);
			});

			existingCard = E('div', { 'class': 'mw-card' }, [
				E('div', { 'class': 'mw-card-head' }, [
					E('h3', { 'class': 'mw-card-title' }, _('Detected Existing OpenWrt Broadband Interfaces')),
					mw.badge(existingWans.length + ' ' + _('detected'), 'info')
				]),
				E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:10px' },
					_('Single-WAN users can click Edit Native to modify OpenWrt WAN settings directly without enabling Multi-WAN. To add failover, load balancing, or port steering, use One-Click Bind (zero PPPoE/DHCP drop).')),
				E('div', { 'class': 'mw-table-wrap' }, [
					E('table', { 'class': 'mw-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, _('Interface')),
							E('th', {}, _('Protocol / State')),
							E('th', {}, _('Device / VLAN')),
							E('th', {}, _('Live IP / Gateway')),
							E('th', {}, _('Adopt into Multi-WAN'))
						])),
						E('tbody', {}, ewRows)
					])
				])
			]);
		}

		/* Layer 1: WAN Services Table */
		var splitDnsBySvc = (st && st.split_dns && st.split_dns.by_svc) || {};
		var svcRows = services.map(function(s) {
			var ss = stateMap[s.id] || {};
			var isExisting = (s.mode === 'existing');
			var effUp = (isExisting ? (ss.uplink_dev || '') : (s.uplink_dev || defaultUplink)) || defaultUplink;
			var effVid = isExisting ? ss.vid : s.vid;
			var isEthUp = presentPorts.indexOf(effUp) >= 0;
			var vidLabel = effVid ? ('VID ' + effVid + (s.pcp ? ('.p' + s.pcp) : '')) : _('Untagged');
			var sdInfo = splitDnsBySvc[s.id];
			var sdLine = (sdInfo && sdInfo.ip) ? ('DNS: ' + sdInfo.ip + (sdInfo.source === 'split_dns' ? '' : ' (auto)')) : '';
			var modeBadge = isExisting
				? mw.badge(_('Bound') + ': ' + (s.bind_iface || ss.iface || '-') + (ss.bind_proto ? (' · ' + ss.bind_proto) : ''), 'info')
				: mw.badge(s.mode, '');
			return E('tr', {}, [
				E('td', {}, [
					E('strong', {}, s.name || s.id),
					E('div', { 'class': 'mw-mono', 'style': 'color:var(--mw-muted)' },
						s.id + (s.replace_iface ? (' · ' + _('replaces') + ' ' + s.replace_iface) : ''))
				]),
				E('td', {}, [
					mw.badge(s.enabled ? _('Enabled') : _('Disabled'), s.enabled ? 'good' : ''),
					(isExisting && ss.up) ? E('div', { 'style': 'margin-top:3px' }, mw.badge(ss.ipv4 || _('Online'), 'good')) : ''
				]),
				E('td', {}, [ mw.badge(s.type.toUpperCase(), s.type === 'iptv' ? 'info' : 'accent'), ' ', modeBadge ]),
				E('td', { 'class': 'mw-mono' }, [
					mw.badge(effUp, isEthUp ? 'info' : ''),
					' ',
					vidLabel,
					(isExisting && ss.l3_device) ? E('div', { 'style': 'color:var(--mw-muted);font-size:11px' }, ss.l3_device) : ''
				]),
				E('td', { 'class': 'mw-mono' }, s.macaddr || (isExisting ? _('Native') : _('Auto'))),
				E('td', { 'class': 'mw-mono' }, mw.isRouteMode(s.mode)
					? [
						E('div', {}, s.defaultroute === false ? _('Intranet (Main Tbl)') : ('P' + s.priority + ' / W' + s.weight)),
						sdLine ? E('div', { 'style': 'color:var(--mw-muted);font-size:11px' }, sdLine) : ''
					]
					: (s.isolate ? _('Isolated') : _('Shared'))),
				E('td', {}, E('div', { 'class': 'mw-actions' }, [
					E('button', {
						'class': 'btn cbi-button',
						'click': function() { self.openServiceModal(s, presentPorts, defaultUplink, existingWans, reload); }
					}, _('Edit')),
					E('button', {
						'class': 'btn cbi-button cbi-button-negative',
						'click': function() {
							mw.callDeleteService(s.id).then(reload);
						}
					}, isExisting ? _('Unbind') : _('Delete'))
				]))
			]);
		});

		var svcCard = E('div', { 'class': 'mw-card' }, [
			E('div', { 'class': 'mw-card-head' }, [
				E('h3', { 'class': 'mw-card-title' }, _('1. Uplink Services (Broadband / IPTV / VOIP)')),
				E('button', {
					'class': 'btn cbi-button cbi-button-positive',
					'click': function() { self.openServiceModal(null, presentPorts, defaultUplink, existingWans, reload); }
				}, _('Add Service'))
			]),
			svcRows.length ? E('div', { 'class': 'mw-table-wrap' }, [
				E('table', { 'class': 'mw-table' }, [
					E('thead', {}, E('tr', {}, [
						E('th', {}, _('Service')),
						E('th', {}, _('State')),
						E('th', {}, _('Type / Mode')),
						E('th', {}, _('Uplink Port / VLAN')),
						E('th', {}, _('MAC')),
						E('th', {}, _('Weight / Isolation')),
						E('th', {}, _('Actions'))
					])),
					E('tbody', {}, svcRows)
				])
			]) : E('div', { 'class': 'mw-empty' }, _('No services configured yet. Click Add Service to define PPPoE, DHCP, Bridge, or IPTV lines.'))
		]);

		/* Layer 2: Physical Port Binding Matrix */
		var portControls = [];
		var portCards = presentPorts.map(function(port) {
			var cur = bindMap[port] || { port: port, untagged: 'lan', tagged: [] };
			var owners = wanOwnersMap[port] || [];
			var isWanUplink = owners.length > 0;
			var hasStaleBind = isWanUplink && (cur.untagged !== 'lan' || (cur.tagged && cur.tagged.length > 0));

			var opts = [
				E('option', { 'value': 'lan', 'selected': cur.untagged === 'lan' ? 'selected' : null }, _('Default LAN (br-lan)'))
			];
			bridgeSvcs.forEach(function(bs) {
				opts.push(E('option', { 'value': bs.id, 'selected': cur.untagged === bs.id ? 'selected' : null },
					_('Bridge:') + ' ' + (bs.name || bs.id) + (bs.vid ? (' (VID ' + bs.vid + ')') : '')));
			});
			routeSvcs.forEach(function(rs) {
				var valStr = 'routed:' + rs.id;
				opts.push(E('option', { 'value': valStr, 'selected': cur.untagged === valStr ? 'selected' : null },
					_('Steer LAN Port ->') + ' ' + (rs.name || rs.id)));
			});

			var selUntagged = E('select', { 'disabled': isWanUplink ? 'disabled' : null }, opts);
			var txtTagged = E('input', {
				'type': 'text',
				'value': isWanUplink ? '' : (cur.tagged || []).join(', '),
				'placeholder': '43:iptv1, 85:iptv2',
				'disabled': isWanUplink ? 'disabled' : null
			});

			portControls.push({ port: port, sel: selUntagged, tagged: txtTagged, isWanUplink: isWanUplink });

			var bodyChildren = [
				E('div', { 'class': 'mw-port-title' }, [
					E('span', { 'class': 'mw-mono' }, port.toUpperCase()),
					isWanUplink
						? mw.badge(_('WAN Uplink'), 'info')
						: mw.badge(cur.untagged === 'lan' ? _('LAN') : _('Bound'), cur.untagged === 'lan' ? 'good' : 'accent')
				])
			];
			if (isWanUplink) {
				bodyChildren.push(E('div', { 'class': 'mw-kpi-sub', 'style': 'margin-bottom:8px' },
					_('Claimed as WAN uplink by:') + ' ' + owners.join(', ') + ' (' + _('auto-detached from br-lan') + ')'));
				if (hasStaleBind) {
					bodyChildren.push(E('div', { 'class': 'mw-alert is-warn', 'style': 'margin-bottom:8px' },
						_('Conflicting downstream port binding detected; click Save Port Bindings to clear it.')));
				}
			}
			bodyChildren.push(E('div', { 'class': 'mw-field', 'style': 'margin-bottom:8px' }, [
				E('label', {}, _('Untagged Role')),
				selUntagged
			]));
			bodyChildren.push(E('div', { 'class': 'mw-field' }, [
				E('label', {}, _('Tagged Single-Line Multiplexing (<vid>:<bridge_svc>)')),
				txtTagged
			]));

			return E('div', { 'class': 'mw-port-box' }, bodyChildren);
		});

		var bindCard = E('div', { 'class': 'mw-card' }, [
			E('div', { 'class': 'mw-card-head' }, [
				E('h3', { 'class': 'mw-card-title' }, _('2. Physical LAN Port Binding & Single-Line Multiplexing')),
				E('button', {
					'class': 'btn cbi-button cbi-button-positive',
					'click': function() {
						var list = portControls.map(function(c) {
							if (c.isWanUplink)
								return { port: c.port, untagged: 'lan', tagged: [] };
							return {
								port: c.port,
								untagged: c.sel.value,
								tagged: c.tagged.value.split(/[\s,]+/).filter(Boolean)
							};
						});
						mw.callSavePortBinds(list).then(function() {
							ui.addNotification(null, E('p', _('Port bindings saved. Preview or Apply to activate.')), 'info');
							reload();
						});
					}
				}, _('Save Port Bindings'))
			]),
			E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:12px' },
				_('Each physical port carries 1 untagged role plus optional tagged VLANs (e.g. 43:iptv1) on per-service non-VLAN-filtering bridges for full AN7581 hardware multicast acceleration.')),
			E('div', { 'class': 'mw-port-grid' }, portCards)
		]);

		var nativeShortcuts = E('div', { 'class': 'mw-card' }, [
			E('div', { 'class': 'mw-card-head', 'style': 'margin-bottom:0' }, [
				E('span', { 'class': 'mw-subtitle', 'style': 'margin:0' },
					_('Need custom VLANs, bridges, IPv6 PD, or firewall zones? Open native OpenWrt settings:')),
				E('div', { 'class': 'mw-actions' }, [
					E('a', { 'class': 'btn cbi-button', 'href': L.url('admin', 'network', 'network') }, _('Interfaces / VLAN / Bridge')),
					E('a', { 'class': 'btn cbi-button', 'href': L.url('admin', 'network', 'firewall') }, _('Firewall'))
				])
			])
		]);

		var fe = (st && st.fe) || {};
		var feRes = fe.resources || {};
		var mv = (st && st.macvlan_hw_offload) || {};
		var smacUsed = (feRes.source_mac && feRes.source_mac.used) || 0;
		var smacMax = (feRes.source_mac && feRes.source_mac.max) || 15;
		var eifUsed = (feRes.interface && feRes.interface.used) || 0;
		var eifMax = (feRes.interface && feRes.interface.max) || 32;
		var unboundCnt = existingWans.filter(function(ew) { return !ew.bound_service_id; }).length;
		var curMode = mw.getUiMode(st);
		var proTab = services.length ? 'services' : (existingWans.length ? 'existing' : 'services');
		var rootSlot = E('div', { 'class': 'rtlmw' });

		function doApplyAction() {
			if (standbyNeedsEnable) {
				mw.callSaveGlobal({ enabled: '1' }).then(function() {
					return mw.runApply(reload);
				}, function(err) {
					ui.addNotification(null, E('p', String(err && err.message ? err.message : err)), 'error');
				});
			} else {
				mw.runApply(reload);
			}
		}

		function makeOrbSvg(kind) {
			var ns = 'http://www.w3.org/2000/svg';
			var paths = {
				wan: 'M12 2a10 10 0 1 0 0 20 10 10 0 0 0 0-20zM2 12h20M12 2a15.3 15.3 0 0 1 4 10 15.3 15.3 0 0 1-4 10 15.3 15.3 0 0 1-4-10 15.3 15.3 0 0 1 4-10z',
				ok: 'M12 2a10 10 0 1 0 0 20 10 10 0 0 0 0-20zm-4 10.2l2.7 2.8 5.3-5.6'
			};
			var svg = document.createElementNS(ns, 'svg');
			svg.setAttribute('viewBox', '0 0 24 24');
			svg.setAttribute('width', '24');
			svg.setAttribute('height', '24');
			svg.setAttribute('fill', 'none');
			svg.setAttribute('stroke', 'currentColor');
			svg.setAttribute('stroke-width', '2');
			svg.setAttribute('stroke-linecap', 'round');
			svg.setAttribute('stroke-linejoin', 'round');
			var p = document.createElementNS(ns, 'path');
			p.setAttribute('d', paths[kind] || paths.wan);
			svg.appendChild(p);
			return svg;
		}

		function renderAll(mode) {
			curMode = (mode === 'pro') ? 'pro' : 'scene';
			rootSlot.className = 'rtlmw' + (curMode === 'pro' ? ' is-pro' : '');
			rootSlot.innerHTML = '';

			/* ==================== CONSUMER SCENE MODE (Flagship Broadband & Ports) ==================== */
			if (curMode === 'scene') {
				var heroTone = services.length > 0 ? (g.enabled ? 'is-good' : 'is-warn') : '';
				var heroTitle = services.length > 0
					? _('%d Broadband / Service Line(s) Ready').format(services.length)
					: (unboundCnt > 0 ? _('Existing Broadband Detected') : _('Connect Your Broadband Lines'));
				var heroSub = services.length > 0
					? (g.enabled
						? _('All managed broadband lines and port assignments are active. Add another line anytime for speed-up or backup.')
						: _('Your lines are configured and ready. Click Enable & Apply to turn on multi-broadband management.'))
					: (unboundCnt > 0
						? _('Bind your existing router broadband with one click (zero disconnect), or edit it directly without enabling Multi-WAN.')
						: _('Add optical fiber or Ethernet broadband lines in one place — no complex VLAN or routing setup needed.'));

				var sceneHero = E('div', { 'class': 'mw-hero ' + heroTone }, [
					E('div', { 'class': 'mw-hero-left' }, [
						E('div', { 'class': 'mw-hero-orb' }, makeOrbSvg(heroTone === 'is-good' ? 'ok' : 'wan')),
						E('div', { 'style': 'min-width:0' }, [
							E('div', { 'class': 'mw-hero-title' }, heroTitle),
							E('div', { 'class': 'mw-hero-sub' }, heroSub),
							E('div', { 'class': 'mw-hero-pills' }, [
								mw.badge(_('Managed Lines') + ': ' + services.length, services.length ? 'good' : ''),
								unboundCnt > 0 ? mw.badge(_('Ready to Bind') + ': ' + unboundCnt, 'info') : '',
								mw.badge(_('Physical Ports') + ': ' + presentPorts.length, '')
							])
						])
					]),
					E('div', { 'class': 'mw-actions' }, [
						E('button', {
							'class': 'btn cbi-button cbi-button-positive',
							'click': function() { self.openServiceModal(null, presentPorts, defaultUplink, existingWans, reload); }
						}, _('+ Add Broadband Line'))
					])
				]);

				var sceneExistingWrap = '';
				if (existingWans.length) {
					var ewCards = existingWans.map(function(ew) {
						var btns = [];
						if (ew.bound_service_id) {
							btns.push(mw.badge(_('Connected'), 'good'));
							if (ew.editable) {
								btns.push(E('button', {
									'class': 'btn cbi-button',
									'click': function() { self.openExistingWanModal(ew, reload); }
								}, _('Edit Native')));
							}
						} else {
							btns.push(E('button', {
								'class': 'btn cbi-button cbi-button-positive',
								'click': function() { doAdopt(ew, 'bind'); }
							}, _('One-Click Bind (Zero-Drop)')));
							if (ew.editable) {
								btns.push(E('button', {
									'class': 'btn cbi-button',
									'click': function() { self.openExistingWanModal(ew, reload); }
								}, _('Edit Native')));
							}
						}
						return E('div', { 'class': 'mw-wan-card' }, [
							E('div', { 'class': 'mw-wan-card-top' }, [
								E('div', { 'style': 'display:flex;align-items:center;gap:8px' }, [
									E('strong', { 'style': 'font-size:15px' }, ew.iface),
									mw.badge(ew.proto.toUpperCase(), 'accent')
								]),
								mw.badge(ew.up ? _('Online') : _('Offline'), ew.up ? 'good' : 'warn')
							]),
							E('div', { 'style': 'font-size:12px;color:var(--mw-muted);line-height:1.5' }, [
								E('div', { 'class': 'mw-mono' }, (ew.ipv4 || _('Waiting for IP')) + (ew.vid != null ? (' · VLAN ' + ew.vid) : '')),
								ew.username ? E('div', {}, _('Account') + ': ' + ew.username) : ''
							]),
							E('div', { 'class': 'mw-actions', 'style': 'margin-top:auto' }, btns)
						]);
					});
					sceneExistingWrap = E('div', { 'class': 'mw-card' }, [
						E('div', { 'class': 'mw-card-head' }, [
							E('h3', { 'class': 'mw-card-title' }, _('1. Existing Router Broadband (One-Click Connect)')),
							mw.badge(existingWans.length + ' ' + _('detected'), 'info')
						]),
						E('div', { 'class': 'mw-wan-cards', 'style': 'margin-bottom:0' }, ewCards)
					]);
				}

				var sceneSvcCards = services.map(function(s) {
					var ss = stateMap[s.id] || {};
					var isExisting = (s.mode === 'existing');
					var effUp = (isExisting ? (ss.uplink_dev || '') : (s.uplink_dev || defaultUplink)) || defaultUplink;
					var effVid = isExisting ? ss.vid : s.vid;
					var upLabel = effUp === 'pon0' ? _('Optical Fiber (pon0)') : (_('Ethernet Port') + ' (' + effUp + ')');
					var speedTxt = (s.down_mbps || s.up_mbps)
						? ((s.down_mbps || 0) + 'M ↓ / ' + (s.up_mbps || 0) + 'M ↑')
						: (isExisting ? (ss.ipv4 || _('Native Interface')) : s.mode.toUpperCase());
					return E('div', { 'class': 'mw-wan-card' }, [
						E('div', { 'class': 'mw-wan-card-top' }, [
							E('div', { 'style': 'display:flex;align-items:center;gap:8px;min-width:0' }, [
								E('strong', { 'style': 'font-size:15px' }, s.name || s.id),
								mw.badge(s.type === 'iptv' ? 'IPTV' : _('Broadband'), s.type === 'iptv' ? 'info' : 'accent')
							]),
							mw.badge(s.enabled ? ((isExisting && ss.up) ? _('Online') : _('Enabled')) : _('Disabled'), s.enabled ? 'good' : '')
						]),
						E('div', { 'style': 'font-size:12px;color:var(--mw-muted);line-height:1.55' }, [
							E('div', {}, upLabel + (effVid ? (' · VLAN ' + effVid) : '')),
							E('div', { 'class': 'mw-mono' }, speedTxt)
						]),
						E('div', { 'class': 'mw-actions', 'style': 'margin-top:auto' }, [
							E('button', {
								'class': 'btn cbi-button',
								'click': function() { self.openServiceModal(s, presentPorts, defaultUplink, existingWans, reload); }
							}, _('Edit')),
							E('button', {
								'class': 'btn cbi-button cbi-button-negative',
								'click': function() { mw.callDeleteService(s.id).then(reload); }
							}, isExisting ? _('Unbind') : _('Delete'))
						])
					]);
				});

				var sceneSvcCard = E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, existingWans.length ? _('2. Connected Broadband & IPTV Lines') : _('1. Connected Broadband & IPTV Lines')),
						E('button', {
							'class': 'btn cbi-button cbi-button-positive',
							'click': function() { self.openServiceModal(null, presentPorts, defaultUplink, existingWans, reload); }
						}, _('+ Add Broadband Line'))
					]),
					sceneSvcCards.length
						? E('div', { 'class': 'mw-wan-cards', 'style': 'margin-bottom:0' }, sceneSvcCards)
						: E('div', { 'class': 'mw-empty' }, _('No broadband lines added yet. Bind an existing router interface above or click + Add Broadband Line.'))
				]);

				/* Simple consumer LAN port role cards (preserves existing tagged VLANs non-destructively) */
				var simplePortCtrls = [];
				var simplePortCards = presentPorts.map(function(port) {
					var cur = bindMap[port] || { port: port, untagged: 'lan', tagged: [] };
					var owners = wanOwnersMap[port] || [];
					var isWanUplink = owners.length > 0;
					var opts = [
						E('option', { 'value': 'lan', 'selected': cur.untagged === 'lan' ? 'selected' : null }, _('Home LAN (Default)'))
					];
					bridgeSvcs.forEach(function(bs) {
						opts.push(E('option', { 'value': bs.id, 'selected': cur.untagged === bs.id ? 'selected' : null },
							_('Pass-through:') + ' ' + (bs.name || bs.id)));
					});
					routeSvcs.forEach(function(rs) {
						var valStr = 'routed:' + rs.id;
						opts.push(E('option', { 'value': valStr, 'selected': cur.untagged === valStr ? 'selected' : null },
							_('Dedicated to') + ' ' + (rs.name || rs.id)));
					});
					var sel = E('select', { 'disabled': isWanUplink ? 'disabled' : null }, opts);
					simplePortCtrls.push({ port: port, sel: sel, tagged: cur.tagged || [], isWanUplink: isWanUplink });
					return E('div', { 'class': 'mw-port-box' }, [
						E('div', { 'class': 'mw-port-title' }, [
							E('span', { 'class': 'mw-mono', 'style': 'font-size:13.5px' }, port.toUpperCase()),
							isWanUplink
								? mw.badge(_('WAN Uplink'), 'info')
								: mw.badge(cur.untagged === 'lan' ? _('Home LAN') : _('Dedicated'), cur.untagged === 'lan' ? 'good' : 'accent')
						]),
						isWanUplink
							? E('div', { 'style': 'font-size:12px;color:var(--mw-muted);line-height:1.45' },
								_('Used as broadband uplink by') + ' ' + owners.join(', '))
							: E('div', { 'class': 'mw-field', 'style': 'margin-bottom:0' }, [
								E('label', {}, _('Port Purpose')),
								sel
							])
					]);
				});

				var simplePortCard = E('div', { 'class': 'mw-card' }, [
					E('div', { 'class': 'mw-card-head' }, [
						E('h3', { 'class': 'mw-card-title' }, existingWans.length ? _('3. Physical Port Roles') : _('2. Physical Port Roles')),
						E('button', {
							'class': 'btn cbi-button cbi-button-positive',
							'click': function() {
								var list = simplePortCtrls.map(function(c) {
									if (c.isWanUplink)
										return { port: c.port, untagged: 'lan', tagged: [] };
									return { port: c.port, untagged: c.sel.value, tagged: c.tagged };
								});
								mw.callSavePortBinds(list).then(function() {
									ui.addNotification(null, E('p', _('Port roles saved. Click Apply Now to activate.')), 'info');
									reload();
								});
							}
						}, _('Save Port Roles'))
					]),
					E('p', { 'class': 'mw-subtitle', 'style': 'margin-bottom:12px' },
						_('Keep ports as Home LAN for regular devices, or dedicate a port to an IPTV box or specific broadband line.')),
					E('div', { 'class': 'mw-port-grid' }, simplePortCards)
				]);

				var proHintCard = E('div', { 'class': 'mw-ap-banner', 'style': 'margin-bottom:0' }, [
					E('span', { 'style': 'font-size:13px;color:var(--mw-muted)' },
						_('Need single-line tagged VLAN multiplexing, same-VLAN macvlan multi-dial, custom MAC spoofing, or native OpenWrt interface shortcuts?')),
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
							E('div', { 'class': 'mw-eyebrow' }, _('Consumer Scene Mode · Broadband & Ports')),
							E('h2', {}, _('Broadband Lines & Physical Ports')),
							E('p', { 'class': 'mw-subtitle' },
								_('Connect your fiber or Ethernet broadband lines in one click and assign simple roles to each LAN port.'))
						]),
						E('div', { 'class': 'mw-header-pin' }, [ mw.buildModeToggle('scene', renderAll) ])
					]),
					E('div', { 'class': 'mw-header-bar' }, [
						E('div', { 'class': 'mw-actions' }, [
							E('button', {
								'class': 'btn cbi-button',
								'click': function() { self.openServiceModal(null, presentPorts, defaultUplink, existingWans, reload); }
							}, _('+ Add Broadband Line'))
						]),
						E('div', { 'class': 'mw-actions' }, [
							E('button', { 'class': 'btn cbi-button cbi-button-action', 'click': doApplyAction },
								standbyNeedsEnable ? _('Enable & Apply') : _('Apply Now'))
						])
					])
				]));
				alerts.forEach(function(a) { rootSlot.appendChild(a); });
				rootSlot.appendChild(sceneHero);
				if (sceneExistingWrap) rootSlot.appendChild(sceneExistingWrap);
				rootSlot.appendChild(sceneSvcCard);
				rootSlot.appendChild(simplePortCard);
				rootSlot.appendChild(proHintCard);
				return;
			}

			/* ==================== PRO MODE (CCIE / Layer 1 & 2 NOC Workbench) ==================== */
			var proNocStrip = E('div', { 'class': 'mw-noc-strip' }, [
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (g.enabled ? 'is-up' : 'is-warn') }),
					E('span', {}, 'ORCH'),
					E('strong', {}, g.enabled ? 'ACTIVE' : 'STANDBY')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'ROUTED'),
					E('strong', {}, String(routeSvcs.length))
				]),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'BRIDGED'),
					E('strong', {}, String(bridgeSvcs.length))
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (unboundCnt > 0 ? 'is-warn' : 'is-up') }),
					E('span', {}, 'EXISTING'),
					E('strong', {}, existingWans.length + ' (' + unboundCnt + ' ' + _('unbound') + ')')
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'SMAC'),
					E('strong', {}, smacUsed + '/' + smacMax)
				]),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', {}, 'EIF'),
					E('strong', {}, eifUsed + '/' + eifMax)
				]),
				E('span', { 'class': 'mw-noc-sep' }),
				E('span', { 'class': 'mw-noc-item' }, [
					E('span', { 'class': 'mw-led ' + (mv.supported ? 'is-up' : '') }),
					E('span', {}, 'MACVLAN'),
					E('strong', {}, mv.supported ? 'HW' : 'SW')
				])
			]);

			var proWsDefs = [
				{ id: 'services', label: _('Uplink Services'), cnt: String(services.length) },
				{ id: 'existing', label: _('Existing OpenWrt WANs'), cnt: String(existingWans.length) },
				{ id: 'ports', label: _('LAN Port & VLAN Matrix'), cnt: String(presentPorts.length) }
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
						E('div', { 'class': 'mw-eyebrow' }, _('Pro Mode · Layer 1 & 2 Topology Orchestrator')),
						E('h2', {}, _('WAN Services & Port Binding Matrix')),
						E('p', { 'class': 'mw-subtitle' },
							_('Manage single or multiple broadband lines, compile safe bridges, VLANs, isolated ports, and macvlan stacks without conflicting with IPTV v2 or hardware multicast.'))
					]),
					E('div', { 'class': 'mw-header-pin' }, [ mw.buildModeToggle('pro', renderAll) ])
				]),
				E('div', { 'class': 'mw-header-bar' }, [
					E('div', { 'class': 'mw-actions' }, [
						E('button', {
							'class': 'btn cbi-button',
							'click': function() { self.openServiceModal(null, presentPorts, defaultUplink, existingWans, reload); }
						}, _('Add Service')),
						E('button', { 'class': 'btn cbi-button', 'click': function() { mw.showPreviewModal(); } }, _('Preview Topology'))
					]),
					E('div', { 'class': 'mw-actions' }, [
						E('button', { 'class': 'btn cbi-button cbi-button-action', 'click': doApplyAction },
							standbyNeedsEnable ? _('Enable & Apply') : _('Apply Now'))
					])
				])
			]));
			alerts.forEach(function(a) { rootSlot.appendChild(a); });
			rootSlot.appendChild(proNocStrip);
			rootSlot.appendChild(proWsBar);
			if (proTab === 'existing') {
				rootSlot.appendChild(existingCard || E('div', { 'class': 'mw-card' }, E('div', { 'class': 'mw-empty' }, _('No unmanaged OpenWrt WAN interfaces detected in /etc/config/network.'))));
			} else if (proTab === 'ports') {
				rootSlot.appendChild(bindCard);
				rootSlot.appendChild(nativeShortcuts);
			} else {
				rootSlot.appendChild(svcCard);
				rootSlot.appendChild(nativeShortcuts);
			}
		}

		renderAll(curMode);
		return rootSlot;
	}
});
