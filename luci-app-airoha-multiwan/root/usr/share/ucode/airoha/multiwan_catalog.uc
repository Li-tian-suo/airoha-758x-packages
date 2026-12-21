// SPDX-License-Identifier: GPL-2.0-or-later
// Application signature catalog (378 apps via qos-v2 + built-in fallback),
// dnsmasq 2.93 nftset + per-WAN Split DNS renderer, and China ISP CIDR database manager.
'use strict';

import { access, readfile, stat } from 'fs';
import * as topo from 'airoha.multiwan_topo';

export const QOS_V2_APP_CATALOG_PATH = '/usr/share/airoha-qos/app_signatures.json';
export const ISP_BUILTIN_DIR         = '/usr/share/airoha-multiwan/isp';
export const ISP_CUSTOM_DIR          = '/etc/airoha-multiwan/isp';
export const DNSMASQ_CONF_FILENAME   = '90-airoha-multiwan.conf';

export const VALID_ISPS = ['ct', 'cu', 'cm', 'cernet', 'cn'];

export const ISP_META = {
	ct: {
		id: 'ct',
		name: 'China Telecom (CT)',
		file: 'ct.cidr',
		urls: [
			'https://fastly.jsdelivr.net/gh/gaoyifan/china-operator-ip@ip-lists/chinanet.txt',
			'https://raw.githubusercontent.com/gaoyifan/china-operator-ip/ip-lists/chinanet.txt'
		]
	},
	cu: {
		id: 'cu',
		name: 'China Unicom (CU)',
		file: 'cu.cidr',
		urls: [
			'https://fastly.jsdelivr.net/gh/gaoyifan/china-operator-ip@ip-lists/unicom.txt',
			'https://raw.githubusercontent.com/gaoyifan/china-operator-ip/ip-lists/unicom.txt'
		]
	},
	cm: {
		id: 'cm',
		name: 'China Mobile (CMCC)',
		file: 'cm.cidr',
		urls: [
			'https://fastly.jsdelivr.net/gh/gaoyifan/china-operator-ip@ip-lists/cmcc.txt',
			'https://raw.githubusercontent.com/gaoyifan/china-operator-ip/ip-lists/cmcc.txt'
		]
	},
	cernet: {
		id: 'cernet',
		name: 'CERNET',
		file: 'cernet.cidr',
		urls: [
			'https://fastly.jsdelivr.net/gh/gaoyifan/china-operator-ip@ip-lists/cernet.txt',
			'https://raw.githubusercontent.com/gaoyifan/china-operator-ip/ip-lists/cernet.txt'
		]
	},
	cn: {
		id: 'cn',
		name: 'Mainland China (CN)',
		file: 'cn.cidr',
		urls: [
			'https://fastly.jsdelivr.net/gh/gaoyifan/china-operator-ip@ip-lists/china.txt',
			'https://raw.githubusercontent.com/gaoyifan/china-operator-ip/ip-lists/china.txt'
		]
	}
};

