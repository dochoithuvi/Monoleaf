"""Manual production deployment. Never print secrets or write them into Git."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

ROOT = Path(__file__).resolve().parent
NAME = "monoleaf-analytics"
SITE = "https://dochoithuvi.github.io"
ACCOUNT = os.environ.get("CLOUDFLARE_ACCOUNT_ID", "").strip()
TOKEN = os.environ.get("CLOUDFLARE_API_TOKEN", "")
ADMIN = os.environ.get("ADMIN_TOKEN", "")

def check():
    if not re.fullmatch(r"[0-9a-fA-F]{32}", ACCOUNT):
        raise SystemExit("Set CLOUDFLARE_ACCOUNT_ID in repository Actions secrets.")
    if not TOKEN:
        raise SystemExit("Set CLOUDFLARE_API_TOKEN in repository Actions secrets.")
    if not re.fullmatch(r"[A-Za-z0-9_-]{32,128}", ADMIN):
        raise SystemExit("Set MONOLEAF_ANALYTICS_ADMIN_TOKEN to a strong random URL-safe token (32-128 chars).")
    print("Required deployment settings present.")

def api(path, data=None):
    url = "https://api.cloudflare.com/client/v4/accounts/" + ACCOUNT + path
    req = urllib.request.Request(url,
        data=None if data is None else json.dumps(data).encode(),
        headers={"Authorization": "Bearer " + TOKEN, "Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=40) as res:
            body = json.load(res)
    except urllib.error.HTTPError as exc:
        # Do not print raw API bodies, which can include account details.
        raise SystemExit(f"Cloudflare API {path.split('?')[0]} returned HTTP {exc.code}. Check account and token permissions.") from None
    if not body.get("success"):
        raise SystemExit("Cloudflare API request unsuccessful. Check token permissions.")
    return body["result"]

def wrangler(*args, secret=None):
    # Only the API credential is needed in Wrangler's environment.
    env = os.environ.copy()
    env.pop("ADMIN_TOKEN", None)
    env["CI"] = "true"
    env["WRANGLER_SEND_METRICS"] = "false"
    subprocess.run([str(ROOT / "node_modules/.bin/wrangler"), *args],
        cwd=ROOT, env=env, input=secret, text=True, check=True)

class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None

def probe(origin):
    url = origin + "/summary-v2?days=7"
    opener = urllib.request.build_opener(NoRedirect())
    # All probes use identical non-auth headers; Cloudflare may reject the
    # Python default user agent before a request reaches the Worker.
    headers = {"Origin": SITE, "User-Agent": "monoleaf-analytics-deploy/1.2",
               "Accept": "application/json", "Cache-Control": "no-cache"}
    # Never follow a redirect with admin credentials or log token values.
    for attempt in range(1, 13):
        try:
            req = urllib.request.Request(url, headers={**headers, "Authorization": "Bearer " + ADMIN})
            with opener.open(req, timeout=15) as res:
                data = json.load(res)
                cors_ok = res.headers.get("Access-Control-Allow-Origin") == SITE
                shape_ok = (isinstance(data, dict) and data.get("version") == 2
                            and isinstance(data.get("rows"), list)
                            and isinstance(data.get("cohorts"), list)
                            and isinstance(data.get("legacy", {}).get("rows"), list))
                print(f"Summary probe {attempt}: HTTP {res.status}, CORS={cors_ok}, JSON={shape_ok}", flush=True)
                if res.status == 200 and cors_ok and shape_ok:
                    break
        except urllib.error.HTTPError as exc:
            print(f"Summary probe {attempt}: HTTP {exc.code}", flush=True)
        except urllib.error.URLError as exc:
            print(f"Summary probe {attempt}: network error ({type(exc.reason).__name__})", flush=True)
        except (ValueError, TimeoutError) as exc:
            print(f"Summary probe {attempt}: {type(exc).__name__}", flush=True)
        time.sleep(5)
    else:
        raise SystemExit("Private summary verification failed. Do not activate installer reporting.")

    def expect_denied(label, request_headers):
        try:
            opener.open(urllib.request.Request(url, headers=request_headers), timeout=15).close()
        except urllib.error.HTTPError as exc:
            # Both 401 (Worker) and 403 (edge or Worker) deny access.
            # Do not accept redirects, success, 404 or transient server errors.
            if exc.code not in (401, 403):
                raise SystemExit(f"{label}: HTTP {exc.code}; expected 401 or 403.") from None
            print(f"{label}: access denied (HTTP {exc.code})", flush=True)
        else:
            raise SystemExit(f"{label}: unexpectedly accessible.")

    expect_denied("No token", headers)
    expect_denied("Incorrect token", {**headers, "Authorization": "Bearer invalid-probe-" + uuid.uuid4().hex})
    preflight = urllib.request.Request(url, method="OPTIONS", headers={
        **headers, "Access-Control-Request-Method": "GET",
        "Access-Control-Request-Headers": "authorization"})
    try:
        with opener.open(preflight, timeout=15) as res:
            if res.status != 204 or res.headers.get("Access-Control-Allow-Origin") != SITE or "authorization" not in res.headers.get("Access-Control-Allow-Headers", "").lower():
                raise SystemExit("Browser CORS preflight failed.")
            print("Browser CORS preflight: HTTP 204", flush=True)
    except urllib.error.HTTPError as exc:
        raise SystemExit(f"Browser CORS preflight returned HTTP {exc.code}.") from None
    print("Verified private summary, unauthenticated rejection, incorrect-token rejection and browser CORS preflight.", flush=True)

def deploy():
    check()
    subdomain = api("/workers/subdomain").get("subdomain", "")
    if not re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?", subdomain):
        raise SystemExit("Enable your workers.dev subdomain in Cloudflare Workers & Pages first.")
    origin = f"https://{NAME}.{subdomain}.workers.dev"
    result = api("/d1/database?" + urllib.parse.urlencode({"name": NAME, "per_page": 100}))
    matches = [row for row in result if row.get("name") == NAME]
    if len(matches) > 1:
        raise SystemExit("Multiple matching D1 databases; resolve in Cloudflare first.")
    db = matches[0] if matches else api("/d1/database", {"name": NAME})
    dbid = str(uuid.UUID(db["uuid"]))
    template = (ROOT / "wrangler.toml.example").read_text()
    config = ROOT / "wrangler.toml"
    config.write_text(template.replace("REPLACE_WITH_D1_DATABASE_ID", dbid))
    try:
        wrangler("d1", "execute", NAME, "--remote", "--file=schema.sql", "--yes")
        # Deploy code and secret in the same Worker version. Avoid stdin ambiguity
        # and a transient deployment without the expected ADMIN_TOKEN binding.
        with tempfile.TemporaryDirectory(prefix="monoleaf-secrets-") as tmp:
            secret_path = Path(tmp) / "secrets.json"
            fd = os.open(secret_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(fd, "w") as file:
                json.dump({"ADMIN_TOKEN": ADMIN}, file)
            wrangler("deploy", "--secrets-file", str(secret_path))
        probe(origin)
    finally:
        config.unlink(missing_ok=True)
    summary = ("## monoleaf Analytics backend deployed\n\n"
               f"Public Worker origin: **{origin}**\n\n"
               "Private summary verified. Installer collection remains unchanged until "
               "docs/analytics/config.mjs is configured and Pages is deployed. "
               "Share only the public origin, never the token.\n")
    print(summary)
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as out:
            out.write(summary)

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    check() if args.check else deploy()
