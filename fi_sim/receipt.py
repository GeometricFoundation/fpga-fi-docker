"""Execution receipts: in-toto Statement v1, optionally signed (DSSE, Ed25519).

A receipt shows which sources and configuration produced a result, and that
nobody changed it afterwards. It does not show that the model is correct.
"""
import base64
import json

from .campaign import Campaign, canonical, sha256

STATEMENT = "https://in-toto.io/Statement/v1"
PREDICATE = "https://in-toto.io/attestation/test-result/v0.1"
PAYLOAD_TYPE = "application/vnd.in-toto+json"


def statement(result):
    c = result["config"]
    name = f"{c['protection']}-{c['fault_model']}"
    return {
        "_type": STATEMENT,
        "subject": [{"name": n, "digest": {"sha256": d}}
                    for n, d in sorted(result["sources_sha256"].items())],
        "predicateType": PREDICATE,
        "predicate": {
            "result": result["verdict"],
            "configuration": [
                {"name": "campaign-config", "digest": {"sha256": sha256(canonical(c))}},
                {"name": "campaign-result", "digest": {"sha256": sha256(canonical(result))},
                 "annotations": {"data_origin": "simulation"}},
            ],
            ("passedTests" if result["verdict"] == "PASSED" else "failedTests"): [name],
        },
    }


def pae(body):
    t = PAYLOAD_TYPE.encode()
    return b"DSSEv1 %d %s %d %s" % (len(t), t, len(body), body)


def _keys():
    try:
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import ed25519
    except ImportError as e:
        raise SystemExit("Signing needs the 'cryptography' package: pip install -r requirements.txt") from e
    return serialization, ed25519


def generate_key():
    """Return (private PEM, public PEM). Keep the private key out of the repository."""
    ser, ed = _keys()
    k = ed.Ed25519PrivateKey.generate()
    return (k.private_bytes(ser.Encoding.PEM, ser.PrivateFormat.PKCS8, ser.NoEncryption()),
            k.public_key().public_bytes(ser.Encoding.PEM, ser.PublicFormat.SubjectPublicKeyInfo))


def _keyid(ser, public):
    return sha256(public.public_bytes(ser.Encoding.DER, ser.PublicFormat.SubjectPublicKeyInfo))


def sign(stmt, private_pem):
    ser, _ = _keys()
    key = ser.load_pem_private_key(private_pem, None)
    body = canonical(stmt)
    return {"payloadType": PAYLOAD_TYPE, "payload": base64.b64encode(body).decode(),
            "signatures": [{"keyid": _keyid(ser, key.public_key()),
                            "sig": base64.b64encode(key.sign(pae(body))).decode()}]}


def open_envelope(env, public_pem):
    """Check the signature and return the statement; ValueError if invalid."""
    from cryptography.exceptions import InvalidSignature
    ser, _ = _keys()
    key = ser.load_pem_public_key(public_pem)
    if env.get("payloadType") != PAYLOAD_TYPE:
        raise ValueError("unexpected payload type")
    body = base64.b64decode(env["payload"])
    for s in env.get("signatures", []):
        try:
            key.verify(base64.b64decode(s["sig"]), pae(body))
            return json.loads(body)
        except InvalidSignature:
            continue
    raise ValueError("no valid signature for this key")


def check(result, stmt=None):
    """Repeat the campaign and list every difference (empty list: verified)."""
    problems = []
    again = Campaign(**result["config"]).run()
    for k in sorted(set(again) | set(result)):
        if canonical(again.get(k)) != canonical(result.get(k)):
            problems.append(f"re-execution differs in '{k}'")
    if stmt is not None and canonical(stmt) != canonical(statement(result)):
        problems.append("receipt does not match the result")
    return problems
