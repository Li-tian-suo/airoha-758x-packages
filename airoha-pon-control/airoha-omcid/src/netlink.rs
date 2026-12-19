// SPDX-License-Identifier: GPL-2.0-only
//! Minimal generic-netlink client using std and direct libc FFI.
//!
//! No `libnl`, no rust-crates.  All integer attributes are explicitly encoded
//! little-endian because the shared `airoha_netlink_uapi.h` fixes the ABI as
//! little-endian regardless of host CPU.

use std::ffi::c_void;
use std::io;
use std::ptr;
use std::time::Duration;

use crate::error::Error;
use crate::uapi;

const AF_NETLINK: i32 = 16;
const NETLINK_GENERIC: i32 = 16;
const SOCK_RAW: i32 = 3;
const SOCK_CLOEXEC: i32 = 0x80000;
const SOL_NETLINK: i32 = 270;
const NETLINK_CAP_ACK: i32 = 10;
const NETLINK_EXT_ACK: i32 = 11;
const NETLINK_ADD_MEMBERSHIP: i32 = 1;
const MSG_DONTWAIT: i32 = 0x40;

const NLMSG_ERROR: u16 = 2;
const NLMSG_DONE: u16 = 3;
const NLM_F_REQUEST: u16 = 0x01;
const NLM_F_ACK: u16 = 0x04;
const NLM_F_CAPPED: u16 = 0x0100;

const GENL_ID_CTRL: u16 = 0x10;
const CTRL_CMD_GETFAMILY: u8 = 3;
const CTRL_ATTR_FAMILY_ID: u16 = 1;
const CTRL_ATTR_FAMILY_NAME: u16 = 2;
const CTRL_ATTR_MCAST_GROUPS: u16 = 7;
const CTRL_ATTR_MCAST_GRP_NAME: u16 = 1;
const CTRL_ATTR_MCAST_GRP_ID: u16 = 2;

const NLA_TYPE_MASK: u16 = 0x3fff;

const POLLIN: i16 = 0x0001;

#[repr(C)]
struct SockAddrNl {
    nl_family: u16,
    nl_pad: u16,
    nl_pid: u32,
    nl_groups: u32,
}

#[repr(C)]
struct PollFd {
    fd: i32,
    events: i16,
    revents: i16,
}

type SockLen = u32;

extern "C" {
    fn socket(domain: i32, ty: i32, protocol: i32) -> i32;
    fn bind(fd: i32, addr: *const c_void, len: SockLen) -> i32;
    fn getsockname(fd: i32, addr: *mut SockAddrNl, len: *mut SockLen) -> i32;
    fn setsockopt(fd: i32, level: i32, optname: i32, optval: *const c_void, optlen: SockLen) -> i32;
    fn sendto(
        fd: i32,
        buf: *const c_void,
        len: usize,
        flags: i32,
        addr: *const c_void,
        addrlen: SockLen,
    ) -> isize;
    fn recvfrom(
        fd: i32,
        buf: *mut c_void,
        len: usize,
        flags: i32,
        addr: *mut c_void,
        addrlen: *mut SockLen,
    ) -> isize;
    fn close(fd: i32) -> i32;
    fn poll(fds: *mut PollFd, nfds: u64, timeout: i32) -> i32;
}

fn align4(value: usize) -> usize {
    (value + 3) & !3
}

fn rd_u16(data: &[u8], offset: usize) -> Result<u16, Error> {
    let bytes = data
        .get(offset..offset + 2)
        .ok_or_else(|| Error::Protocol("short u16 in netlink data".into()))?;
    Ok(u16::from_le_bytes([bytes[0], bytes[1]]))
}

fn rd_u32(data: &[u8], offset: usize) -> Result<u32, Error> {
    let bytes = data
        .get(offset..offset + 4)
        .ok_or_else(|| Error::Protocol("short u32 in netlink data".into()))?;
    Ok(u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
}

/// One generic-netlink attribute ready to be serialised.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Attr {
    pub kind: u16,
    pub data: Vec<u8>,
}

impl Attr {
    pub fn bytes(kind: u16, data: &[u8]) -> Self {
        Self { kind, data: data.to_vec() }
    }

    pub fn u8(kind: u16, value: u8) -> Self {
        Self { kind, data: vec![value] }
    }

    pub fn u32(kind: u16, value: u32) -> Self {
        Self { kind, data: value.to_le_bytes().to_vec() }
    }