/* Compact built-in fallback catalog used only when airoha-qos is not installed. */
const FALLBACK_CATALOG = {
	version: 'builtin-compact-v1',
	source: 'AN7581 Multi-WAN built-in compact catalog',
	categories: [
		{ id: 'mobile_game', name: 'Mobile Games', desc: 'Honor of Kings, Peacekeeper Elite, Genshin Impact, etc.' },
		{ id: 'pc_game', name: 'PC Games', desc: 'Steam, League of Legends, WeGame, Battle.net, etc.' },
		{ id: 'voice_meeting', name: 'Meetings & Voice', desc: 'Tencent Meeting, Zoom, Teams, DingTalk voice/video' },
		{ id: 'remote_desk', name: 'Remote Desktop', desc: 'Sunlogin, ToDesk, TeamViewer, RDP' },
		{ id: 'education', name: 'Online Education', desc: 'Online classroom and course platforms' },
		{ id: 'im_chat', name: 'Messaging', desc: 'WeChat, QQ, DingTalk, WeCom, Feishu' },
		{ id: 'video_live', name: 'Video & Live', desc: 'Bilibili, Douyin, iQIYI, Tencent Video, Youku, YouTube' },
		{ id: 'finance', name: 'Finance & Banking', desc: 'Alipay, UnionPay, major banks & brokerages' },
		{ id: 'download_bulk', name: 'Downloads & Cloud', desc: 'Baidu Netdisk, Aliyun Drive, Xunlei, Steam CDN, Speedtest' },
		{ id: 'custom', name: 'Web & Shopping', desc: 'Taobao, JD, GitHub, Apple, Microsoft' }
	],
	apps: [
		{ id: '12019', name: '王者荣耀', cat: 'mobile_game', domains: ['pvp.qq.com', 'smoba.qq.com'], tcp: ['20166', '31003', '50011-50016'], udp: ['17005', '5010'] },
		{ id: '12001', name: '和平精英', cat: 'mobile_game', tcp: ['17500', '31003'], udp: ['17000', '17005', '17777', '18301'] },
		{ id: 'oaf_genshin', name: '原神', cat: 'mobile_game', domains: ['mihoyo.com', 'hoyoverse.com', 'yuanshen.com'], udp: ['22101-22102'] },
		{ id: 'oaf_steam', name: 'Steam', cat: 'pc_game', domains: ['steampowered.com', 'steamcommunity.com', 'steamstatic.com'], udp: ['27000-27100'] },
		{ id: 'oaf_lol', name: '英雄联盟', cat: 'pc_game', domains: ['lol.qq.com', 'wegame.com.cn'] },
		{ id: 'oaf_wemeet', name: '腾讯会议', cat: 'voice_meeting', domains: ['meeting.tencent.com', 'wemeet.qq.com'] },
		{ id: 'oaf_zoom', name: 'Zoom', cat: 'voice_meeting', domains: ['zoom.us', 'zoom.com'] },
		{ id: 'oaf_sunlogin', name: '向日葵远程', cat: 'remote_desk', domains: ['oray.com', 'sunlogin.oray.com'] },
		{ id: 'oaf_todesk', name: 'ToDesk', cat: 'remote_desk', domains: ['todesk.com'] },
		{ id: 'oaf_wechat', name: '微信', cat: 'im_chat', domains: ['weixin.qq.com', 'wx.qq.com', 'wechat.com'] },
		{ id: 'oaf_qq', name: 'QQ', cat: 'im_chat', domains: ['qq.com', 'qpic.cn'] },
		{ id: 'oaf_dingtalk', name: '钉钉', cat: 'im_chat', domains: ['dingtalk.com', 'alicdn.com'] },
		{ id: 'oaf_feishu', name: '飞书', cat: 'im_chat', domains: ['feishu.cn', 'larksuite.com'] },
		{ id: 'oaf_bilibili', name: '哔哩哔哩', cat: 'video_live', domains: ['bilibili.com', 'bilivideo.com', 'hdslb.com', 'b23.tv'] },
		{ id: 'oaf_douyin', name: '抖音', cat: 'video_live', domains: ['douyin.com', 'douyinvod.com', 'douyinpic.com', 'bytedance.com'] },
		{ id: 'oaf_iqiyi', name: '爱奇艺', cat: 'video_live', domains: ['iqiyi.com', 'qiyi.com', 'iqiyipic.com'] },
		{ id: 'oaf_qqvideo', name: '腾讯视频', cat: 'video_live', domains: ['v.qq.com', 'video.qq.com'] },
		{ id: 'oaf_youku', name: '优酷', cat: 'video_live', domains: ['youku.com', 'ykimg.com'] },
		{ id: 'oaf_huya', name: '虎牙直播', cat: 'video_live', domains: ['huya.com', 'msstatic.com'] },
		{ id: 'oaf_youtube', name: 'YouTube', cat: 'video_live', domains: ['youtube.com', 'googlevideo.com', 'ytimg.com'] },
		{ id: 'oaf_alipay', name: '支付宝', cat: 'finance', domains: ['alipay.com', 'alipayobjects.com'] },
		{ id: 'oaf_14001', name: '建设银行', cat: 'finance', domains: ['ccb.com'] },
		{ id: 'oaf_14005', name: '招商银行', cat: 'finance', domains: ['cmbchina.com'] },
		{ id: 'oaf_14014', name: '银联在线', cat: 'finance', domains: ['95516.com'] },
		{ id: 'oaf_baidupan', name: '百度网盘', cat: 'download_bulk', domains: ['pan.baidu.com', 'baidupcs.com'] },
		{ id: 'oaf_7032', name: '阿里云盘', cat: 'download_bulk', domains: ['alipan.com', 'aliyundrive.com', 'aliyundrive.net'] },
		{ id: 'oaf_steamdl', name: 'Steam下载CDN', cat: 'download_bulk', domains: ['steamcontent.com'] },
		{ id: 'oaf_7150', name: 'Speedtest', cat: 'download_bulk', domains: ['speedtest.net', 'ooklaserver.net'] },
		{ id: 'oaf_4001', name: '淘宝 / 天猫', cat: 'custom', domains: ['taobao.com', 'tmall.com', 'tbcdn.cn'] },
		{ id: 'oaf_4002', name: '京东', cat: 'custom', domains: ['jd.com', '360buyimg.com', 'jdcdn.com'] },
		{ id: 'oaf_8087', name: 'GitHub', cat: 'custom', domains: ['github.com', 'githubusercontent.com', 'githubassets.com'] }
	]
};

