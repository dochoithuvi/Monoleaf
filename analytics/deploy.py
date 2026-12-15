"""Manual production deployment. Never print secrets or write them into Git."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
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

def probe(origin):
    url = origin + "/summary?days=7"
    # Retry briefly after deployment; do not create fake analytics events.
    for _ in range(8):
        try:
            req = urllib.request.Request(url, headers={"Origin": SITE, "Authorization": "Bearer " + ADMIN})
            with urllib.request.urlopen(req, timeout=15) as res:
                data = json.load(res)
                if res.status == 200 and res.headers.get("Access-Control-Allow-Origin") == SITE and isinstance(data.get("rows"), list):
                    break
        except (urllib.error.URLError, ValueError):
            pass
        time.sleep(5)
    else:
        raise SystemExit("Private summary verification failed. Do not activate installer reporting.")
    try:
        urllib.request.urlopen(urllib.request.Request(url, headers={"Origin": SITE}), timeout=15).close()
    except urllib.error.HTTPError as exc:
        if exc.code != 401:
            raise SystemExit("Unauthenticated request did not return 401.") from None
    else:
        raise SystemExit("Private summary was accessible without credentials.")
    print("Verified private summary and unauthenticated rejection.")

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
        wrangler("deploy")
        wrangler("secret", "put", "ADMIN_TOKEN", secret=ADMIN)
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