    pub fn u64(kind: u16, value: u64) -> Self {
        Self { kind, data: value.to_le_bytes().to_vec() }
    }

    pub fn string(kind: u16, value: &str) -> Self {
        let mut data = value.as_bytes().to_vec();
        if data.last() != Some(&0) {
            data.push(0);
        }
        Self { kind, data }
    }

    pub fn nested(kind: u16, attrs: &[Attr]) -> Self {
        Self { kind: kind | 0x8000, data: encode_attrs(attrs) }
    }

    pub fn serialise(&self, out: &mut Vec<u8>) {
        let len = 4 + self.data.len();
        out.extend_from_slice(&(len as u16).to_le_bytes());
        out.extend_from_slice(&self.kind.to_le_bytes());
        out.extend_from_slice(&self.data);
        while out.len() % 4 != 0 {
            out.push(0);
        }
    }
}

pub fn encode_attrs(attrs: &[Attr]) -> Vec<u8> {
    let mut out = Vec::new();
    for attr in attrs {
        attr.serialise(&mut out);
    }
    out
}

/// Decoded attribute list.  Attributes are retained in wire order, which is
/// relevant because some kernels append a common trailer after family attrs.
#[derive(Clone, Debug, Default)]
pub struct AttrList {
    entries: Vec<(u16, Vec<u8>)>,
}

impl AttrList {
    pub fn parse(data: &[u8]) -> Result<Self, Error> {
        let mut entries = Vec::new();
        let mut offset = 0usize;
        while offset + 4 <= data.len() {
            let len = rd_u16(data, offset)? as usize;
            let kind = rd_u16(data, offset + 2)? & NLA_TYPE_MASK;
            if len < 4 {
                return Err(Error::Protocol(format!("zero-length netlink attribute at {offset}")));
            }
            let end = offset.checked_add(len).ok_or_else(|| Error::Protocol("attribute overflow".into()))?;
            if end > data.len() {
                return Err(Error::Protocol(format!(
                    "netlink attribute {kind} length {len} exceeds message ({})",
                    data.len()
                )));
            }
            entries.push((kind, data[offset + 4..end].to_vec()));
            let aligned = align4(end);
            if aligned > data.len() {
                return Err(Error::Protocol("truncated netlink attribute padding".into()));
            }
            offset = aligned;
        }
        if offset < data.len() && data[offset..].iter().any(|byte| *byte != 0) {
            return Err(Error::Protocol("truncated netlink attribute padding".into()));
        }
        Ok(Self { entries })
    }

    pub fn iter(&self) -> std::slice::Iter<'_, (u16, Vec<u8>)> {
        self.entries.iter()
    }

    pub fn raw(&self, kind: u16) -> Option<&[u8]> {
        self.entries
            .iter()
            .find(|(entry_kind, _)| *entry_kind == kind)
            .map(|(_, data)| data.as_slice())
    }

    pub fn raw_all(&self, kind: u16) -> Vec<&[u8]> {
        self.entries
            .iter()
            .filter(|(entry_kind, _)| *entry_kind == kind)
            .map(|(_, data)| data.as_slice())
            .collect()
    }

    pub fn has(&self, kind: u16) -> bool {
        self.raw(kind).is_some()
    }

    pub fn bytes(&self, kind: u16) -> Result<Vec<u8>, Error> {
        self.raw(kind)
            .map(|data| data.to_vec())
            .ok_or_else(|| Error::NotFound(format!("netlink attribute {kind}")))
    }

    pub fn u8(&self, kind: u16) -> Result<u8, Error> {
        let data = self.raw(kind).ok_or_else(|| Error::NotFound(format!("netlink attribute {kind}")))?;
        if data.len() != 1 {
            return Err(Error::Protocol(format!("attribute {kind} is {} bytes, expected 1", data.len())));
        }
        Ok(data[0])
    }

    pub fn u16(&self, kind: u16) -> Result<u16, Error> {
        let data = self.raw(kind).ok_or_else(|| Error::NotFound(format!("netlink attribute {kind}")))?;
        if data.len() != 2 {
            return Err(Error::Protocol(format!("attribute {kind} is {} bytes, expected 2", data.len())));
        }
        Ok(u16::from_le_bytes([data[0], data[1]]))
    }

    pub fn u32(&self, kind: u16) -> Result<u32, Error> {
        let data = self.raw(kind).ok_or_else(|| Error::NotFound(format!("netlink attribute {kind}")))?;
        if data.len() != 4 {
            return Err(Error::Protocol(format!("attribute {kind} is {} bytes, expected 4", data.len())));
        }
        Ok(u32::from_le_bytes([data[0], data[1], data[2], data[3]]))
    }

    pub fn u64(&self, kind: u16) -> Result<u64, Error> {
        let data = self.raw(kind).ok_or_else(|| Error::NotFound(format!("netlink attribute {kind}")))?;
        if data.len() != 8 {
            return Err(Error::Protocol(format!("attribute {kind} is {} bytes, expected 8", data.len())));
        }
        let mut bytes = [0u8; 8];
        bytes.copy_from_slice(data);
        Ok(u64::from_le_bytes(bytes))
    }

    pub fn string(&self, kind: u16) -> Result<String, Error> {
        let data = self.raw(kind).ok_or_else(|| Error::NotFound(format!("netlink attribute {kind}")))?;
        let end = data.iter().position(|byte| *byte == 0).unwrap_or(data.len());
        String::from_utf8(data[..end].to_vec())
            .map_err(|_| Error::Protocol(format!("attribute {kind} is not UTF-8")))
    }

    pub fn nested(&self, kind: u16) -> Result<AttrList, Error> {
        let data = self.raw(kind).ok_or_else(|| Error::NotFound(format!("netlink attribute {kind}")))?;
        AttrList::parse(data)
    }
}