/**
 * Validate and normalize a domain suffix (strips optional leading "*." / "." / "domain:").
 * Uses O(n) char-class + label split (avoids musl TRE NFA expansion on {0,61} quantifiers).
 */
export function valid_domain(raw) {
	let s = lc(trim('' + (raw ?? '')));
	if (s == '')
		return null;
	s = replace(s, /^(domain:|full:|geosite:)/, '');
	s = replace(s, /^\*+/, '');
	s = replace(s, /^\.+/, '');
	s = replace(s, /\.+$/, '');
	if (s == '' || length(s) > 253 || index(s, '.') < 0)
		return null;
	if (!match(s, /^[a-z0-9.-]+$/))
		return null;
	if (topo.valid_ipv4(s))
		return null;
	let labels = split(s, '.');
	if (length(labels) < 2)
		return null;
	for (let lab in labels) {
		let l = length(lab);
		if (l < 1 || l > 63 || substr(lab, 0, 1) == '-' || substr(lab, l - 1, 1) == '-')
			return null;
	}
	return s;
}

export function valid_isp_id(raw) {
	let s = lc(trim('' + (raw ?? '')));
	if (s == '')
		return '';
	return (index(VALID_ISPS, s) >= 0) ? s : null;
}

/**
 * True if hostname `host` equals `dom` or is a subdomain of `dom`.
 */
export function domain_matches(host, dom) {
	let h = valid_domain(host);
	let d = valid_domain(dom);
	if (!h || !d)
		return false;
	if (h == d)
		return true;
	let suf = '.' + d;
	return length(h) > length(suf) && substr(h, length(h) - length(suf)) == suf;
}

/**
 * Merge and deduplicate single ports and port ranges into sorted, non-overlapping nftables tokens.
 * Prevents `nft: conflicting intervals specified` when combining multiple game/app port signatures.
 */
export function merge_port_ranges(raw_ports) {
	let ranges = [];
	for (let raw in (raw_ports || [])) {
		let s = trim('' + (raw ?? ''));
		if (s == '')
			continue;
		for (let tok in split(s, /[ \t,]+/)) {
			if (tok == '')
				continue;
			let rm = match(tok, /^([0-9]+)-([0-9]+)$/);
			if (rm) {
				let a = int(rm[1]), b = int(rm[2]);
				if (a >= 1 && b <= 65535 && a <= b)
					push(ranges, [a, b]);
			} else if (match(tok, /^[0-9]+$/)) {
				let p = int(tok);
				if (p >= 1 && p <= 65535)
					push(ranges, [p, p]);
			}
		}
	}
	if (length(ranges) == 0)
		return [];

	sort(ranges, (x, y) => (x[0] != y[0]) ? (x[0] - y[0]) : (x[1] - y[1]));
	let merged = [ranges[0]];
	for (let i = 1; i < length(ranges); i++) {
		let cur = ranges[i];
		let prev = merged[length(merged) - 1];
		if (cur[0] <= prev[1] + 1) {
			if (cur[1] > prev[1])
				prev[1] = cur[1];
		} else {
			push(merged, [cur[0], cur[1]]);
		}
	}
	return map(merged, r => (r[0] == r[1]) ? sprintf('%d', r[0]) : sprintf('%d-%d', r[0], r[1]));
}

/**
 * Load the application signature catalog.
 * Automatically reuses `/usr/share/airoha-qos/app_signatures.json` (378 apps) when present,
 * falling back cleanly to the built-in compact catalog when qos-v2 is not installed.
 */
let _app_catalog_cache = { key: '', data: null };
let _isp_db_cache = { sig: '', data: null };

