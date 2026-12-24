// SPDX-License-Identifier: GPL-2.0-only
'use strict';
'require view';
'require rpc';
'require poll';
'require dom';

var overview = rpc.declare({
	object: 'luci.airoha-qos-compat',
	method: 'overview',
	expect: { '': {} }
});
function value(v) { return v == null ? '—' : String(v); }

return view.extend({
	load: function() { return overview(); },
	render: function(data) {
		var container = E('div');
		function show(d) {
			var c = d.counters || {};
			var pairs = [
				[_('特征库版本'), d.catalog_version],
				[_('原始应用库条目'), d.catalog_count],
				[_('当前已载入应用'), c.apps_count],
				[_('域名特征'), c.dom_rules],
				[_('报文特征'), c.sig_rules],
				[_('已分类连接'), c.flows_classified],
				[_('TLS SNI 命中'), c.sni_hits],
				[_('QUIC 命中'), c.quic_hits],
				[_('HTTP Host 命中'), c.http_hits],
				[_('报文命中'), c.oaf_hits],
				[_('私有 CT 状态'), c.private_state_entries],
				[_('私有状态分配失败'), c.private_state_admission_failures]
			];
			var rows = [E('tr', { 'class': 'tr table-titles' }, [E('th', { 'class': 'th' }, _('指标')), E('th', { 'class': 'th' }, _('实测值'))])];
			for (var i = 0; i < pairs.length; i++)
				rows.push(E('tr', { 'class': 'tr' }, [E('td', { 'class': 'td' }, pairs[i][0]), E('td', { 'class': 'td' }, value(pairs[i][1]))]));
			var apps = [E('tr', { 'class': 'tr table-titles' }, [E('th', {}, _('应用')), E('th', {}, _('命中')), E('th', {}, _('已观察字节'))])];
			(d.apps || []).forEach(function(a) {
				apps.push(E('tr', { 'class': 'tr' }, [E('td', {}, String(a.name || a.id)), E('td', {}, value(a.hits)), E('td', {}, value(a.observed_bytes))]));
			});
			if (apps.length === 1)
				apps.push(E('tr', {}, E('td', { 'colspan': 3 }, _('暂无识别结果'))));
			dom.content(container, [
				E('h2', {}, _('Airoha 智能流控 · PonWrt 兼容测试')),
				E('div', { 'class': 'alert-message warning' }, _('只读兼容入口。物理限速与硬件 QoS 尚未验收，未启用。加速路径可能绕过软件统计；未知不等于零。')),
				E('p', {}, d.available ? _('DPI 模块可读') : _('DPI 模块尚未加载')),
				E('div', { 'class': 'cbi-section' }, E('table', { 'class': 'table' }, rows)),
				E('h3', {}, _('实际识别应用')),
				E('div', { 'class': 'cbi-section' }, E('table', { 'class': 'table' }, apps))
			]);
		}
		show(data);
		poll.add(function() { return overview().then(show); }, 3);
		return container;
	},
	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
