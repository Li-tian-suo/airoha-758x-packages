// SPDX-License-Identifier: GPL-2.0-only
'use strict';

import { access, chmod, glob, lsdir, lstat, mkdir, open, popen, readfile, rename, stat, unlink } from 'fs';
import { parse_audit_line } from 'airoha.audit_event';

export const PACKAGE = 'airoha_audit_nas';
export const RUN_DIR = getenv('AIROHA_RUN_DIR') || '/var/run/airoha-qos';
export const SPOOL_DIR = getenv('AIROHA_AUDIT_SPOOL_DIR') || '/tmp/airoha-audit-spool';
export const STATE = RUN_DIR + '/nas.json';
export const FLUSH_RESULT = RUN_DIR + '/nas_flush.json';
export const DEFAULT_RING_CAP = 4096;
export const CHUNK_ENTRIES = 4096;
export const MIN_RAM_ENTRIES = 4096;
export const MAX_RAM_ENTRIES = 524288;
/* Estimated tmpfs footprint: active chunk (~320B/row) + gzipped cold chunks (~48B/row) */
export const HOT_BYTES_PER_ENTRY = 320;
export const COLD_BYTES_PER_ENTRY = 48;

export const SOURCES = [
	'tls_sni', 'quic_sni', 'http_host', 'audit_sni', 'oaf_bytes', 'bt_dpi',
	'port_sig', 'elephant', 'pps_guard', 'audit_dns', 'manual', 'exempt', 'nft_rule', 'none'
];

export const PRIVACY = [
	'include_mac', 'include_device_name', 'include_src_ip',
	'include_dst_ip', 'include_domain', 'include_category'
];

export const FORMATS = ['jsonl_gz', 'csv_gz', 'jsonl', 'csv'];
export const LAYOUTS = ['monthly', 'daily', 'flat'];
export const INTERVALS = [1, 3, 6, 12, 24];

const CATEGORIES = {
	'1': 'mobile_game', '2': 'pc_game', '3': 'voice_meeting', '4': 'remote_desk',
	'5': 'education', '6': 'im_chat', '7': 'video_live', '8': 'finance', '9': 'download_bulk',
	'10': 'custom', '25': 'bt_dpi', '26': 'elephant', '27': 'pps_guard',
	'28': 'manual', '29': 'console_game', '30': 'classify_custom', '31': 'other'
};

export function enabled(v) {
	return v === true || v === 1 || v === '1' || v === 'on' || v === 'true' || v === 'yes';
};

function whole(value, pattern) {
	let m = match('' + value, pattern);
	return !!(m && m[0] === '' + value);
}

function clean(v) {
	return replace('' + (v ?? ''), /[[:cntrl:]]+/g, ' ');
}

export function pad2(n) {
	let x = +n || 0;
	return x < 10 ? ('0' + x) : ('' + x);
};

export function estimate_ram_bytes(entries) {
	let n = +entries || MIN_RAM_ENTRIES;
	if (n < MIN_RAM_ENTRIES) n = MIN_RAM_ENTRIES;
	let hot = n < CHUNK_ENTRIES ? n : CHUNK_ENTRIES;
	let cold = n > CHUNK_ENTRIES ? (n - CHUNK_ENTRIES) : 0;
	return hot * HOT_BYTES_PER_ENTRY + cold * COLD_BYTES_PER_ENTRY;
};

/**
 * Inspect /proc/meminfo and compute safe memory-adaptive RAM buffer limits.
 */