export function load_app_catalog(custom_path) {
	let path = custom_path || QOS_V2_APP_CATALOG_PATH;
	let st_info = (path && access(path, 'r')) ? stat(path) : null;
	let cache_key = st_info ? sprintf('%s:%d:%d', path, st_info.mtime || 0, st_info.size || 0) : ('fallback:' + (path || ''));
	if (_app_catalog_cache.data && _app_catalog_cache.key == cache_key)
		return _app_catalog_cache.data;

	let parsed = null;
	let source_kind = 'fallback';

	if (st_info) {
		let raw = readfile(path);
		if (raw && trim(raw) != '') {
			try {
				let obj = json(raw);
				if (type(obj) == 'object' && type(obj.apps) == 'array' && length(obj.apps) > 0) {
					parsed = obj;
					source_kind = 'qos_v2';
				}
			} catch (e) {}
		}
	}

	let base = parsed || FALLBACK_CATALOG;
	let cats = [];
	let cat_by_id = {};
	for (let c in (base.categories || [])) {
		if (!c || !c.id)
			continue;
		let item = {
			id: '' + c.id,
			name: '' + (c.name || c.id),
			desc: '' + (c.desc || ''),
			count: 0
		};
		push(cats, item);
		cat_by_id[item.id] = item;
	}

	let apps = [];
	let app_by_id = {};
	let apps_by_cat = {};
	for (let a in (base.apps || [])) {
		if (!a || !a.id)
			continue;
		let aid = '' + a.id;
		let cid = '' + (a.cat || 'custom');
		let doms = [];
		let dseen = {};
		for (let d in (a.domains || [])) {
			let vd = valid_domain(d);
			if (vd && !exists(dseen, vd)) {
				dseen[vd] = true;
				push(doms, vd);
			}
		}
		let tcp_p = merge_port_ranges(a.tcp || []);
		let udp_p = merge_port_ranges(a.udp || []);
		let item = {
			id: aid,
			name: '' + (a.name || aid),
			cat: cid,
			domains: doms,
			tcp: tcp_p,
			udp: udp_p
		};
		push(apps, item);
		app_by_id[aid] = item;
		if (!exists(apps_by_cat, cid))
			apps_by_cat[cid] = [];
		push(apps_by_cat[cid], item);
		if (exists(cat_by_id, cid))
			cat_by_id[cid].count++;
	}

	let result = {
		version: '' + (base.version || 'unknown'),
		source: '' + (base.source || ''),
		source_kind: source_kind,
		path: source_kind == 'qos_v2' ? path : 'builtin',
		categories: cats,
		cat_by_id: cat_by_id,
		apps: apps,
		app_by_id: app_by_id,
		apps_by_cat: apps_by_cat,
		app_count: length(apps)
	};
	_app_catalog_cache = { key: cache_key, data: result };
	return result;
}

/**
 * Prune redundant subdomains within a SINGLE rule's domain list
 * (e.g. if both "qq.com" and "pvp.qq.com" appear in the same rule, dnsmasq's
 * suffix match on "qq.com" already covers "pvp.qq.com").
 */
export function prune_redundant_domains(domains) {
	let uniq = [];
	let seen = {};
	for (let raw in (domains || [])) {
		let d = valid_domain(raw);
		if (d && !exists(seen, d)) {
			seen[d] = true;
			push(uniq, d);
		}
	}
	/* Sort shortest first so parent domains appear before subdomains. */
	sort(uniq, (a, b) => (length(a) != length(b)) ? (length(a) - length(b)) : ((a < b) ? -1 : ((a > b) ? 1 : 0)));
	let kept = [];
	let kept_map = {};
	for (let d in uniq) {
		let parts = split(d, '.');
		let covered = false;
		for (let i = 1; i < length(parts) - 1; i++) {
			let parent = join('.', slice(parts, i));
			if (exists(kept_map, parent)) {
				covered = true;
				break;
			}
		}
		if (!covered) {
			kept_map[d] = true;
			push(kept, d);
		}
	}
	sort(kept);
	return kept;
}

/**
 * Expand a policy rule's match_app_cat + match_apps + match_domains into deduplicated
 * domain list and non-overlapping TCP/UDP port lists.
 */
export function resolve_rule_app_matches(rule, catalog) {
	let cat_list = topo.as_list(rule.match_app_cat);
	let app_list = topo.as_list(rule.match_apps);
	let dom_list = topo.as_list(rule.match_domains);

	let raw_doms = [];
	let raw_tcp = [];
	let raw_udp = [];
	let matched_apps = [];
	let app_seen = {};

	function add_app(a) {
		if (!a || exists(app_seen, a.id))
			return;
		app_seen[a.id] = true;
		push(matched_apps, a.id);
		for (let d in (a.domains || []))
			push(raw_doms, d);
		for (let p in (a.tcp || []))
			push(raw_tcp, p);
		for (let p in (a.udp || []))
			push(raw_udp, p);
	}

	if (catalog) {
		for (let cid in cat_list) {
			let list = catalog.apps_by_cat ? catalog.apps_by_cat[cid] : null;
			for (let a in (list || []))
				add_app(a);
		}
		for (let aid in app_list) {
			let a = catalog.app_by_id ? catalog.app_by_id[aid] : null;
			if (a)
				add_app(a);
		}
	}

	for (let raw_d in dom_list) {
		for (let tok in split('' + raw_d, /[ \t,\r\n]+/)) {
			let vd = valid_domain(tok);
			if (vd)
				push(raw_doms, vd);
		}
	}

	let domains = prune_redundant_domains(raw_doms);
	let tcp_ports = merge_port_ranges(raw_tcp);
	let udp_ports = merge_port_ranges(raw_udp);

	return {
		domains: domains,
		tcp_ports: tcp_ports,
		udp_ports: udp_ports,
		matched_app_ids: matched_apps,
		has_domains: length(domains) > 0,
		has_ports: length(tcp_ports) > 0 || length(udp_ports) > 0,
		active: length(domains) > 0 || length(tcp_ports) > 0 || length(udp_ports) > 0
	};
}