/// Resolved family IDs for the four Airoha Generic Netlink families.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct AirohaFamilies {
    pub xpon: u16,
    pub qos: u16,
    pub npu: u16,
    pub soc: u16,
}

impl AirohaFamilies {
    pub fn resolve(client: &mut NetlinkClient) -> Result<Self, Error> {
        Ok(Self {
            xpon: client.resolve_family(uapi::XPON_FAMILY)?.id,
            qos: client.resolve_family(uapi::QOS_FAMILY)?.id,
            npu: client.resolve_family(uapi::NPU_FAMILY)?.id,
            soc: client.resolve_family(uapi::SOC_FAMILY)?.id,
        })
    }
}

#[derive(Clone, Debug, Default)]
pub struct FamilyInfo {
    pub id: u16,
    pub groups: Vec<(String, u32)>,
}

#[derive(Clone, Debug)]
pub struct GenlMessage {
    pub cmd: u8,
    pub version: u8,
    pub seq: u32,
    pub attrs: AttrList,
}

/// Build a complete generic-netlink request message.  Exposed for unit tests
/// and for callers that want to inspect the wire bytes without a socket.
pub fn build_request(
    seq: u32,
    pid: u32,
    family: u16,
    cmd: u8,
    version: u8,
    flags: u16,
    attrs: &[Attr],
) -> Vec<u8> {
    let attrs_bytes = encode_attrs(attrs);
    let len = 16 + 4 + attrs_bytes.len();
    let mut out = Vec::with_capacity(align4(len));
    out.extend_from_slice(&(len as u32).to_le_bytes());
    out.extend_from_slice(&family.to_le_bytes());
    out.extend_from_slice(&flags.to_le_bytes());
    out.extend_from_slice(&seq.to_le_bytes());
    out.extend_from_slice(&pid.to_le_bytes());
    out.push(cmd);
    out.push(version);
    out.extend_from_slice(&0u16.to_le_bytes());
    out.extend_from_slice(&attrs_bytes);
    while out.len() % 4 != 0 {
        out.push(0);
    }
    out
}

pub struct NetlinkClient {
    fd: i32,
    pid: u32,
    seq: u32,
}

