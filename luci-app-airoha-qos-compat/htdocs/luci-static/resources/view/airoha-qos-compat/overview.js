// SPDX-License-Identifier: GPL-2.0-only
'use strict';
'require view';
'require rpc';
'require poll';
'require dom';
'require ui';

var overview = rpc.declare({
	object: 'luci.airoha-qos-compat',
	method: 'overview',
	expect: { '': {} }
});
var devices = rpc.declare({ object:'luci.airoha-qos-compat', method:'devices', expect:{'':{}} });
var catalog = rpc.declare({ object:'luci.airoha-qos-compat', method:'catalog', expect:{'':{}} });
var preview = rpc.declare({ object:'luci.airoha-qos-compat', method:'preview',
	params:['mac','app_ids','up_kbps','down_kbps'], expect:{'':{}} });

function renderPolicy(inv, cat) {
	var host=E('select', {'class':'cbi-input-select'});
	var apps=E('select', {'class':'cbi-input-select','multiple':'multiple','size':10});
	var ul=E('input', {'class':'cbi-input-text','type':'number','min':0,'max':10000000,'step':1,'value':1000});
	var dl=E('input', {'class':'cbi-input-text','type':'number','min':0,'max':10000000,'step':1,'value':768});
	var result=E('div'), address=E('p'), select=[];
	function showHosts(d) {
		select=d.devices||[];
		dom.content(host,[E('option',{'value':''},_('请选择一个设备'))]);
		select.forEach(function(h){
			host.appendChild(E('option',{'value':h.mac,'disabled':h.previewable?null:'disabled'},h.mac+' ('+(h.ipv4||[]).join(', ')+')'+(h.previewable?'':' [地址待确认]')));
		});
		dom.content(address, d.reason||'');
	}
	host.addEventListener('change',function(){
		var h=select.find(function(x){return x.mac===host.value;});
		dom.content(address,h ? 'IPv4: '+(h.ipv4||[]).join(', ')+'；IPv6: '+(h.ipv6||[]).join(', ')+'。'+_('当前观察地址，不代表完整地址范围。') : '');
		dom.content(result,[]);
	});
	showHosts(inv);
	(cat.apps||[]).forEach(function(a){
		apps.appendChild(E('option',{'value':String(a.id),'disabled':a.domains?null:'disabled'},String(a.name||a.id)+' ['+String(a.id)+']'+(!a.domains?'（仅端口，不可用于应用限速）':'')));
	});
	var refresh=E('button',{'class':'btn','click':ui.createHandlerFn(this,function(){return devices().then(function(d){showHosts(d);dom.content(result,[]);});})},_('刷新设备'));
	var check=E('button',{'class':'btn cbi-button-action','click':ui.createHandlerFn(this,function(){
		var ids=Array.from(apps.selectedOptions).map(function(a){return a.value;});
		var up=Number(ul.value), down=Number(dl.value);
		if(!host.value||!ids.length||ids.length>16||ul.value===''||dl.value===''||!Number.isInteger(up)||!Number.isInteger(down)||up<0||down<0||up>10000000||down>10000000||!(up||down)){
			dom.content(result,E('div',{'class':'alert-message warning'},_('选择设备、1–16 个应用及有效整数速率。')));return Promise.resolve();
		}
		return preview(host.value,ids,up,down).then(function(p){
			if(!p.ok){dom.content(result,E('div',{'class':'alert-message warning'},String(p.reason||'校验失败')));return;}
			dom.content(result,[
				E('p',{},'nft -c: '+(p.nft_check?'PASS':'FAIL')+'；'+_('未启用限速')),
				E('p',{},'Group '+p.group+' / '+ p.rate.ul_kbps+' ↑ / '+p.rate.dl_kbps+' ↓ kbps'),
				E('p',{},_('命中域名')+': '+(p.domains||[]).join(', ')),
				E('p',{},_('忽略无法证明应用身份的端口规则')+': '+p.omitted_port_only_selectors),
				E('pre',{},String((p.scope||{}).batch||'')),
				E('div',{'class':'alert-message warning'},_('仅校验计划；IPv6 动态地址、既有 CT/PPE 加速仍待验证。不会修改防火墙或限速。'))
			]);
		}).catch(function(e){dom.content(result,E('div',{'class':'alert-message warning'},String(e)));});
	})},_('校验限速计划'));
	return E('div',{'class':'cbi-section'},[
		E('h3',{},_('应用限速配置预览')),
		E('p',{},_('仅使用原版特征库中的域名匹配。当前只提供配置校验，不启用策略。')),
		E('p',{},[E('label',{},_('受管设备 ')),host,' ',refresh]),address,
		E('p',{},[E('label',{},_('选择应用（最多16个）')),apps]),
		E('p',{},[E('label',{},_('上行 kbps ')),ul,' ',E('label',{},_('下行 kbps ')),dl,' ',check]),
		result
	]);
}
function value(v) { return v == null ? '��' : String(v); }

