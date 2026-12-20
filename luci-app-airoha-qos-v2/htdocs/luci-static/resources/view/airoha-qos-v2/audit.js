// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha QoS v2: Live /proc/net/airoha_dpi_audit ring viewer with search/filter,
// plus WebDAV NAS audit archiver and Syslog audit forwarder configuration.

'use strict';
'require view';
'require poll';
'require rpc';

var callAuditEvents = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'auditEvents',
	params: ['limit', 'app', 'query']
});

var callServiceStatus = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'serviceStatus',
	params: []
});

var callSaveNasConfig = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'saveNasConfig',
	params: ['enabled', 'url', 'username', 'password', 'clear_password', 'insecure_tls', 'format', 'subdir_layout', 'interval_s', 'batch_max', 'spool_max_kb', 'hostname', 'filter_app', 'include_src', 'include_dst']
});

var callSaveSyslogConfig = rpc.declare({
	object: 'luci.airoha-qos-v2',
	method: 'saveSyslogConfig',
	params: ['enabled', 'mode', 'server', 'port', 'format', 'facility', 'severity', 'hostname', 'interval_s', 'filter_app', 'include_src', 'include_dst']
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
	'.ai-qos .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 120px; flex: 0 1 180px; }',
	'.ai-qos .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-qos .ai-table-wrap { overflow-x: auto; max-height: 440px; overflow-y: auto; }',
	'.ai-qos table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; font-size: 0.88em; }',
	'.ai-qos table.ai-table th, .ai-qos table.ai-table td { padding: 4px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-qos .ai-badge { display: inline-block; padding: 0.05em 0.5em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.78em; }',
	'.ai-qos .ai-ok { color: var(--ai-ok); } .ai-qos .ai-warn { color: var(--ai-warn); } .ai-qos .ai-bad { color: var(--ai-bad); } .ai-qos .ai-accent { color: var(--ai-accent); } .ai-qos .ai-muted { color: var(--ai-muted); }',
	'.ai-qos .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 4px; }',
	'.ai-qos .ai-msg { font-size: 0.85em; }',
	'.ai-qos .ai-grid2 { display: grid; grid-template-columns: repeat(auto-fit, minmax(340px, 1fr)); gap: 14px; }',
	'.ai-qos .ai-toggle { display: inline-flex; align-items: center; gap: 5px; font-size: 0.86em; cursor: pointer; }',
	'.ai-qos .ai-alert { padding: 8px 10px; border-radius: 6px; border: 1px solid var(--ai-warn); color: var(--ai-warn); margin-bottom: 10px; font-size: 0.88em; }'
].join('\n');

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

function fmtBytes(v) {
	if (typeof v !== 'number' || !isFinite(v)) return '0 B';
	var units = ['B', 'KiB', 'MiB', 'GiB'];
	var i = 0, n = v;
	while (n >= 1024 && i < units.length - 1) { n /= 1024; i++; }
	return (i === 0 ? String(Math.round(n)) : n.toFixed(n >= 100 ? 0 : 1)) + ' ' + units[i];
}

return view.extend({
	render: function() {
		var loadedForms = false;
		var alerts = E('div', {});
		var ringMeta = E('div', { 'class': 'ai-hint' });
		var auditTable = E('div', {});

		var qInput = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'placeholder': _('Filter IP, domain, proto…') });
		var appInput = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'placeholder': _('App name or ID') });
		var limitSel = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': '50' }, '50'),
			E('option', { 'value': '100' }, '100'),
			E('option', { 'value': '200', 'selected': 'selected' }, '200'),
			E('option', { 'value': '500' }, '500')
		]);
		var refreshBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button' }, _('Refresh'));

		// WebDAV NAS controls
		var nasStatus = E('div', { 'class': 'ai-hint' });
		var nasMsg = E('span', { 'class': 'ai-msg' });
		var nasEn = E('input', { 'type': 'checkbox' });
		var nasUrl = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'placeholder': 'https://nas.local/webdav/airoha' });
		var nasUser = E('input', { 'type': 'text', 'class': 'cbi-input-text' });
		var nasPass = E('input', { 'type': 'password', 'class': 'cbi-input-text', 'autocomplete': 'new-password', 'placeholder': _('Leave blank to keep') });
		var nasClearPw = E('input', { 'type': 'checkbox' });
		var nasInsecure = E('input', { 'type': 'checkbox' });
		var nasFmt = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'jsonl' }, 'JSONL'),
			E('option', { 'value': 'csv' }, 'CSV')
		]);
		var nasLayout = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'monthly' }, _('monthly (YYYY-MM)')),
			E('option', { 'value': 'daily' }, _('daily (YYYY-MM-DD)')),
			E('option', { 'value': 'flat' }, _('flat'))
		]);
		var nasInt = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '30', 'max': '86400', 'value': '300' });
		var nasBatch = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '1', 'max': '4096', 'value': '256' });
		var nasSpool = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '64', 'max': '65536', 'value': '1024' });
		var nasHost = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '64' });
		var nasFilter = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '31' });
		var nasSrc = E('input', { 'type': 'checkbox', 'checked': 'checked' });
		var nasDst = E('input', { 'type': 'checkbox', 'checked': 'checked' });

		// Syslog controls
		var slStatus = E('div', { 'class': 'ai-hint' });
		var slMsg = E('span', { 'class': 'ai-msg' });
		var slEn = E('input', { 'type': 'checkbox' });
		var slMode = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'local' }, _('Local logger')),
			E('option', { 'value': 'udp' }, _('Remote UDP')),
			E('option', { 'value': 'tcp' }, _('Remote TCP'))
		]);
		var slServer = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'placeholder': '192.168.1.10' });
		var slPort = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '1', 'max': '65535', 'value': '514' });
		var slFmt = E('select', { 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'rfc5424_json' }, 'RFC5424 + JSON'),
			E('option', { 'value': 'cef' }, 'CEF'),
			E('option', { 'value': 'json' }, 'JSON')
		]);
		var slFac = E('select', { 'class': 'cbi-input-select' }, [
			'kern', 'user', 'daemon', 'auth', 'syslog', 'local0', 'local1', 'local2', 'local3', 'local4', 'local5', 'local6', 'local7'
		].map(function(v) { return E('option', { 'value': v }, v); }));
		var slSev = E('select', { 'class': 'cbi-input-select' }, [
			'emerg', 'alert', 'crit', 'err', 'warning', 'notice', 'info', 'debug'
		].map(function(v) { return E('option', { 'value': v }, v); }));
		var slInt = E('input', { 'type': 'number', 'class': 'cbi-input-text', 'min': '1', 'max': '300', 'value': '5' });
		var slHost = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '64' });
		var slFilter = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'maxlength': '31' });
		var slSrc = E('input', { 'type': 'checkbox', 'checked': 'checked' });
		var slDst = E('input', { 'type': 'checkbox', 'checked': 'checked' });

		function field(label, el) {
			return E('div', { 'class': 'ai-field' }, [E('label', {}, label), el]);
		}

		function setMsg(node, txt, cls) {
			node.textContent = txt || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function renderEvents(res) {
			if (!res || !res.ok) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('Audit ring unavailable'))]);
				return;
			}
			if (!res.available) {
				fill(alerts, [E('div', { 'class': 'ai-alert' }, _('/proc/net/airoha_dpi_audit is not present (load kmod-airoha-dpi).'))]);
				fill(auditTable, []);
				ringMeta.textContent = '';
				return;
			}
			fill(alerts, []);
			var ev = res.events || [];
			ringMeta.textContent = _('Showing %d matching events (%d total in 256-entry boottime ring).').format(ev.length, res.total || 0);
			if (!ev.length) {
				fill(auditTable, [E('div', { 'class': 'ai-hint' }, _('No audit events match the current filter.'))]);
				return;
			}
			var thead = E('thead', {}, E('tr', {}, [
				E('th', {}, _('Boottime (s)')),
				E('th', {}, _('App')),
				E('th', {}, _('Source IP')),
				E('th', {}, _('Dest IP')),
				E('th', {}, _('Proto / Port')),
				E('th', {}, _('SNI / Host / Match'))
			]));
			var tbody = E('tbody', {});
			for (var i = 0; i < ev.length; i++) {
				var e = ev[i];
				tbody.appendChild(E('tr', {}, [
					E('td', {}, String(e.ts || '')),
					E('td', {}, E('span', { 'class': 'ai-badge ai-accent' }, (e.app_name || ('app-' + e.app_id)) + ' (#' + e.app_id + ')')),
					E('td', {}, e.src || ''),
					E('td', {}, e.dst || ''),
					E('td', {}, (e.proto || '') + ':' + String(e.dport || 0)),
					E('td', {}, e.host || '')
				]));
			}
			fill(auditTable, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [thead, tbody]))]);
		}

		function renderServices(res) {
			if (!res || !res.ok) return;
			var nc = (res.nas && res.nas.config) ? res.nas.config : {};
			var nr = (res.nas && res.nas.runtime) ? res.nas.runtime : {};
			var sc = (res.syslog && res.syslog.config) ? res.syslog.config : {};
			var sr = (res.syslog && res.syslog.runtime) ? res.syslog.runtime : {};

			nasStatus.textContent = _('Status: %s · sent %d · failed %d · pending %d (%s)%s').format(
				nr.running ? _('running') : _('stopped'),
				nr.sent_events || 0,
				nr.failed_uploads || 0,
				nr.pending_files || 0,
				fmtBytes(nr.pending_bytes || 0),
				nr.last_error ? (' · ' + nr.last_error) : ''
			);
			nasStatus.className = 'ai-hint ' + (nr.last_error ? 'ai-warn' : (nr.running ? 'ai-ok' : 'ai-muted'));

			slStatus.textContent = _('Status: %s · mode %s · sent %d · failed %d%s').format(
				sr.running ? _('running') : _('stopped'),
				sr.mode || sc.mode || 'local',
				sr.sent || 0,
				sr.failed || 0,
				sr.last_error ? (' · ' + sr.last_error) : ''
			);
			slStatus.className = 'ai-hint ' + (sr.last_error ? 'ai-warn' : (sr.running ? 'ai-ok' : 'ai-muted'));

			if (!loadedForms) {
				loadedForms = true;
				nasEn.checked = (nc.enabled === true);
				nasUrl.value = nc.url || '';
				nasUser.value = nc.username || '';
				nasPass.placeholder = nc.password_set ? _('Stored (leave blank to keep)') : _('Password');
				nasInsecure.checked = (nc.insecure_tls === true);
				nasFmt.value = nc.format || 'jsonl';
				nasLayout.value = nc.subdir_layout || 'monthly';
				nasInt.value = String(nc.interval_s || 300);
				nasBatch.value = String(nc.batch_max || 256);
				nasSpool.value = String(nc.spool_max_kb || 1024);
				nasHost.value = nc.hostname || '';
				nasFilter.value = nc.filter_app || '';
				nasSrc.checked = (nc.include_src !== false);
				nasDst.checked = (nc.include_dst !== false);

				slEn.checked = (sc.enabled === true);
				slMode.value = sc.mode || 'local';
				slServer.value = sc.server || '';
				slPort.value = String(sc.port || 514);
				slFmt.value = sc.format || 'rfc5424_json';
				slFac.value = sc.facility || 'local5';
				slSev.value = sc.severity || 'info';
				slInt.value = String(sc.interval_s || 5);
				slHost.value = sc.hostname || '';
				slFilter.value = sc.filter_app || '';
				slSrc.checked = (sc.include_src !== false);
				slDst.checked = (sc.include_dst !== false);
			}
		}

		function refreshEvents() {
			var lim = parseInt(limitSel.value, 10) || 200;
			return callSafe(function() {
				return callAuditEvents(lim, appInput.value.trim(), qInput.value.trim());
			}).then(renderEvents);
		}

		function refresh() {
			return Promise.all([
				refreshEvents(),
				callSafe(callServiceStatus).then(renderServices)
			]);
		}

		function svcBtn(label, svc, act, msgNode) {
			var b = E('button', { 'type': 'button', 'class': 'btn cbi-button' }, label);
			b.addEventListener('click', function() {
				b.disabled = true;
				setMsg(msgNode, _('Running…'), 'ai-muted');
				callSafe(function() { return callServiceAction(svc, act); }).then(function(res) {
					b.disabled = false;
					if (res && res.ok)
						setMsg(msgNode, label + ': ' + (res.output || _('ok')), 'ai-ok');
					else
						setMsg(msgNode, label + ' ' + _('failed') + ': ' + (res && (res.output || res.error) || ''), 'ai-bad');
					refresh();
				});
			});
			return b;
		}

		var nasSaveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Save NAS'));
		nasSaveBtn.addEventListener('click', function() {
			nasSaveBtn.disabled = true;
			setMsg(nasMsg, _('Saving…'), 'ai-muted');
			callSafe(function() {
				return callSaveNasConfig(
					nasEn.checked, nasUrl.value.trim(), nasUser.value.trim(),
					nasPass.value.length ? nasPass.value : '__UNCHANGED__', nasClearPw.checked,
					nasInsecure.checked, nasFmt.value, nasLayout.value,
					parseInt(nasInt.value, 10) || 300,
					parseInt(nasBatch.value, 10) || 256,
					parseInt(nasSpool.value, 10) || 1024,
					nasHost.value.trim(), nasFilter.value.trim(),
					nasSrc.checked, nasDst.checked
				);
			}).then(function(res) {
				nasSaveBtn.disabled = false;
				if (res && res.ok) {
					nasPass.value = '';
					nasClearPw.checked = false;
					loadedForms = false;
					setMsg(nasMsg, _('WebDAV NAS settings saved'), 'ai-ok');
					refresh();
				} else {
					setMsg(nasMsg, _('Save failed') + ': ' + (res && res.error ? res.error : ''), 'ai-bad');
				}
			});
		});

		var slSaveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-save' }, _('Save Syslog'));
		slSaveBtn.addEventListener('click', function() {
			slSaveBtn.disabled = true;
			setMsg(slMsg, _('Saving…'), 'ai-muted');
			callSafe(function() {
				return callSaveSyslogConfig(
					slEn.checked, slMode.value, slServer.value.trim(),
					parseInt(slPort.value, 10) || 514, slFmt.value,
					slFac.value, slSev.value, slHost.value.trim(),
					parseInt(slInt.value, 10) || 5, slFilter.value.trim(),
					slSrc.checked, slDst.checked
				);
			}).then(function(res) {
				slSaveBtn.disabled = false;
				if (res && res.ok) {
					loadedForms = false;
					setMsg(slMsg, _('Syslog settings saved'), 'ai-ok');
					refresh();
				} else {
					setMsg(slMsg, _('Save failed') + ': ' + (res && res.error ? res.error : ''), 'ai-bad');
				}
			});
		});

		qInput.addEventListener('input', refreshEvents);
		appInput.addEventListener('input', refreshEvents);
		limitSel.addEventListener('change', refreshEvents);
		refreshBtn.addEventListener('click', refresh);

		var node = E('div', { 'class': 'ai-qos' }, [
			E('style', {}, CSS),
			alerts,
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Live DPI audit ring')),
				E('div', { 'class': 'ai-card' }, [
					E('div', { 'class': 'ai-row' }, [
						field(_('Search'), qInput),
						field(_('App filter'), appInput),
						field(_('Rows'), limitSel),
						E('div', { 'class': 'ai-field', 'style': 'flex:0 0 auto' }, [E('label', {}, ' '), refreshBtn])
					]),
					ringMeta,
					auditTable
				])
			]),
			E('div', { 'class': 'ai-section ai-grid2' }, [
				E('div', { 'class': 'ai-card' }, [
					E('h3', { 'class': 'ai-heading' }, _('WebDAV NAS audit exporter')),
					nasStatus,
					E('div', { 'class': 'ai-row', 'style': 'margin-top:8px' }, [
						E('label', { 'class': 'ai-toggle' }, [nasEn, ' ', _('Enable WebDAV archiver')]),
						E('label', { 'class': 'ai-toggle' }, [nasInsecure, ' ', _('Allow self-signed TLS')]),
						E('label', { 'class': 'ai-toggle' }, [nasSrc, ' ', _('Include src')]),
						E('label', { 'class': 'ai-toggle' }, [nasDst, ' ', _('Include dst')])
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('WebDAV URL'), nasUrl),
						field(_('Username'), nasUser),
						field(_('Password'), nasPass)
					]),
					E('div', { 'class': 'ai-row' }, [
						E('label', { 'class': 'ai-toggle' }, [nasClearPw, ' ', _('Clear stored password')])
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('Format'), nasFmt),
						field(_('Folder layout'), nasLayout),
						field(_('Interval (s)'), nasInt),
						field(_('Batch max'), nasBatch),
						field(_('Spool max (KiB)'), nasSpool),
						field(_('Hostname tag'), nasHost),
						field(_('App filter'), nasFilter)
					]),
					E('div', { 'class': 'ai-row' }, [
						nasSaveBtn,
						svcBtn(_('Test upload'), 'nas', 'test', nasMsg),
						svcBtn(_('Flush now'), 'nas', 'flush', nasMsg),
						svcBtn(_('Clear spool'), 'nas', 'clear', nasMsg),
						svcBtn(_('Reset stats'), 'nas', 'reset', nasMsg),
						nasMsg
					]),
					E('div', { 'class': 'ai-hint' }, _('Credentials are passed through a 0600 temporary curl config file and are never returned over ubus RPC.'))
				]),
				E('div', { 'class': 'ai-card' }, [
					E('h3', { 'class': 'ai-heading' }, _('Syslog audit forwarder')),
					slStatus,
					E('div', { 'class': 'ai-row', 'style': 'margin-top:8px' }, [
						E('label', { 'class': 'ai-toggle' }, [slEn, ' ', _('Enable syslog forwarder')]),
						E('label', { 'class': 'ai-toggle' }, [slSrc, ' ', _('Include src')]),
						E('label', { 'class': 'ai-toggle' }, [slDst, ' ', _('Include dst')])
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('Destination mode'), slMode),
						field(_('Server'), slServer),
						field(_('Port'), slPort),
						field(_('Format'), slFmt)
					]),
					E('div', { 'class': 'ai-row' }, [
						field(_('Facility'), slFac),
						field(_('Severity'), slSev),
						field(_('Poll interval (s)'), slInt),
						field(_('Hostname tag'), slHost),
						field(_('App filter'), slFilter)
					]),
					E('div', { 'class': 'ai-row' }, [
						slSaveBtn,
						svcBtn(_('Send test'), 'syslog', 'test', slMsg),
						svcBtn(_('Reset cursor'), 'syslog', 'clear', slMsg),
						svcBtn(_('Reset stats'), 'syslog', 'reset', slMsg),
						slMsg
					])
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
