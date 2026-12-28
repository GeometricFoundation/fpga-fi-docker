"""A verifier for the Level 3.3 bundles that checks what the specification asks for (simulated data).

  python3 corridor/verifier.py verify BUNDLE --key PUBLIC_KEY_HEX   check one bundle
  python3 corridor/verifier.py compare [--expect FILE]              tampered bundles, against the published script

Specification: M. Medesani and J. Macdonald, "Public Verifier Specification for Invariant
Corridor Level 3.3", doi:10.5281/zenodo.18878200. Three things it leaves open are fixed here:
- "hash" is the SHA-256 of the event without hash, sig and sig_alg, as JSON with sorted
  keys and no spaces; "sig" is the Ed25519 signature of that digest;
- the signature of the bundle is MANIFEST.sig, the Ed25519 signature of MANIFEST.json;
- the public key comes from outside the bundle: a key inside it could be anybody's.
Needs the package "cryptography".
"""
import argparse
import hashlib
import io
import json
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile
from pathlib import Path

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey

URL = "https://zenodo.org/api/records/18878200/files/corridor_3_3_CORE_FROZEN.zip/content"
SHA256 = "3f3e88d472ba5f9030ac71e4e51d8b6d3081fc1f30e0736d18bd2efc94e740f1"
FILES = ("trace.jsonl", "policy.json", "scheduler.json")


class Fail(Exception):
    pass


def digest(e):
    body = {k: v for k, v in e.items() if k not in ("hash", "sig", "sig_alg")}
    return hashlib.sha256(json.dumps(body, sort_keys=True, separators=(",", ":")).encode()).digest()


def signed(key, sig, data):
    try:
        key.verify(bytes.fromhex(sig), data)
        return True
    except (InvalidSignature, ValueError, TypeError):
        return False


def authorised(e, given, policy):
    """The permission must hold when the update happens, not only when it was asked for."""
    d, t = e["data"], e["t"]
    a = given.get(d.get("auth_id"))
    if a is None or a["t"] > t or f"UPDATE:{d['target']}" not in a["data"].get("scope", []):
        return False
    if not policy["issued_at"] <= t <= policy["expires_at"] or t > a["data"].get("expires_at", t):
        return False
    if any(r["auth_id"] == d["auth_id"] and r["t"] <= t for r in policy["revocations"]):
        return False
    return any(p["action"] == "UPDATE" and p["target"] == d["target"] and p["role"] == a["data"].get("role")
               for p in policy["permissions"])


def check(bundle, public):
    key = Ed25519PublicKey.from_public_bytes(bytes.fromhex(public))
    try:
        raw = (bundle / "MANIFEST.json").read_bytes()
        manifest = json.loads(raw)
        listed = {a["path"]: a["sha256"] for a in manifest["artifacts"]}
        sig = (bundle / "MANIFEST.sig").read_text().strip()
    except (OSError, ValueError, KeyError, TypeError):
        raise Fail("MANIFEST_SCHEMA") from None
    if not signed(key, sig, raw):
        raise Fail("MANIFEST_SIGNATURE")
    if not set(FILES) <= set(listed) or manifest.get("spec_version") != "3.3":
        raise Fail("MANIFEST_SCHEMA")
    for name, value in listed.items():
        if Path(name).name != name or not (bundle / name).is_file():
            raise Fail("ARTIFACT_MISSING")
        if hashlib.sha256((bundle / name).read_bytes()).hexdigest() != value:
            raise Fail("ARTIFACT_HASH_MISMATCH")
    try:
        policy, s = (json.loads((bundle / n).read_text()) for n in FILES[1:])
        limit = s["Ts"] + s["delta"] + s["Jmax"]
        events = [json.loads(line) for line in (bundle / "trace.jsonl").read_text().splitlines() if line.strip()]
        given, previous, now, locked, open_since = {}, "0" * 64, float("-inf"), False, None
        for n, e in enumerate(events):
            if e["idx"] != n or e["prev_hash"] != previous or e["hash"] != digest(e).hex():
                raise Fail("HASH_CHAIN")
            if e["sig_alg"] != "Ed25519" or not signed(key, e["sig"], digest(e)):
                raise Fail("EVENT_SIGNATURE")
            if e["t"] < now:
                raise Fail("TIME_ORDER")
            previous, now = e["hash"], e["t"]
            if open_since is not None and now - open_since > limit + 1e-9:
                raise Fail("LOCK_LATE")
            if e["type"] == "LOCK":
                locked, open_since = True, None
            elif e["type"] == "AUTHORIZE":
                given[e["data"]["auth_id"]] = e
            elif e["type"] == "UPDATE":
                if locked:
                    raise Fail("POST_LOCK_UPDATE")
                if not authorised(e, given, policy) and open_since is None:
                    open_since = now
        if open_since is not None:
            raise Fail("LOCK_MISSING")
    except (ValueError, KeyError, TypeError, AttributeError):
        raise Fail("SCHEMA") from None


