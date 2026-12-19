// SPDX-License-Identifier: GPL-2.0-only
//! Shared error type for the daemon and one-shot commands.

use std::fmt;
use std::io;

#[derive(Debug)]
pub enum Error {
    Io(io::Error),
    Netlink(i32),
    NetlinkMessage(i32, String),
    Protocol(String),
    NotFound(String),
    InvalidInput(String),
    Timeout(String),
    HardwareUnavailable(String),
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Io(e) => write!(f, "I/O error: {e}"),
            Self::Netlink(code) => write!(f, "netlink error {code}: {}", io::Error::from_raw_os_error(-*code)),
            Self::NetlinkMessage(code, text) => write!(f, "netlink error {code}: {text}"),
            Self::Protocol(text) => write!(f, "protocol error: {text}"),
            Self::NotFound(text) => write!(f, "not found: {text}"),
            Self::InvalidInput(text) => write!(f, "invalid input: {text}"),
            Self::Timeout(text) => write!(f, "timeout: {text}"),
            Self::HardwareUnavailable(text) => write!(f, "hardware path unavailable: {text}"),
        }
    }
}

impl std::error::Error for Error {}

impl From<io::Error> for Error {
    fn from(value: io::Error) -> Self {
        Self::Io(value)
    }
}

impl From<String> for Error {
    fn from(value: String) -> Self {
        Self::Protocol(value)
    }
}

impl From<&str> for Error {
    fn from(value: &str) -> Self {
        Self::Protocol(value.to_owned())
    }
}
