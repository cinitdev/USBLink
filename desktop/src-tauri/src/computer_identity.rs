//! A per-Windows-user signing key. The pairing key authenticates the network;
//! this separate key authenticates the computer across USBLink restarts.
use std::{io::{Read, Write}, net::TcpStream, sync::OnceLock};
use base64::{engine::general_purpose::STANDARD, Engine};
use hmac::{Hmac, Mac};
use p256::{ecdsa::{signature::Signer, Signature, SigningKey}, pkcs8::EncodePublicKey};
use sha2::{Sha256, Digest};

pub(crate) const MAGIC: &[u8;8] = b"USBLINK7";
const REQUEST: &[u8] = b"USBLink computer request v1\0";
const RESPONSE: &[u8] = b"USBLink computer response v1\0";

fn identity() -> Result<&'static SigningKey, String> {
    static KEY: OnceLock<Result<SigningKey,String>> = OnceLock::new();
    KEY.get_or_init(|| {
        let path=crate::mesh::app_root()?.join("computer-identity.dat");
        if path.exists() {
            let bytes=crate::mesh::unprotect(&std::fs::read(&path).map_err(|e|e.to_string())?)?;
            return SigningKey::from_slice(&bytes).map_err(|_|"电脑身份文件损坏".into());
        }
        let key=SigningKey::random(&mut p256::elliptic_curve::rand_core::OsRng);
        let bytes=crate::mesh::protect(key.to_bytes().as_slice())?;
        crate::atomic_file::StagedFile::prepare(&path,&bytes)?.commit()?;
        Ok(key)
    }).as_ref().map_err(Clone::clone)
}
pub(crate) fn fingerprint() -> Result<String,String> {
    let public=identity()?.verifying_key().to_public_key_der().map_err(|e|e.to_string())?;
    Ok(Sha256::digest(public.as_bytes()).iter().map(|b|format!("{b:02x}")).collect())
}

pub(crate) fn respond(stream: &mut TcpStream, network_key: &[u8;32]) -> Result<(),String> {
    let mut nonce=[0;16];let mut ports=[0;4];let mut tag=[0;32];
    stream.read_exact(&mut nonce).and_then(|_|stream.read_exact(&mut ports)).and_then(|_|stream.read_exact(&mut tag)).map_err(|e|e.to_string())?;
    let mut mac=Hmac::<Sha256>::new_from_slice(network_key).unwrap();
    mac.update(REQUEST);mac.update(&nonce);mac.update(&ports);
    mac.verify_slice(&tag).map_err(|_|"电脑身份请求认证失败")?;
    let key=identity()?;
    let public=key.verifying_key().to_public_key_der().map_err(|e|e.to_string())?;
    let name=std::env::var("COMPUTERNAME").unwrap_or_else(|_|"Windows 电脑".into());
    // Addresses observed on this connection bind the proof to both endpoints,
    // preventing a different mesh member relaying another computer's proof.
    let payload=serde_json::to_vec(&serde_json::json!({
        "key":STANDARD.encode(public.as_bytes()),"name":name.chars().take(80).collect::<String>(),
        "desktop":stream.local_addr().map_err(|e|e.to_string())?.ip().to_string(),
        "phone":stream.peer_addr().map_err(|e|e.to_string())?.ip().to_string(),
        "phase":crate::presence::Phase::current() as u8
    })).map_err(|e|e.to_string())?;
    let signed=[RESPONSE,nonce.as_slice(),ports.as_slice(),payload.as_slice()].concat();
    let signature:Signature=key.sign(&signed);
    let signature=signature.to_der();
    stream.write_all(&(payload.len() as u32).to_be_bytes()).and_then(|_|stream.write_all(&payload))
        .and_then(|_|stream.write_all(&(signature.as_bytes().len() as u16).to_be_bytes()))
        .and_then(|_|stream.write_all(signature.as_bytes())).map_err(|e|e.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;
    use p256::ecdsa::signature::Verifier;
    #[test]
    fn independent_computer_proof_fixture() {
        let key=SigningKey::from_slice(&[7;32]).unwrap();
        let public=key.verifying_key().to_public_key_der().unwrap();
        let nonce=[9u8;16];let ports=[1u8,2,12,168];
        let payload=serde_json::to_vec(&serde_json::json!({"key":STANDARD.encode(public.as_bytes()),"name":"Test PC","desktop":"10.0.0.2","phone":"10.0.0.3","phase":1})).unwrap();
        let message=[RESPONSE,nonce.as_slice(),ports.as_slice(),payload.as_slice()].concat();
        let signature:Signature=key.sign(&message);
        key.verifying_key().verify(&message,&signature).unwrap();
        let fixture=serde_json::json!({"payload":STANDARD.encode(&payload),"signature":STANDARD.encode(signature.to_der().as_bytes())});
        if let Ok(path)=std::env::var("USBLINK_IDENTITY_FIXTURE") {std::fs::write(path,fixture.to_string()).unwrap();}
    }
}