impl NetlinkClient {
    pub fn open() -> Result<Self, Error> {
        // SAFETY: plain linux syscall wrappers with fixed ABI-sized arguments.
        let fd = unsafe { socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC) };
        if fd < 0 {
            return Err(Error::Io(io::Error::last_os_error()));
        }
        let addr = SockAddrNl { nl_family: AF_NETLINK as u16, nl_pad: 0, nl_pid: 0, nl_groups: 0 };
        // SAFETY: addr is a valid sockaddr_nl for the duration of the call.
        if unsafe { bind(fd, &addr as *const SockAddrNl as *const c_void, std::mem::size_of::<SockAddrNl>() as SockLen) } < 0 {
            let err = io::Error::last_os_error();
            // SAFETY: fd is owned by this function and was successfully opened.
            unsafe { close(fd) };
            return Err(Error::Io(err));
        }
        let mut bound = SockAddrNl { nl_family: 0, nl_pad: 0, nl_pid: 0, nl_groups: 0 };
        let mut bound_len = std::mem::size_of::<SockAddrNl>() as SockLen;
        // SAFETY: bound points to a writable sockaddr_nl; bound_len is its size.
        if unsafe { getsockname(fd, &mut bound, &mut bound_len) } < 0 {
            let err = io::Error::last_os_error();
            // SAFETY: fd is still owned here.
            unsafe { close(fd) };
            return Err(Error::Io(err));
        }
        let enable: i32 = 1;
        // Request capped error ACKs and Extended ACK when supported by the kernel.
        // SAFETY: optval points to a valid i32; level/optname are Linux constants.
        unsafe {
            setsockopt(
                fd,
                SOL_NETLINK,
                NETLINK_CAP_ACK,
                &enable as *const i32 as *const c_void,
                std::mem::size_of::<i32>() as SockLen,
            );
            setsockopt(
                fd,
                SOL_NETLINK,
                NETLINK_EXT_ACK,
                &enable as *const i32 as *const c_void,
                std::mem::size_of::<i32>() as SockLen,
            );
        }
        Ok(Self { fd, pid: bound.nl_pid, seq: 1 })
    }

    fn next_seq(&mut self) -> u32 {
        let seq = self.seq;
        self.seq = self.seq.wrapping_add(1);
        if self.seq == 0 {
            self.seq = 1;
        }
        seq
    }

    fn send_message(&self, data: &[u8]) -> Result<(), Error> {
        let kernel = SockAddrNl { nl_family: AF_NETLINK as u16, nl_pad: 0, nl_pid: 0, nl_groups: 0 };
        // SAFETY: data is a valid byte slice and kernel is a valid sockaddr_nl.
        let sent = unsafe {
            sendto(
                self.fd,
                data.as_ptr() as *const c_void,
                data.len(),
                0,
                &kernel as *const SockAddrNl as *const c_void,
                std::mem::size_of::<SockAddrNl>() as SockLen,
            )
        };
        if sent < 0 {
            return Err(Error::Io(io::Error::last_os_error()));
        }
        if sent as usize != data.len() {
            return Err(Error::Protocol("short netlink send".into()));
        }
        Ok(())
    }

    fn recv_message(&self, flags: i32) -> Result<Vec<u8>, Error> {
        let mut buf = vec![0u8; 65536];
        loop {
            // SAFETY: buf is writable for its full length; no source address is requested.
            let got = unsafe {
                recvfrom(
                    self.fd,
                    buf.as_mut_ptr() as *mut c_void,
                    buf.len(),
                    flags,
                    ptr::null_mut(),
                    ptr::null_mut(),
                )
            };
            if got < 0 {
                let err = io::Error::last_os_error();
                if err.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(Error::Io(err));
            }
            buf.truncate(got as usize);
            return Ok(buf);
        }
    }

    /// Send one request and collect all data replies.  An ACK or NLMSG_DONE
    /// terminates the receive loop; a negative NLMSG_ERROR is returned as an
    /// error with the driver text when supplied.
    pub fn request(
        &mut self,
        family: u16,
        cmd: u8,
        version: u8,
        flags: u16,
        attrs: &[Attr],
    ) -> Result<Vec<GenlMessage>, Error> {
        let seq = self.next_seq();
        let req_flags = NLM_F_REQUEST | NLM_F_ACK | flags;
        let msg = build_request(seq, self.pid, family, cmd, version, req_flags, attrs);
        self.send_message(&msg)?;
        let mut replies = Vec::new();
        loop {
            let buf = self.recv_message(0)?;
            let mut offset = 0usize;
            let mut finished = false;
            while offset + 16 <= buf.len() {
                let len = rd_u32(&buf, offset)? as usize;
                if len < 16 || offset + len > buf.len() {
                    return Err(Error::Protocol("invalid netlink message length".into()));
                }
                let msg_type = rd_u16(&buf, offset + 4)?;
                let msg_flags = rd_u16(&buf, offset + 6)?;
                let msg_seq = rd_u32(&buf, offset + 8)?;
                let payload = &buf[offset + 16..offset + len];
                if msg_seq != seq {
                    offset = align4(offset + len);
                    continue;
                }
                match msg_type {
                    NLMSG_ERROR => {
                        if payload.len() < 4 {
                            return Err(Error::Protocol("short NLMSG_ERROR".into()));
                        }
                        let code = i32::from_le_bytes([payload[0], payload[1], payload[2], payload[3]]);
                        if code == 0 {
                            finished = true;
                        } else {
                            // nlmsgerr is { int error; struct nlmsghdr msg; } (20 bytes)
                            // followed by optional extended-ACK TLVs.  The airoha
                            // drivers use NL_SET_ERR_MSG(), so decode the extack
                            // message attribute instead of treating the payload as
                            // a raw C string.
                            let mut text = String::new();
                            let attr_off = if (msg_flags & NLM_F_CAPPED) != 0 {
                                20usize
                            } else if payload.len() >= 8 {
                                let orig_len = u32::from_le_bytes([
                                    payload[4],
                                    payload[5],
                                    payload[6],
                                    payload[7],
                                ]) as usize;
                                if orig_len >= 16 && 4 + align4(orig_len) <= payload.len() {
                                    4 + align4(orig_len)
                                } else {
                                    20usize
                                }
                            } else {
                                20usize
                            };
                            if payload.len() >= attr_off {
                                let tail = &payload[attr_off..];
                                let mut pos = 0usize;
                                while pos + 4 <= tail.len() {
                                    let alen = u16::from_le_bytes([tail[pos], tail[pos + 1]]) as usize;
                                    let atype = u16::from_le_bytes([tail[pos + 2], tail[pos + 3]]) & NLA_TYPE_MASK;
                                    if alen < 4 || pos + alen > tail.len() {
                                        break;
                                    }
                                    if atype == 1 {
                                        let raw = &tail[pos + 4..pos + alen];
                                        let end = raw.iter().position(|b| *b == 0).unwrap_or(raw.len());
                                        text = String::from_utf8_lossy(&raw[..end]).into_owned();
                                        break;
                                    }
                                    pos = align4(pos + alen);
                                }
                            } else if payload.len() > 4 {
                                let tail = &payload[4..];
                                let end = tail.iter().position(|byte| *byte == 0).unwrap_or(tail.len());
                                text = String::from_utf8_lossy(&tail[..end]).into_owned();
                            }
                            if text.is_empty() {
                                text = io::Error::from_raw_os_error(-code).to_string();
                            }
                            return Err(Error::NetlinkMessage(code, text));
                        }
                    }
                    NLMSG_DONE => {
                        finished = true;
                    }
                    with_data if with_data >= GENL_ID_CTRL => {
                        if payload.len() < 4 {
                            return Err(Error::Protocol("short generic-netlink header".into()));
                        }
                        let cmd = payload[0];
                        let version = payload[1];
                        let attrs = AttrList::parse(&payload[4..])?;
                        replies.push(GenlMessage { cmd, version, seq: msg_seq, attrs });
                        let _ = msg_flags;
                    }
                    _ => {}
                }
                offset = align4(offset + len);
            }
            if finished {
                break;
            }
        }
        Ok(replies)
    }

    pub fn resolve_family(&mut self, name: &str) -> Result<FamilyInfo, Error> {
        let attrs = [Attr::string(CTRL_ATTR_FAMILY_NAME, name)];
        // The nlctrl family advertises protocol version 2.
        let replies = self.request(GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 2, 0, &attrs)?;
        let reply = replies
            .first()
            .ok_or_else(|| Error::NotFound(format!("generic-netlink family {name}")))?;
        let id = reply.attrs.u16(CTRL_ATTR_FAMILY_ID)?;
        let mut groups = Vec::new();
        if let Some(group_data) = reply.attrs.raw(CTRL_ATTR_MCAST_GROUPS) {
            let outer = AttrList::parse(group_data)?;
            for (_index, nested_bytes) in outer.iter() {
                let nested = AttrList::parse(nested_bytes)?;
                let group_name = nested.string(CTRL_ATTR_MCAST_GRP_NAME).unwrap_or_default();
                let group_id = nested.u32(CTRL_ATTR_MCAST_GRP_ID).unwrap_or(0);
                if !group_name.is_empty() {
                    groups.push((group_name, group_id));
                }
            }
        }
        Ok(FamilyInfo { id, groups })
    }

    pub fn resolve_group(&mut self, family_name: &str, group_name: &str) -> Result<u32, Error> {
        let info = self.resolve_family(family_name)?;
        info.groups
            .iter()
            .find(|(name, _)| name == group_name)
            .map(|(_, id)| *id)
            .ok_or_else(|| Error::NotFound(format!("multicast group {family_name}:{group_name}")))
    }

    pub fn join_group(&self, group_id: u32) -> Result<(), Error> {
        let gid = group_id as i32;
        // SAFETY: gid is a valid i32 option value for NETLINK_ADD_MEMBERSHIP.
        let rc = unsafe {
            setsockopt(
                self.fd,
                SOL_NETLINK,
                NETLINK_ADD_MEMBERSHIP,
                &gid as *const i32 as *const c_void,
                std::mem::size_of::<i32>() as SockLen,
            )
        };
        if rc < 0 {
            return Err(Error::Io(io::Error::last_os_error()));
        }
        Ok(())
    }

    /// Wait until at least one datagram is ready or the timeout expires.
    pub fn wait_readable(&self, timeout: Duration) -> Result<bool, Error> {
        let mut pfd = PollFd { fd: self.fd, events: POLLIN, revents: 0 };
        let millis = timeout.as_millis().min(i32::MAX as u128) as i32;
        loop {
            // SAFETY: pfd is a valid pollfd array of one element.
            let rc = unsafe { poll(&mut pfd, 1, millis) };
            if rc < 0 {
                let err = io::Error::last_os_error();
                if err.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(Error::Io(err));
            }
            return Ok(rc > 0 && (pfd.revents & POLLIN) != 0);
        }
    }

    /// Drain one non-blocking batch of messages from a multicast socket.
    pub fn drain_events(&mut self) -> Result<Vec<GenlMessage>, Error> {
        let mut out = Vec::new();
        loop {
            match self.recv_message(MSG_DONTWAIT) {
                Ok(buf) => {
                    let mut offset = 0usize;
                    while offset + 16 <= buf.len() {
                        let len = rd_u32(&buf, offset)? as usize;
                        if len < 16 || offset + len > buf.len() {
                            break;
                        }
                        let msg_type = rd_u16(&buf, offset + 4)?;
                        let payload = &buf[offset + 16..offset + len];
                        if msg_type >= GENL_ID_CTRL && payload.len() >= 4 {
                            let attrs = AttrList::parse(&payload[4..])?;
                            out.push(GenlMessage {
                                cmd: payload[0],
                                version: payload[1],
                                seq: rd_u32(&buf, offset + 8)?,
                                attrs,
                            });
                        }
                        offset = align4(offset + len);
                    }
                }
                Err(Error::Io(err)) if err.kind() == io::ErrorKind::WouldBlock => break,
                Err(Error::Io(err)) if err.kind() == io::ErrorKind::Interrupted => continue,
                Err(err) => return Err(err),
            }
        }
        Ok(out)
    }

    pub fn wait_readable_any(&self, other_fd: Option<i32>, timeout: Duration) -> Result<bool, Error> {
        let mut pfds = [
            PollFd { fd: self.fd, events: POLLIN, revents: 0 },
            PollFd {
                fd: other_fd.unwrap_or(-1),
                events: if other_fd.is_some() { POLLIN } else { 0 },
                revents: 0,
            },
        ];
        let count = if other_fd.is_some() { 2 } else { 1 };
        let millis = timeout.as_millis().min(i32::MAX as u128) as i32;
        loop {
            // SAFETY: pfds is a valid 1- or 2-element pollfd array.
            let rc = unsafe { poll(pfds.as_mut_ptr(), count, millis) };
            if rc < 0 {
                let err = io::Error::last_os_error();
                if err.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(Error::Io(err));
            }
            return Ok(rc > 0);
        }
    }

    pub fn fd(&self) -> i32 {
        self.fd
    }
}

