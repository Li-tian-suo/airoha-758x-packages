// SPDX-License-Identifier: GPL-2.0-only
//! Clean-room userspace control plane for Airoha AN7581/AN7583/AN7552 xPON.
//!
//! The crate deliberately uses only the Rust standard library and direct
//! libc FFI so it can be built for an OpenWrt `aarch64-unknown-linux-musl`
//! target without a crate registry or a vendored dependency tree.

pub mod daemon;
pub mod error;
pub mod identity;
pub mod me;
pub mod netlink;
pub mod omci;
pub mod ploam;
pub mod security;
pub mod transport;
pub mod uapi;
pub mod vendor;

pub const VERSION: &str = env!("CARGO_PKG_VERSION");
