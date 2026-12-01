//! This app's public address, as a STUN server sees it (RFC 5389's Binding request): where the other
//! player's packets have to go to come through this computer's router.

use std::net::{Ipv4Addr, SocketAddrV4};

const BINDING_REQUEST: u16 = 0x0001;
const BINDING_SUCCESS: u16 = 0x0101;
const MAGIC_COOKIE: u32 = 0x2112_A442;
const MAPPED_ADDRESS: u16 = 0x0001;
const XOR_MAPPED_ADDRESS: u16 = 0x0020;
const IPV4: u8 = 1;

pub fn request(transaction: [u8; 12]) -> Vec<u8> {
    let mut r = Vec::with_capacity(20);
    r.extend_from_slice(&BINDING_REQUEST.to_be_bytes());
    r.extend_from_slice(&0u16.to_be_bytes()); // no attributes
    r.extend_from_slice(&MAGIC_COOKIE.to_be_bytes());
    r.extend_from_slice(&transaction);
    r
}

/// The address in `data`, if it's the answer to our request.
pub fn mapped_address(data: &[u8], transaction: [u8; 12]) -> Option<SocketAddrV4> {
    if data.len() < 20
        || u16::from_be_bytes([data[0], data[1]]) != BINDING_SUCCESS
        || data[4..8] != MAGIC_COOKIE.to_be_bytes()
        || data[8..20] != transaction
    {
        return None;
    }
    let length = usize::from(u16::from_be_bytes([data[2], data[3]]));
    let attributes = data.get(20..20 + length)?;
    let mut plain = None;
    let mut at = 0;
    while at + 4 <= attributes.len() {
        let kind = u16::from_be_bytes([attributes[at], attributes[at + 1]]);
        let len = usize::from(u16::from_be_bytes([attributes[at + 2], attributes[at + 3]]));
        let value = attributes.get(at + 4..at + 4 + len)?;
        if value.len() >= 8 && value[1] == IPV4 {
            let port = u16::from_be_bytes([value[2], value[3]]);
            let ip = u32::from_be_bytes(value[4..8].try_into().unwrap());
            match kind {
                // XORed so routers that rewrite addresses in packets leave it alone.
                XOR_MAPPED_ADDRESS => {
                    return Some(SocketAddrV4::new(Ipv4Addr::from(ip ^ MAGIC_COOKIE), port ^ (MAGIC_COOKIE >> 16) as u16));
                }
                MAPPED_ADDRESS => plain = Some(SocketAddrV4::new(Ipv4Addr::from(ip), port)),
                _ => {}
            }
        }
        at += 4 + len.div_ceil(4) * 4; // attributes are padded to 4 bytes
    }
    plain
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A Binding success with the given attributes.
    fn response(transaction: [u8; 12], attributes: &[(u16, Vec<u8>)]) -> Vec<u8> {
        let mut body = vec![];
        for (kind, value) in attributes {
            body.extend_from_slice(&kind.to_be_bytes());
            body.extend_from_slice(&(value.len() as u16).to_be_bytes());
            body.extend_from_slice(value);
            body.resize(body.len().div_ceil(4) * 4, 0);
        }
        let mut r = vec![];
        r.extend_from_slice(&BINDING_SUCCESS.to_be_bytes());
        r.extend_from_slice(&(body.len() as u16).to_be_bytes());
        r.extend_from_slice(&MAGIC_COOKIE.to_be_bytes());
        r.extend_from_slice(&transaction);
        r.extend_from_slice(&body);
        r
    }

    /// 203.0.113.5:61000, XORed as RFC 5389 says.
    fn xor_mapped() -> Vec<u8> {
        let port = 61000u16 ^ 0x2112;
        let ip = u32::from(Ipv4Addr::new(203, 0, 113, 5)) ^ MAGIC_COOKIE;
        [&[0, IPV4][..], &port.to_be_bytes(), &ip.to_be_bytes()].concat()
    }

    #[test]
    fn reads_the_xor_mapped_address() {
        let t = [7; 12];
        // An odd-length attribute first, to check the padding is skipped.
        let data = response(t, &[(0x8022, b"abc".to_vec()), (XOR_MAPPED_ADDRESS, xor_mapped())]);
        assert_eq!(mapped_address(&data, t), Some("203.0.113.5:61000".parse().unwrap()));
    }

    #[test]
    fn falls_back_to_the_plain_address() {
        let t = [7; 12];
        let plain = [&[0, IPV4][..], &4242u16.to_be_bytes(), &[198, 51, 100, 9]].concat();
        assert_eq!(mapped_address(&response(t, &[(MAPPED_ADDRESS, plain)]), t), Some("198.51.100.9:4242".parse().unwrap()));
    }

    #[test]
    fn ignores_other_packets() {
        let data = response([7; 12], &[(XOR_MAPPED_ADDRESS, xor_mapped())]);
        assert_eq!(mapped_address(&data, [8; 12]), None); // another request's answer
        assert_eq!(mapped_address(&data[..19], [7; 12]), None);
        assert_eq!(mapped_address(&request([7; 12]), [7; 12]), None);
        assert_eq!(mapped_address(b"S64N\x02\x05", [7; 12]), None);
    }
}