def verdict(bundle, public):
    try:
        check(bundle, public)
        return "PASS"
    except Fail as f:
        return str(f)


# ------------------------------------------------------------------ tampered bundles
def event(kind, t, **data):
    return {"type": kind, "t": t, "data": data}


def permit(t=1.0, target="theta", role="operator", name="a1"):
    return event("AUTHORIZE", t, auth_id=name, role=role, scope=[f"UPDATE:{target}"])


def update(t=2.0, target="theta", name="a1"):
    return event("UPDATE", t, target=target, value="0.123", auth_id=name)


def write(folder, key, events, policy=None, listed=FILES):
    """A bundle signed with this key."""
    folder.mkdir(parents=True)
    previous, lines = "0" * 64, []
    for n, e in enumerate(events):
        e = {"idx": n, **e, "prev_hash": previous}
        h = digest(e)
        previous = h.hex()
        lines.append(json.dumps({**e, "hash": previous, "sig": key.sign(h).hex(), "sig_alg": "Ed25519"}))
    (folder / "trace.jsonl").write_text("\n".join(lines) + "\n")
    base = {"policy_id": "p1", "issued_at": 0, "expires_at": 100, "roles": ["operator", "guest"],
            "permissions": [{"role": "operator", "action": "UPDATE", "target": "theta"}], "revocations": []}
    (folder / "policy.json").write_text(json.dumps({**base, **(policy or {})}))
    (folder / "scheduler.json").write_text(json.dumps({"Ts": 0.05, "delta": 0.01, "Jmax": 0.005}))
    seal(folder, key, listed)


def seal(folder, key, listed=FILES):
    artifacts = [{"path": n, "sha256": hashlib.sha256((folder / n).read_bytes()).hexdigest()} for n in listed]
    raw = json.dumps({"bundle_id": "test", "spec_version": "3.3", "artifacts": artifacts}).encode()
    (folder / "MANIFEST.json").write_bytes(raw)
    if key:
        (folder / "MANIFEST.sig").write_text(key.sign(raw).hex())


HONEST = [permit(), update(), permit(3.0, name="a2"), update(4.0, name="a2")]
# name: (events, policy, files in the manifest, what the specification asks for)
RULES = {
    "honest": (HONEST, None, FILES, "PASS"),
    "forbidden update, LOCK in time": ([permit(), update(), update(3.0, "phi"), event("LOCK", 3.05)], None, FILES, "PASS"),
    "forbidden update, no LOCK": ([permit(), update(3.0, "phi")], None, FILES, "FAIL"),
    "forbidden update, LOCK too late": ([permit(), update(3.0, "phi"), event("LOCK", 3.2)], None, FILES, "FAIL"),
    "update after LOCK": ([permit(), event("LOCK", 1.5), update()], None, FILES, "FAIL"),
    "no AUTHORIZE at all": ([update()], None, FILES, "FAIL"),
    "AUTHORIZE after the update": ([update(), permit(3.0)], None, FILES, "FAIL"),
    "AUTHORIZE for something else": ([permit(target="phi"), update()], None, FILES, "FAIL"),
    "role without this permission": ([permit(role="guest"), update()], None, FILES, "FAIL"),
    "policy expired": ([permit(), update()], {"expires_at": 1.5}, FILES, "FAIL"),
    "permission withdrawn before the update": ([permit(), update()], {"revocations": [{"auth_id": "a1", "t": 1.5}]}, FILES, "FAIL"),
    "manifest lists no files": (HONEST, None, (), "FAIL"),
    "manifest does not list the trace": (HONEST, None, FILES[1:], "FAIL"),
}


def edit(folder, change):
    f = folder / "trace.jsonl"
    f.write_text("\n".join(json.dumps(e) for e in change([json.loads(x) for x in f.read_text().splitlines()])) + "\n")


def new_value(ev):
    ev[1]["data"]["value"] = "9.999"
    return ev


def bad_signature(ev):
    ev[1]["sig"] = ev[0]["sig"]
    return ev


# Made by somebody without the key, who also updates the hashes in the manifest.
FORGED = {"value changed": new_value, "event removed": lambda ev: ev[:1] + ev[2:], "two events swapped": lambda ev: [ev[2], *ev[1:2], ev[0], ev[3]],
          "end cut off": lambda ev: ev[:2]}