export function detect_memory_profile(meminfo_text) {
	let txt = meminfo_text != null ? ('' + meminfo_text) : (readfile('/proc/meminfo') || '');
	let total_kb = 0, avail_kb = 0, free_kb = 0;
	for (let ln in split(txt, '\n')) {
		let m = match(ln, /^(MemTotal|MemAvailable|MemFree):[[:space:]]+([0-9]+)[[:space:]]+kB/);
		if (!m) continue;
		let kb = +m[2];
		if (m[1] == 'MemTotal') total_kb = kb;
		else if (m[1] == 'MemAvailable') avail_kb = kb;
		else if (m[1] == 'MemFree') free_kb = kb;
	}
	if (avail_kb <= 0) avail_kb = free_kb;
	let total_mb = int(total_kb / 1024);
	let avail_mb = int(avail_kb / 1024);

	/* Reserve >= 48 MiB headroom; cap spool budget to 12% of available RAM (max 32 MiB) */
	let usable_kb = avail_kb > 49152 ? (avail_kb - 49152) : 0;
	let budget_bytes = int((usable_kb * 1024) * 0.12);
	if (budget_bytes > 33554432) budget_bytes = 33554432;
	let hot_bytes = CHUNK_ENTRIES * HOT_BYTES_PER_ENTRY;
	let safe_max = MIN_RAM_ENTRIES;
	if (budget_bytes > hot_bytes) {
		let extra = int((budget_bytes - hot_bytes) / COLD_BYTES_PER_ENTRY);
		safe_max = int((CHUNK_ENTRIES + extra) / 4096) * 4096;
	}
	if (safe_max < MIN_RAM_ENTRIES) safe_max = MIN_RAM_ENTRIES;
	if (safe_max > MAX_RAM_ENTRIES) safe_max = MAX_RAM_ENTRIES;

	let recommended = 32768;
	if (avail_mb < 96) recommended = 8192;
	else if (avail_mb < 192) recommended = 16384;
	else if (avail_mb < 384) recommended = 32768;
	else if (avail_mb >= 512) recommended = 65536;
	if (recommended > safe_max) recommended = safe_max;

	let presets = [];
	for (let p in [4096, 8192, 16384, 32768, 65536, 131072, 262144, 524288]) {
		if (p <= safe_max)
			push(presets, { entries: p, est_bytes: estimate_ram_bytes(p) });
	}
	if (!length(presets))
		push(presets, { entries: MIN_RAM_ENTRIES, est_bytes: estimate_ram_bytes(MIN_RAM_ENTRIES) });

	return {
		total_kb,
		avail_kb,
		total_mb,
		avail_mb,
		safe_max_entries: safe_max,
		recommended_entries: recommended,
		presets
	};
};