return view.extend({
	load: function() { return Promise.all([overview(), devices(), catalog()]); },
	render: function(data) {
		var container = E('div'), policy=renderPolicy(data[1],data[2]), page=E('div',{},[container,policy]);
		function show(d) {
			var c = d.counters || {};
			var pairs = [
				[_('������汾'), d.catalog_version],
				[_('ԭʼӦ�ÿ���Ŀ'), d.catalog_count],
				[_('��ǰ������Ӧ��'), c.apps_count],
				[_('��������'), c.dom_rules],
				[_('��������'), c.sig_rules],
				[_('�ѷ�������'), c.flows_classified],
				[_('TLS SNI ����'), c.sni_hits],
				[_('QUIC ����'), c.quic_hits],
				[_('HTTP Host ����'), c.http_hits],
				[_('��������'), c.oaf_hits],
				[_('˽�� CT ״̬'), c.private_state_entries],
				[_('˽��״̬����ʧ��'), c.private_state_admission_failures]
			];
			var rows = [E('tr', { 'class': 'tr table-titles' }, [E('th', { 'class': 'th' }, _('ָ��')), E('th', { 'class': 'th' }, _('ʵ��ֵ'))])];
			for (var i = 0; i < pairs.length; i++)
				rows.push(E('tr', { 'class': 'tr' }, [E('td', { 'class': 'td' }, pairs[i][0]), E('td', { 'class': 'td' }, value(pairs[i][1]))]));
			var apps = [E('tr', { 'class': 'tr table-titles' }, [E('th', {}, _('Ӧ��')), E('th', {}, _('����')), E('th', {}, _('�ѹ۲��ֽ�'))])];
			(d.apps || []).forEach(function(a) {
				apps.push(E('tr', { 'class': 'tr' }, [E('td', {}, String(a.name || a.id)), E('td', {}, value(a.hits)), E('td', {}, value(a.observed_bytes))]));
			});
			if (apps.length === 1)
				apps.push(E('tr', {}, E('td', { 'colspan': 3 }, _('����ʶ����'))));
			dom.content(container, [
				E('h2', {}, _('Airoha �������� �� PonWrt ���ݲ���')),
				E('div', { 'class': 'alert-message warning' }, _('ֻ��������ڡ�����������Ӳ�� QoS ��δ���գ�δ���á�����·�������ƹ�����ͳ�ƣ�δ֪�������㡣')),
				E('p', {}, d.available ? _('DPI ģ��ɶ�') : _('DPI ģ����δ����')),
				E('div', { 'class': 'cbi-section' }, E('table', { 'class': 'table' }, rows)),
				E('h3', {}, _('ʵ��ʶ��Ӧ��')),
				E('div', { 'class': 'cbi-section' }, E('table', { 'class': 'table' }, apps))
			]);
		}
		show(data[0]);
		poll.add(function() { return overview().then(show); }, 3);
		return page;
	},
	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