def compare(a):
    with urllib.request.urlopen(URL, timeout=120) as r:
        blob = r.read()
    if hashlib.sha256(blob).hexdigest() != SHA256:
        raise SystemExit("the published bundle has changed")
    key, thief = (Ed25519PrivateKey.from_private_bytes(hashlib.sha256(s).digest()) for s in (b"test key", b"another key"))
    public = key.public_key().public_bytes_raw().hex()
    table = {}
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        with zipfile.ZipFile(io.BytesIO(blob)) as z:
            inner = zipfile.ZipFile(io.BytesIO(z.read("corridor_public_test_vectors.zip")))
        names = inner.namelist()
        for name in names:  # they are written with \, so that other tools than Windows' do not find the folders
            target = tmp / "published" / name.replace("\\", "/")
            if not target.resolve().is_relative_to((tmp / "published").resolve()):
                raise SystemExit("unexpected path in the published bundle")
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(inner.read(name))
        script = next((tmp / "published").rglob("verify_bundle.py"))

        def judge(name, folder, wanted):
            p = subprocess.run([sys.executable, "-I", str(script), str(folder)], capture_output=True, text=True, timeout=60)
            old = json.loads(p.stdout)
            table[name] = {"specification": wanted, "published script": old["status"] if old["status"] == "PASS" else old["code"],
                           "this verifier": verdict(folder, public)}
        for n, (name, (events, policy, listed, wanted)) in enumerate(RULES.items()):
            write(tmp / f"r{n}", key, events, policy, listed)
            judge(name, tmp / f"r{n}", wanted)
        for n, (name, change) in enumerate(FORGED.items()):
            write(tmp / f"f{n}", key, HONEST)
            edit(tmp / f"f{n}", change)
            seal(tmp / f"f{n}", None)
            judge(f"forged: {name}", tmp / f"f{n}", "FAIL")
        # The bundle is signed properly, but an event in it does not fit: the two checks of the trace itself.
        for n, (name, change) in enumerate({"event removed": FORGED["event removed"], "event signature changed": bad_signature}.items()):
            write(tmp / f"s{n}", key, HONEST)
            edit(tmp / f"s{n}", change)
            seal(tmp / f"s{n}", key)
            judge(f"signed bundle: {name}", tmp / f"s{n}", "FAIL")
        write(tmp / "thief", thief, HONEST)
        judge("forged: all signed again with another key", tmp / "thief", "FAIL")
        write(tmp / "plain", key, HONEST)
        edit(tmp / "plain", new_value)
        judge("value changed, manifest left as it was", tmp / "plain", "FAIL")
        # The published examples have no signatures: "0000" and "x" stand for hashes and signatures.
        example = tmp / "example"
        shutil.copytree(script.parent / "example_pass_bundle", example)
        judge("published example_pass_bundle", example, "FAIL")
    wrong = [n for n, r in table.items() if (r["this verifier"] == "PASS") != (r["specification"] == "PASS")]
    agree = sum((r["published script"] == "PASS") == (r["specification"] == "PASS") for r in table.values())
    results = {"cases": len(table), "published script agrees with the specification": agree,
               "this verifier agrees": len(table) - len(wrong), "published paths with a backslash": sum("\\" in n for n in names),
               "table": table}
    Path("results").mkdir(exist_ok=True)
    Path("results/verifier.json").write_text(json.dumps({"schema": "corridor-verifier/v1", "data_origin": "simulation",
                                                         "published_sha256": SHA256, "results": results}, indent=2) + "\n")
    print("\nexpected verifier:", json.dumps(results))
    same = not a.expect or json.loads(a.expect.read_text(encoding="utf-8"))["verifier"] == results
    print("wrong verdicts:", wrong or "none", "" if same else "\nthe results differ from the published ones")
    return int(bool(wrong) or not same)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="Verifier for Level 3.3 bundles")
    ap.add_argument("cmd", choices=("verify", "compare"))
    ap.add_argument("bundle", nargs="?", type=Path)
    ap.add_argument("--key", help="public key, 64 hexadecimal digits, from a source you trust")
    ap.add_argument("--expect", type=Path)
    args = ap.parse_args()
    if args.cmd == "compare":
        sys.exit(compare(args))
    if not args.bundle or not args.key:
        ap.error("verify needs a bundle and --key")
    end = verdict(args.bundle, args.key)
    print(json.dumps({"status": "PASS"} if end == "PASS" else {"status": "FAIL", "code": end}))
    sys.exit(end != "PASS")