/**
 * Parse IPv4 CIDR text (newline/comma/space separated, ignoring '#' comments).
 */
export function parse_cidr_text(text) {
	let entries = [];
	let seen = {};
	let skipped = 0;
	if (!text)
		return { entries: entries, skipped: 0 };

	for (let raw_line in split('' + text, /\r?\n/)) {
		let hash = index(raw_line, '#');
		let clean = (hash >= 0) ? substr(raw_line, 0, hash) : raw_line;
		clean = trim(clean);
		if (clean == '')
			continue;
		for (let tok in split(clean, /[ \t,]+/)) {
			if (tok == '')
				continue;
			let v = topo.valid_ipv4_cidr(tok);
			if (!v) {
				skipped++;
				continue;
			}
			if (!exists(seen, v)) {
				seen[v] = true;
				push(entries, v);
			}
		}
	}
	return { entries: entries, skipped: skipped };
}

/**
 * Load an ISP CIDR database (prefers /etc/airoha-multiwan/isp/<id>.cidr,
 * falls back to built-in offline baseline /usr/share/airoha-multiwan/isp/<id>.cidr).
 */
export function load_isp_entries(isp_id, opts) {
	let id = valid_isp_id(isp_id);
	if (!id || id == '')
		return { id: '', source: 'invalid', path: '', entries: [], count: 0, mtime: 0 };

	let o = opts || {};
	let custom_dir = o.custom_dir || ISP_CUSTOM_DIR;
	let builtin_dir = o.builtin_dir || ISP_BUILTIN_DIR;
	let meta = ISP_META[id];
	let custom_path = custom_dir + '/' + meta.file;
	let builtin_path = builtin_dir + '/' + meta.file;

	let chosen_path = null;
	let source = 'missing';
	if (access(custom_path, 'r')) {
		let raw = readfile(custom_path);
		let parsed = parse_cidr_text(raw);
		if (length(parsed.entries) > 0) {
			let st = stat(custom_path);
			return {
				id: id,
				name: meta.name,
				source: 'custom',
				path: custom_path,
				entries: parsed.entries,
				count: length(parsed.entries),
				mtime: st ? (st.mtime || 0) : 0
			};
		}
	}

	if (access(builtin_path, 'r')) {
		chosen_path = builtin_path;
		source = 'builtin';
		let raw = readfile(builtin_path);
		let parsed = parse_cidr_text(raw);
		let st = stat(builtin_path);
		return {
			id: id,
			name: meta.name,
			source: source,
			path: chosen_path,
			entries: parsed.entries,
			count: length(parsed.entries),
			mtime: st ? (st.mtime || 0) : 0
		};
	}

	return {
		id: id,
		name: meta.name,
		source: 'missing',
		path: '',
		entries: [],
		count: 0,
		mtime: 0
	};
}

function count_cidr_lines(path) {
	if (!path || !access(path, 'r'))
		return 0;
	let raw = readfile(path);
	if (!raw)
		return 0;
	let n = 0;
	for (let line in split(raw, '\n')) {
		let s = trim(line);
		if (s != '' && substr(s, 0, 1) != '#')
			n++;
	}
	return n;
}

/**
 * Inspect all 5 built-in / custom ISP CIDR databases for UI display (fast line-count O(n)).
 */