export function validate_webdav_url(url) {
	let u = trim('' + (url ?? ''));
	if (u == '' || length(u) > 512)
		return null;
	if (match(u, /[[:cntrl:][:space:]?#"'\\]/))
		return null;
	if (!whole(u, /^https?:\/\/(\[[0-9a-fA-F:]+\]|[a-zA-Z0-9._-]+)(:[0-9]{1,5})?(\/[a-zA-Z0-9._~:@!$&()*+,;=\/%-]*)?$/))
		return null;
	let after_scheme = replace(u, /^https?:\/\//, '');
	let slash = index(after_scheme, '/');
	let authority = slash >= 0 ? substr(after_scheme, 0, slash) : after_scheme;
	if (index(authority, '@') >= 0)
		return null;
	let path_part = slash >= 0 ? substr(after_scheme, slash) : '';
	if (match(path_part, /(^|\/)\.\.(\/|$)/))
		return null;
	u = replace(u, /\/+$/, '');
	return u;
};

export function validate(raw, mem_profile) {
	raw = raw || {};
	let mem = mem_profile || detect_memory_profile();
	let max_cap = mem.safe_max_entries || MAX_RAM_ENTRIES;
	if (max_cap < MIN_RAM_ENTRIES) max_cap = MIN_RAM_ENTRIES;

	let ram_raw = '' + (raw.ram_max_entries ?? DEFAULT_RING_CAP);
	if (!whole(ram_raw, /^[0-9]{1,7}$/))
		return { error: 'Enter a valid RAM buffer entry count.' };
	let ram_entries = +ram_raw;
	if (ram_entries < MIN_RAM_ENTRIES || ram_entries > MAX_RAM_ENTRIES)
		return { error: 'RAM buffer size must be between 4096 and 524288 entries.' };

	let en = enabled(raw.enabled);
	let raw_url = trim('' + (raw.url ?? ''));
	let clean_url = raw_url != '' ? validate_webdav_url(raw_url) : '';
	if ((en || raw_url != '') && !clean_url)
		return { error: 'Enter a valid WebDAV HTTP/HTTPS URL (without embedded credentials or query strings).' };

	let user = '' + (raw.username ?? '');
	if (length(user) > 128 || match(user, /[[:cntrl:]]/))
		return { error: 'Invalid WebDAV username.' };
	let pass = '' + (raw.password ?? '');
	if (length(pass) > 256 || match(pass, /[\r\n]/) || index(pass, '\x00') >= 0)
		return { error: 'Invalid WebDAV password.' };

	let sched = raw.schedule_mode ?? 'daily';
	if (sched != 'daily' && sched != 'interval')
		return { error: 'Invalid schedule mode.' };

	let daily_time = trim('' + (raw.daily_time ?? '03:30'));
	let tm = match(daily_time, /^([0-9]{1,2}):([0-9]{2})$/);
	if (!tm || +tm[1] > 23 || +tm[2] > 59)
		return { error: 'Daily archive time must be HH:MM (00:00–23:59).' };
	daily_time = pad2(+tm[1]) + ':' + tm[2];

	let iv_raw = '' + (raw.interval_hours ?? 12);
	let iv = +iv_raw;
	if (!whole(iv_raw, /^[0-9]{1,2}$/) || index(INTERVALS, iv) < 0)
		return { error: 'Interval must be 1, 3, 6, 12, or 24 hours.' };

	let wm_raw = '' + (raw.watermark_pct ?? 85);
	let wm_pct = +wm_raw;
	if (!whole(wm_raw, /^[0-9]{1,3}$/) || wm_pct < 70 || wm_pct > 95)
		return { error: 'High-watermark threshold must be 70%–95%.' };

	let fmt = raw.format ?? 'jsonl_gz';
	if (index(FORMATS, fmt) < 0)
		return { error: 'Invalid archive file format.' };

	let layout = raw.subdir_layout ?? 'monthly';
	if (index(LAYOUTS, layout) < 0)
		return { error: 'Invalid archive directory layout.' };

	let ret_raw = '' + (raw.retain_days ?? 90);
	let retain = +ret_raw;
	if (!whole(ret_raw, /^[0-9]{1,4}$/) || retain < 0 || retain > 3650)
		return { error: 'Retention days must be 0–3650 (0 = keep forever).' };

	let hostname = trim('' + (raw.hostname ?? ''));
	if (hostname != '' && !whole(hostname, /^[a-zA-Z0-9][a-zA-Z0-9_.-]{0,62}$/))
		return { error: 'Invalid router identifier.' };

	let selected = raw.source ?? slice(SOURCES, 0, 10);
	if (type(selected) == 'string') selected = [selected];
	if (type(selected) != 'array' || length(selected) > length(SOURCES))
		return { error: 'Invalid event selection.' };
	let srcs = [];
	for (let s in selected) {
		if (index(SOURCES, s) < 0) return { error: 'Invalid event selection.' };
		if (index(srcs, s) < 0) push(srcs, s);
	}
	if (!length(srcs))
		return { error: 'Select at least one event type.' };

	let cfg = {
		enabled: en,
		ram_max_entries: ram_entries,
		url: clean_url,
		username: user,
		password: pass,
		insecure_tls: enabled(raw.insecure_tls),
		schedule_mode: sched,
		daily_time,
		interval_hours: iv,
		watermark_flush: enabled(raw.watermark_flush ?? '1'),
		watermark_pct: wm_pct,
		format: fmt,
		subdir_layout: layout,
		retain_days: retain,
		hostname,
		source: srcs
	};
	for (let key in PRIVACY)
		cfg[key] = enabled(raw[key] ?? '1');

	let warning = null;
	if (ram_entries > max_cap)
		warning = `Configured RAM buffer (${ram_entries}) exceeds recommended safe limit (${max_cap}) for available RAM.`;

	return { config: cfg, warning };
};

export function public_config(cfg) {
	let out = { ...cfg };
	out.has_password = !!(cfg && cfg.password && cfg.password != '');
	delete out.password;
	return out;
};

export function router_name(cfg) {
	let name = (cfg && cfg.hostname) ? cfg.hostname : trim(readfile('/proc/sys/kernel/hostname') || '');
	return whole(name, /^[a-zA-Z0-9][a-zA-Z0-9_.-]{0,62}$/) ? name : 'airoha';
};

export function next_schedule_ts(cfg, now_ts, last_flush_ts) {
	let now = +now_ts || time();
	if (!cfg) return now + 86400;
	if (cfg.schedule_mode == 'interval') {
		let step = ((+cfg.interval_hours || 12) * 3600);
		let anchor = (+last_flush_ts > 0 && +last_flush_ts <= now) ? +last_flush_ts : now;
		let next = anchor + step;
		while (next <= now) next += step;
		return next;
	}
	let tm = match(cfg.daily_time || '03:30', /^([0-9]{1,2}):([0-9]{2})$/);
	let want_h = tm ? +tm[1] : 3;
	let want_m = tm ? +tm[2] : 30;
	let lt = localtime(now);
	let cur_sec_of_day = lt.hour * 3600 + lt.min * 60 + lt.sec;
	let target_sec_of_day = want_h * 3600 + want_m * 60;
	let delta = target_sec_of_day - cur_sec_of_day;
	if (delta <= 0) delta += 86400;
	return now + delta;
};

export function format_record(cfg, e, names) {
	if (!e) return null;
	let obj = {
		seq: e.seq,
		ts: e.ts,
		family: e.family,
		proto: e.proto,
		sport: e.sport,
		dport: e.dport,
		source: e.source,
		cos: e.cos,
		audit_grp: e.audit_grp,
		bytes: e.bytes
	};
	if (e.app_id) obj.app_id = clean(e.app_id);
	if (e.app_name) obj.app_name = clean(e.app_name);
	if (cfg.include_category && CATEGORIES['' + e.audit_grp]) obj.category = CATEGORIES['' + e.audit_grp];
	if (cfg.include_domain && e.host) obj.host = clean(e.host);
	if (cfg.include_src_ip) obj.src = e.src;
	if (cfg.include_dst_ip) obj.dst = e.dst;
	if (cfg.include_mac && e.mac) obj.mac = e.mac;
	if (cfg.include_device_name && names) {
		let n = names[e.mac] || names[e.src];
		if (n && !iptoarr(n) && !match(n, /^([a-fA-F0-9]{2}:){5}[a-fA-F0-9]{2}$/))
			obj.device = clean(n);
	}
	return obj;
};

function csv_cell(v) {
	let s = '' + (v ?? '');
	if (match(s, /[",\r\n]/))
		return '"' + replace(s, /"/g, '""') + '"';
	return s;
}

export function csv_header() {
	return 'Seq,Timestamp,Device,LAN IP,LAN MAC,Proto,Remote IP,Remote Port,Source,Group,Category,App Name,App ID,Domain,CoS,Bytes';
};

export function format_csv_row(rec) {
	let lt = localtime(rec.ts || 0);
	let iso = `${lt.year}-${pad2(lt.mon)}-${pad2(lt.mday)} ${pad2(lt.hour)}:${pad2(lt.min)}:${pad2(lt.sec)}`;
	let cos_s = rec.cos === -2 ? 'BLOCK' : (rec.cos >= 0 ? ('Q' + rec.cos) : 'AUDIT');
	return join(',', map([
		rec.seq, iso, rec.device || '', rec.src || '', rec.mac || '',
		rec.proto == 17 ? 'UDP' : 'TCP', rec.dst || '', rec.dport || '',
		rec.source || '', rec.audit_grp || 0, rec.category || '',
		rec.app_name || '', rec.app_id || '', rec.host || '', cos_s, rec.bytes || 0
	], csv_cell));
};

export function build_archive_target(cfg, now_ts) {
	let ts = +now_ts || time();
	let lt = localtime(ts);
	let yyyy = '' + lt.year;
	let mm = pad2(lt.mon);
	let dd = pad2(lt.mday);
	let hh = pad2(lt.hour);
	let mi = pad2(lt.min);
	let ss = pad2(lt.sec);
	let host = router_name(cfg);
	let ext = cfg.format == 'csv_gz' ? 'csv.gz'
		: (cfg.format == 'jsonl' ? 'jsonl'
		: (cfg.format == 'csv' ? 'csv' : 'jsonl.gz'));
	let subdir = '';
	if (cfg.subdir_layout == 'monthly') subdir = `${yyyy}-${mm}`;
	else if (cfg.subdir_layout == 'daily') subdir = `${yyyy}-${mm}-${dd}`;
	let filename = `audit-${host}-${yyyy}${mm}${dd}-${hh}${mi}${ss}.${ext}`;
	let base = replace(cfg.url || '', /\/+$/, '');
	let dir_url = subdir != '' ? `${base}/${subdir}` : base;
	let full_url = `${dir_url}/${filename}`;
	return {
		base_url: base,
		subdir,
		dir_url,
		filename,
		full_url,
		rel_path: subdir != '' ? `${subdir}/${filename}` : filename
	};
};

export function parse_webdav_hrefs(xml_text) {
	let txt = '' + (xml_text ?? '');
	let out = [];
	let seen = {};
	let parts = split(txt, '<');
	for (let p in parts) {
		let m = match(p, /^([a-zA-Z0-9_-]+:)?[hH][rR][eE][fF][^>]*>([^<]+)/);
		if (!m) continue;
		let href = trim(m[2]);
		if (href == '' || seen[href]) continue;
		seen[href] = true;
		let clean_href = replace(href, /\/+$/, '');
		let segs = split(clean_href, '/');
		let base = length(segs) ? segs[length(segs) - 1] : '';
		if (base == '') continue;
		let fm = match(base, /^audit-[a-zA-Z0-9_.-]+-([0-9]{4})([0-9]{2})([0-9]{2})-[0-9]{6}\.(jsonl|csv)(\.gz)?$/);
		if (fm) {
			push(out, {
				kind: 'file',
				name: base,
				href,
				year: +fm[1],
				mon: +fm[2],
				mday: +fm[3]
			});
			continue;
		}
		let dm = match(base, /^([0-9]{4})-([0-9]{2})(-([0-9]{2}))?$/);
		if (dm) {
			push(out, {
				kind: 'dir',
				name: base,
				href,
				year: +dm[1],
				mon: +dm[2],
				mday: dm[4] ? +dm[4] : 28
			});
		}
	}
	return out;
};

export function is_archive_expired(year, mon, mday, retain_days, now_ts) {
	if (!retain_days || retain_days <= 0)
		return false;
	let lt = localtime(+now_ts || time());
	let days_since = (y, m, d) => {
		let a = int((14 - m) / 12);
		let yy = y + 4800 - a;
		let mm = m + 12 * a - 3;
		return d + int((153 * mm + 2) / 5) + 365 * yy + int(yy / 4) - int(yy / 100) + int(yy / 400) - 32045;
	};
	let age_days = days_since(lt.year, lt.mon, lt.mday) - days_since(+year, +mon, +mday);
	return age_days > retain_days;
};

export function curl_quote(s) {
	let t = '' + (s ?? '');
	t = replace(t, /\\/g, '\\\\');
	t = replace(t, /"/g, '\\"');
	return '"' + t + '"';
};

export function format_curl_config(cfg, connect_timeout, max_time) {
	let lines = [
		'silent',
		'show-error',
		`connect-timeout = ${+connect_timeout || 10}`,
		`max-time = ${+max_time || 60}`
	];
	if (cfg && cfg.username && cfg.username != '')
		push(lines, 'user = ' + curl_quote(cfg.username + ':' + (cfg.password || '')));
	if (cfg && cfg.insecure_tls)
		push(lines, 'insecure');
	return join('\n', lines) + '\n';
};

export function list_spool_segments(spool_dir) {
	let dir = spool_dir || SPOOL_DIR;
	let entries = lsdir(dir) || [];
	let segs = [];
	let total_events = 0;
	let total_bytes = 0;
	for (let name in entries) {
		let m = match(name, /^seg-([0-9]+)-([0-9]+)-([0-9]+)\.jsonl\.gz$/);
		if (!m) continue;
		let path = dir + '/' + name;
		let st = stat(path);
		if (!st) continue;
		let cnt = +m[3];
		push(segs, {
			name,
			path,
			first_seq: +m[1],
			last_seq: +m[2],
			count: cnt,
			bytes: st.size || 0
		});
		total_events += cnt;
		total_bytes += (st.size || 0);
	}
	sort(segs, (a, b) => (a.first_seq - b.first_seq) || (a.last_seq - b.last_seq));
	let active_path = dir + '/active.jsonl';
	let ast = stat(active_path);
	let active_bytes = ast ? (ast.size || 0) : 0;
	let active_count = 0;
	let meta_path = dir + '/active.meta';
	if (ast && active_bytes > 0) {
		let meta_raw = readfile(meta_path, 256);
		if (meta_raw) {
			try {
				let mo = json(meta_raw);
				if (mo && type(mo.count) == 'int') active_count = mo.count;
			} catch (e) {}
		}
		if (active_count <= 0) {
			let f = open(active_path, 'r');
			if (f) {
				while (f.read('line') != null) active_count++;
				f.close();
			}
		}
	}
	total_events += active_count;
	total_bytes += active_bytes;
	return {
		dir,
		segments: segs,
		active_path,
		active_count,
		active_bytes,
		total_events,
		total_bytes
	};
};

export function read_extended_audit_events(proc_events, spool_dir, max_entries) {
	let cap = +max_entries || DEFAULT_RING_CAP;
	let out = [];
	let seen = {};
	for (let e in (proc_events || [])) {
		if (!e || seen[e.seq]) continue;
		seen[e.seq] = true;
		push(out, e);
		if (length(out) >= cap)
			return out;
	}
	let sp = list_spool_segments(spool_dir);
	if (sp.total_events <= 0)
		return out;

	let append_jsonl_text = (txt) => {
		if (!txt || txt == '') return;
		let lines = split(txt, '\n');
		for (let i = length(lines) - 1; i >= 0; i--) {
			let ln = trim(lines[i]);
			if (ln == '') continue;
			let obj = null;
			try { obj = json(ln); } catch (e) {}
			if (!obj || obj.seq == null || seen[obj.seq]) continue;
			seen[obj.seq] = true;
			push(out, {
				seq: +obj.seq,
				ts: +obj.ts || 0,
				family: +obj.family || 4,
				proto: +obj.proto || 6,
				src: obj.src || '',
				sport: +obj.sport || 0,
				dst: obj.dst || '',
				dport: +obj.dport || 0,
				mac: obj.mac || '',
				cos: obj.cos != null ? +obj.cos : -1,
				source: obj.source || '',
				audit_grp: +obj.audit_grp || 0,
				app_id: obj.app_id || '',
				app_name: obj.app_name || '',
				host: obj.host || '',
				bytes: +obj.bytes || 0
			});
			if (length(out) >= cap)
				return;
		}
	};

	if (sp.active_bytes > 0)
		append_jsonl_text(readfile(sp.active_path));
	if (length(out) >= cap)
		return out;

	for (let i = length(sp.segments) - 1; i >= 0; i--) {
		let seg = sp.segments[i];
		let p = popen(['gzip', '-dc', seg.path], 'r');
		if (!p) continue;
		let txt = p.read('all') || '';
		p.close();
		append_jsonl_text(txt);
		if (length(out) >= cap)
			break;
	}
	return out;
};

export function read_delta(path, last_seq) {
	let f = open(path, 'r');
	if (!f) return null;
	let rows = [], first = null, oldest = null, malformed = 0, line;
	while ((line = f.read('line')) != null) {
		line = replace(line, /[\r\n]+$/, '');
		if (line == '') continue;
		let tab = index(line, '\t');
		let head = tab > 0 ? substr(line, 0, tab) : '';
		if (!whole(head, /^[0-9]+$/)) { malformed++; continue; }
		let seq = +head;
		if (first == null) first = seq;
		if (last_seq != null && seq <= last_seq) break;
		push(rows, line);
		oldest = seq;
	}
	f.close();
	let missed = 0;
	if (last_seq != null && oldest != null && oldest > last_seq + 1)
		missed = oldest - last_seq - 1;
	return { rows, last: first != null ? first : last_seq, missed, malformed };
};

export function decode(line) {
	return parse_audit_line(line);
};
