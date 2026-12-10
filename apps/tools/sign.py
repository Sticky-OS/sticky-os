#!/usr/bin/env python3
"""Sign a built package: an ECDSA P-256 signature over manifest.json, written
as manifest.sig (DER). The manifest names the SHA-256 of every file, so this
one signature covers the whole package.

In the real flow this runs only in the apps repo's release job, after a
maintainer approved the PR and the "store-signing" environment's reviewer
approved the run; the key is that environment's secret and never leaves it.
The key never lives in this repo: in CI it comes from the store-signing
environment; locally, STICKY_STORE_KEY names a PEM file outside the repo.

Usage: tools/sign.py dist/<id> [key.pem]      tools/sign.py --new-key
"""
import os, sys
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
keyfile = os.environ.get("STICKY_STORE_KEY") or sys.exit("STICKY_STORE_KEY: the store key's PEM file (outside the repo)")

if sys.argv[1:] == ["--new-key"]:
    os.makedirs(os.path.dirname(keyfile), exist_ok=True)
    key = ec.generate_private_key(ec.SECP256R1())
    open(keyfile, "wb").write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
    os.chmod(keyfile, 0o600)
    pub = key.public_key().public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo).decode()
    open(keyfile + ".pub", "w").write(pub)
    print(pub)
    sys.exit(0)

pkg = sys.argv[1]
key = serialization.load_pem_private_key(open(sys.argv[2] if len(sys.argv) > 2 else keyfile, "rb").read(), None)
manifest = open(os.path.join(pkg, "manifest.json"), "rb").read()
sig = key.sign(manifest, ec.ECDSA(hashes.SHA256()))
open(os.path.join(pkg, "manifest.sig"), "wb").write(sig)
print(f"signed {pkg}: {len(sig)}-byte signature over {len(manifest)}-byte manifest")