export function inspect_isp_db(opts) {
	let o = opts || {};
	let custom_dir = o.custom_dir || ISP_CUSTOM_DIR;
	let builtin_dir = o.builtin_dir || ISP_BUILTIN_DIR;

	let sig_parts = [custom_dir, builtin_dir];
	let stats = {};
	for (let id in VALID_ISPS) {
		let meta = ISP_META[id];
		let bpath = builtin_dir + '/' + meta.file;
		let cpath = custom_dir + '/' + meta.file;
		let bs = access(bpath, 'r') ? stat(bpath) : null;
		let cs = access(cpath, 'r') ? stat(cpath) : null;
		stats[id] = { bpath: bpath, cpath: cpath, bs: bs, cs: cs };
		push(sig_parts, sprintf('%s:%d:%d:%d:%d', id,
			bs ? (bs.mtime || 0) : 0, bs ? (bs.size || 0) : 0,
			cs ? (cs.mtime || 0) : 0, cs ? (cs.size || 0) : 0));
	}
	let sig = join('|', sig_parts);
	if (_isp_db_cache.data && _isp_db_cache.sig == sig)
		return _isp_db_cache.data;

	let out = [];
	for (let id in VALID_ISPS) {
		let meta = ISP_META[id];
		let st_rec = stats[id];
		let bcnt = st_rec.bs ? count_cidr_lines(st_rec.bpath) : 0;
		let ccnt = st_rec.cs ? count_cidr_lines(st_rec.cpath) : 0;
		let has_custom = ccnt > 0;
		let source = has_custom ? 'custom' : (bcnt > 0 ? 'builtin' : 'missing');
		let st = has_custom ? st_rec.cs : (bcnt > 0 ? st_rec.bs : null);
		push(out, {
			id: id,
			name: meta.name,
			source: source,
			count: has_custom ? ccnt : bcnt,
			builtin_count: bcnt,
			has_custom: has_custom,
			mtime: st ? (st.mtime || 0) : 0
		});
	}
	_isp_db_cache = { sig: sig, data: out };
	return out;
}

function is_svc_online(svc_id, health_map) {
	if (!health_map || !exists(health_map, svc_id))
		return true;
	let st = health_map[svc_id];
	let status = (type(st) == 'object') ? (st.status || 'online') : ('' + st);
	return status != 'offline';
}

/**
 * Resolve per-WAN IPv4 DNS servers for Per-WAN Split DNS (Shared CDN anti-collision).
 * Priority per WAN:
 *   1. Explicit `service.split_dns` (valid IPv4)
 *   2. Static/custom `service.dns` (first unused IPv4)
 *   3. Live netifd `dns_servers` (including peer DNS even when peerdns=0)
 * Automatically avoids duplicate output-pin collisions across WANs by picking a distinct
 * secondary DNS server when two lines share the same primary ISP DNS.
 */
export function resolve_wan_split_dns(compiled, netifd, health_map) {
	let by_svc = {};
	let claimed_ip = {};
	let conflicts = [];

	for (let s in (compiled.services || [])) {
		if (!s.enabled || !topo.is_route_mode(s.mode) || s.defaultroute === false)
			continue;
		let meta = compiled.service_meta ? compiled.service_meta[s.id] : null;
		let nif = (netifd && meta && meta.iface) ? netifd[meta.iface] : null;
		let online = is_svc_online(s.id, health_map);

		let cands = [];
		let cseen = {};
		function add_cand(ip, src) {
			let v = topo.valid_ipv4(ip);
			if (v && !exists(cseen, v)) {
				cseen[v] = true;
				push(cands, { ip: v, source: src });
			}
		}

		if (s.split_dns && s.split_dns != '')
			add_cand(s.split_dns, 'split_dns');
		for (let d in (s.dns || []))
			add_cand(d, 'static_dns');
		if (nif && type(nif.dns_servers) == 'array') {
			for (let d in nif.dns_servers)
				add_cand(d, 'peerdns');
		}

		let chosen = null;
		let shared_conflict = false;
		for (let c in cands) {
			if (!exists(claimed_ip, c.ip)) {
				chosen = c;
				claimed_ip[c.ip] = s.id;
				break;
			}
		}
		if (!chosen && length(cands) > 0) {
			chosen = cands[0];
			shared_conflict = true;
			push(conflicts, {
				service_id: s.id,
				ip: chosen.ip,
				owner_service: claimed_ip[chosen.ip]
			});
		}

		by_svc[s.id] = {
			service_id: s.id,
			ip: chosen ? chosen.ip : '',
			source: chosen ? chosen.source : 'none',
			online: online,
			shared_conflict: shared_conflict
		};
	}

	return {
		by_svc: by_svc,
		conflicts: conflicts
	};
}

/**
 * Parse `dnsmasq --version` output to determine whether `nftset` support is compiled in.
 * Vanilla OpenWrt ships basic `dnsmasq` (`no-nftset`), while `dnsmasq-full` ships `nftset`.
 */