impl Drop for NetlinkClient {
    fn drop(&mut self) {
        // SAFETY: fd was returned by socket() and is closed exactly once here.
        unsafe { close(self.fd) };
    }
}

pub fn wait_readable_fd(fd: i32, timeout: Duration) -> Result<bool, Error> {
    let mut pfd = PollFd { fd, events: POLLIN, revents: 0 };
    let millis = timeout.as_millis().min(i32::MAX as u128) as i32;
    loop {
        // SAFETY: pfd is a valid single-element pollfd struct.
        let rc = unsafe { poll(&mut pfd as *mut PollFd, 1, millis) };
        if rc < 0 {
            let err = io::Error::last_os_error();
            if err.kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(Error::Io(err));
        }
        return Ok(rc > 0);
    }
}

/// Query a family and join its `events` multicast group.
pub fn open_event_client(family_name: &str) -> Result<NetlinkClient, Error> {
    let mut client = NetlinkClient::open()?;
    let family = client.resolve_family(family_name)?;
    let group_id = family
        .groups
        .iter()
        .find(|(name, _)| name == uapi::EVENTS_GROUP)
        .map(|(_, id)| *id)
        .ok_or_else(|| Error::NotFound(format!("{family_name}:{}", uapi::EVENTS_GROUP)))?;
    client.join_group(group_id)?;
    Ok(client)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn encodes_little_endian_u32_u64_and_nul_string() {
        let bytes = encode_attrs(&[
            Attr::u32(7, 0x1122_3344),
            Attr::u64(8, 0x0102_0304_0506_0708),
            Attr::string(9, "HWTC"),
        ]);
        assert_eq!(&bytes[0..4], &[8, 0, 7, 0]);
        assert_eq!(&bytes[4..8], &[0x44, 0x33, 0x22, 0x11]);
        // u64 attr starts at 8, header + payload = 12 bytes -> ends at 20
        assert_eq!(&bytes[8..12], &[12, 0, 8, 0]);
        assert_eq!(&bytes[12..20], &[8, 7, 6, 5, 4, 3, 2, 1]);
        // string attr at 20..32: len 9 => "HWTC\0" plus 3 pad bytes
        assert_eq!(&bytes[20..24], &[9, 0, 9, 0]);
        assert_eq!(&bytes[24..29], b"HWTC\0");
        assert_eq!(&bytes[29..32], &[0, 0, 0]);
        let parsed = AttrList::parse(&bytes).expect("parse own attrs");
        assert_eq!(parsed.u32(7).unwrap(), 0x1122_3344);
        assert_eq!(parsed.u64(8).unwrap(), 0x0102_0304_0506_0708);
        assert_eq!(parsed.string(9).unwrap(), "HWTC");
    }

    #[test]
    fn decodes_nested_attributes() {
        let nested = encode_attrs(&[
            Attr::string(1, "events"),
            Attr::u32(2, 42),
        ]);
        let attrs = encode_attrs(&[Attr::nested(7, &[Attr::bytes(1, &nested)])]);
        let parsed = AttrList::parse(&attrs).unwrap();
        let outer = parsed.nested(7).unwrap();
        let inner_bytes = outer.raw(1).unwrap();
        let inner = AttrList::parse(inner_bytes).unwrap();
        assert_eq!(inner.string(1).unwrap(), "events");
        assert_eq!(inner.u32(2).unwrap(), 42);
    }

    #[test]
    fn builds_generic_netlink_request() {
        let bytes = build_request(
            0x0102_0304,
            0,
            0x1234,
            uapi::XPON_CMD_PLOAM_KEY_ROTATE,
            uapi::AIROHA_NL_VERSION,
            NLM_F_REQUEST | NLM_F_ACK,
            &[Attr::u32(uapi::XPON_A_KEY_SLOT, 3)],
        );
        assert_eq!(&bytes[0..4], &(bytes.len() as u32).to_le_bytes());
        assert_eq!(u16::from_le_bytes([bytes[4], bytes[5]]), 0x1234);
        assert_eq!(u16::from_le_bytes([bytes[6], bytes[7]]), NLM_F_REQUEST | NLM_F_ACK);
        assert_eq!(u32::from_le_bytes([bytes[8], bytes[9], bytes[10], bytes[11]]), 0x0102_0304);
        assert_eq!(bytes[16], uapi::XPON_CMD_PLOAM_KEY_ROTATE);
        assert_eq!(bytes[17], uapi::AIROHA_NL_VERSION);
        assert_eq!(&bytes[20..24], &[8, 0, 26, 0]);
        assert_eq!(&bytes[24..28], &[3, 0, 0, 0]);
    }

    #[test]
    fn rejects_malformed_attributes() {
        assert!(AttrList::parse(&[5, 0, 1, 0, 0]).is_err());
        assert!(AttrList::parse(&[3, 0, 1, 0]).is_err());
    }
}