export function parse_dnsmasq_nftset_support(version_text) {
	if (type(version_text) != 'string' || version_text == '')
		return false;
	for (let line in split(version_text, '\n')) {
		if (index(line, 'Compile time options:') < 0)
			continue;
		let opts = split(trim(line), /\s+/);
		if (index(opts, 'nftset') >= 0)
			return true;
		if (index(opts, 'no-nftset') >= 0)
			return false;
	}
	return false;
}

/**
 * Pure renderer for `90-airoha-multiwan.conf` (dnsmasq 2.93 --conf-dir drop-in).
 * Emits:
 *   1. `nftset=/d1/d2/.../4#inet#airoha_mwan#mwan_dom_<rid>_v4,...` (chunked <= 20 domains/line)
 *      when `opts.nftset_supported !== false` (skipped gracefully on OpenWrt basic `dnsmasq`).
 *   2. Per-WAN Split DNS `server=/d1/d2/.../<wan_dns_ip>` for single-WAN rules with split_dns=true
 *      when that target WAN is online, plus returns exact `output_pins` for nft `chain output`.
 */
export function render_dnsmasq_nftset_conf(compiled, raw_cfg, catalog, split_dns_info, health_map, autopilot_vrules, opts) {
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	let allow_nftset = !(opts && opts.nftset_supported === false);
	let res = {
		conf: '',
		has_entries: false,
		rule_matches: {},
		split_dns_rules: [],
		output_pins: [],
		total_domains: 0,
		nftset_lines: 0,
		nftset_skipped: false,
		warning: '',
		server_lines: 0
	};

	if (!g.enabled)
		return res;

	let svc_by_id = {};
	for (let s in (compiled.services || []))
		svc_by_id[s.id] = s;
	let sby = (split_dns_info && split_dns_info.by_svc) ? split_dns_info.by_svc : {};

	/* Map each domain -> ordered unique list of nftset target specs so multi-rule overlaps work cleanly. */
	let dom_to_sets = {};
	let server_by_ip = {};
	let server_dom_claimed = {};
	let used_pin_ips = {};

	for (let r in (raw_cfg.rules || [])) {
		if (!topo.is_truthy(r.enabled ?? '1'))
			continue;
		let rid = topo.valid_id(r.id);
		if (!rid)
			continue;
		let rm = resolve_rule_app_matches(r, catalog);
		res.rule_matches[rid] = rm;
		if (!rm.has_domains)
			continue;

		let fam = r.family || 'ipv4';
		let targets = [];
		if (fam != 'ipv6')
			push(targets, sprintf('4#inet#airoha_mwan#mwan_dom_%s_v4', rid));
		if (fam != 'ipv4')
			push(targets, sprintf('6#inet#airoha_mwan#mwan_dom_%s_v6', rid));

		for (let d in rm.domains) {
			if (!exists(dom_to_sets, d))
				dom_to_sets[d] = [];
			for (let t in targets) {
				if (index(dom_to_sets[d], t) < 0)
					push(dom_to_sets[d], t);
			}
		}

		/* Per-WAN Split DNS: only when rule targets a specific routed WAN (not pool:*) and split_dns is on. */
		let tgt = trim('' + (r.target ?? ''));
		let want_split = topo.is_truthy(r.split_dns ?? '1');
		if (want_split && !match(tgt, /^pool:/) && exists(svc_by_id, tgt)) {
			let tsvc = svc_by_id[tgt];
			let dinfo = sby[tgt];
			let online = is_svc_online(tgt, health_map);
			let strict_reject = ((r.on_offline || 'fallback') == 'reject');
			/* Emit server=/dom/<wan_dns> when WAN is online (skip when offline & fallback so DNS never hangs). */
			if (tsvc.enabled && topo.is_route_mode(tsvc.mode) && tsvc.defaultroute !== false &&
			    dinfo && dinfo.ip && dinfo.ip != '' && (online || strict_reject)) {
				let claimed_here = 0;
				if (!exists(server_by_ip, dinfo.ip))
					server_by_ip[dinfo.ip] = [];
				for (let d in rm.domains) {
					if (!exists(server_dom_claimed, d)) {
						server_dom_claimed[d] = tgt;
						push(server_by_ip[dinfo.ip], d);
						claimed_here++;
					}
				}
				if (claimed_here > 0) {
					push(res.split_dns_rules, {
						rule_id: rid,
						service_id: tgt,
						dns_ip: dinfo.ip,
						source: dinfo.source,
						domains_count: claimed_here,
						shared_conflict: !!dinfo.shared_conflict
					});
					if (online && !dinfo.shared_conflict && !exists(used_pin_ips, dinfo.ip)) {
						used_pin_ips[dinfo.ip] = tgt;
						push(res.output_pins, { ip: dinfo.ip, service_id: tgt });
					}
				}
			}
		}
	}

	/* Stage 3b (v2.3): Auto-Pilot classified per-WAN virtual buckets (@mwan_ap_<svc>_v4/v6 + Split DNS).
	 * Strictly subordinate to explicit rules above: never steals a domain already claimed by an explicit rule.
	 */
	for (let vr in (autopilot_vrules || [])) {
		let tgt = trim('' + (vr?.svc_id ?? ''));
		if (tgt == '' || !exists(svc_by_id, tgt))
			continue;
		let tsvc = svc_by_id[tgt];
		let online = is_svc_online(tgt, health_map);
		if (!tsvc.enabled || !topo.is_route_mode(tsvc.mode) || tsvc.defaultroute === false || !online)
			continue;
		let vr_doms = prune_redundant_domains(vr.domains || []);
		if (length(vr_doms) == 0)
			continue;
		let ap_targets = [
			sprintf('4#inet#airoha_mwan#mwan_ap_%s_v4', tgt),
			sprintf('6#inet#airoha_mwan#mwan_ap_%s_v6', tgt)
		];
		for (let d in vr_doms) {
			if (!exists(dom_to_sets, d))
				dom_to_sets[d] = [];
			for (let t in ap_targets) {
				if (index(dom_to_sets[d], t) < 0)
					push(dom_to_sets[d], t);
			}
		}
		let dinfo = sby[tgt];
		if (dinfo && dinfo.ip && dinfo.ip != '') {
			let claimed_here = 0;
			if (!exists(server_by_ip, dinfo.ip))
				server_by_ip[dinfo.ip] = [];
			for (let d in vr_doms) {
				if (!exists(server_dom_claimed, d)) {
					server_dom_claimed[d] = tgt;
					push(server_by_ip[dinfo.ip], d);
					claimed_here++;
				}
			}
			if (claimed_here > 0) {
				push(res.split_dns_rules, {
					rule_id: 'autopilot:' + tgt,
					service_id: tgt,
					dns_ip: dinfo.ip,
					source: dinfo.source,
					domains_count: claimed_here,
					shared_conflict: !!dinfo.shared_conflict
				});
				if (!dinfo.shared_conflict && !exists(used_pin_ips, dinfo.ip)) {
					used_pin_ips[dinfo.ip] = tgt;
					push(res.output_pins, { ip: dinfo.ip, service_id: tgt });
				}
			}
		}
	}

	let all_doms = sort(keys(dom_to_sets));
	res.total_domains = length(all_doms);
	if (res.total_domains == 0)
		return res;

	/* Group domains sharing the exact same nftset target string into compact <=20-domain lines. */
	let groups = {};
	for (let d in all_doms) {
		let spec = join(',', dom_to_sets[d]);
		if (!exists(groups, spec))
			groups[spec] = [];
		push(groups[spec], d);
	}

	let lines = [
		'# Auto-generated by luci-app-airoha-multiwan v2.1 — DO NOT EDIT',
		'# Populates @mwan_dom_<rule>_v4/v6 sets via dnsmasq 2.93 --nftset',
		'# and isolates Shared CDN edge IPs via Per-WAN Split DNS (server=/dom/<wan_dns>).'
	];

	const CHUNK = 20;
	if (allow_nftset) {
		for (let spec in sort(keys(groups))) {
			let dlist = groups[spec];
			for (let i = 0; i < length(dlist); i += CHUNK) {
				let sl = slice(dlist, i, i + CHUNK);
				push(lines, sprintf('nftset=/%s/%s', join('/', sl), spec));
				res.nftset_lines++;
			}
		}
	} else {
		res.nftset_skipped = true;
		res.warning = 'dnsmasq lacks nftset support (OpenWrt default dnsmasq); skipped nftset= rules to keep DNS working. Install dnsmasq-full for domain/app policy steering.';
	}

	let server_ips = sort(keys(server_by_ip));
	if (length(server_ips) > 0) {
		push(lines, '# Per-WAN Split DNS (Shared CDN anti-collision)');
		for (let sip in server_ips) {
			let dlist = sort(server_by_ip[sip]);
			for (let i = 0; i < length(dlist); i += CHUNK) {
				let sl = slice(dlist, i, i + CHUNK);
				push(lines, sprintf('server=/%s/%s', join('/', sl), sip));
				res.server_lines++;
			}
		}
	}

	res.has_entries = (res.nftset_lines > 0 || res.server_lines > 0);
	res.conf = res.has_entries ? (join('\n', lines) + '\n') : '';
	return res;
}
