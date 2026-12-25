# monoleaf. Analytics

The dashboard is hosted at https://dochoithuvi.github.io/Monoleaf/analytics/. Its public section reads GitHub's release asset download counters. Actual installation events are private and disabled until a Worker is configured.

## Activate using GitHub Actions (recommended)

1. In Cloudflare Workers & Pages, enable your account's workers.dev subdomain if prompted. Obtain the account ID. Create an API token scoped to that account with Workers Scripts Edit (Write) and D1 Edit (Write). No Global API Key or DNS permission is needed.
2. In the Monoleaf repository Settings → Secrets and variables → Actions, add repository secrets `CLOUDFLARE_ACCOUNT_ID`, `CLOUDFLARE_API_TOKEN`, and `MONOLEAF_ANALYTICS_ADMIN_TOKEN`. The last value is a strong random URL-safe token, 32–128 characters (for example 64 hex characters); keep it in your password manager. Never paste secrets into chat or commit them.
3. Open Actions → Deploy monoleaf Analytics → Run workflow on main. It creates/reuses the named D1 database, applies the idempotent schema, deploys the Worker and admin secret together, and checks the private API, unauthorized rejection and browser CORS preflight. It does not insert synthetic events.
4. Copy only the public Worker origin from the successful run summary. Set it in `docs/analytics/config.mjs` on main and let Pages deploy. Installers start sending anonymous counts only then. Enter the admin token at the Analytics dashboard to view reports.
5. The workflow can be run manually and also runs on main when backend, schema or deployment configuration changes. It does not modify GitHub Pages itself. Re-run it for Worker changes or admin token rotation; the D1 table is preserved. Do not run against an unrelated account or an existing Worker of the same name. Revoke the deploy token after setup if no further deployment is needed.

## Activate manually (alternative)
1. Sign in to Cloudflare and create a D1 database named `monoleaf-analytics`. Copy its database ID.
2. Clone this repo, enter `analytics/`, copy `wrangler.toml.example` to `wrangler.toml`, and replace the database ID. Keep the template origin restriction unless the public installer domain changes.
3. Run `npx wrangler login`, then `npx wrangler d1 execute monoleaf-analytics --remote --file=schema.sql`, then `npx wrangler deploy`.
4. Generate a strong random admin token (at least 32 characters; for example `openssl rand -hex 32`). Run `npx wrangler secret put ADMIN_TOKEN` and paste it at the prompt. Save it privately. Do not commit it, share it in chat, or put it in the Worker URL.
5. Set only the deployed HTTPS Worker origin (without trailing slash) in `docs/analytics/config.mjs`, commit to main, and let Pages deploy. Open the dashboard and enter the token. Both installers then send anonymous counts automatically. Test the complete path with one install. Before activation the installer sends nothing.

D1 schema, Worker and dashboard require no firmware changes. To disable collection, clear the public origin and deploy; delete or disable the Worker for immediate server-side stop. Rotate the token with wrangler secret put. For Cloudflare setup see https://developers.cloudflare.com/d1/get-started/.

## Measurement contract
- page_view: once per page load, sent automatically. There is no checkbox since 2026-12-25; earlier data is opt-in only, so do not compare counts across that date.
- download: successful automatic download accepted by the installer (manual downloads not measured).
- attempt: after chip and partition preflight, immediately before the write procedure.
- verified: only after the write and MD5 verification succeed, even if automatic reset fails.
- failed: an exception after the attempt but before verification. Closing a tab or losing connectivity may leave an attempt without an outcome.
- Version is a public release tag or "unlisted"; platform is the installer page, not device fingerprint; mode is keep/full/clean.
- Success percentage uses verified / (verified + failed) reported outcomes, not unique users. No retroactive data, no on-device OTA events.
- Events are optional, best effort and never awaited by the flash logic. No device serial, IP, user agent, file names, book contents or Wi-Fi credentials in the database; Cloudflare necessarily processes network metadata. Disable request logs, traces and other analytics exports if not needed. Daily cleanup retains 90 calendar days in D1; provider backups may persist separately.
- Admin summary requires a secret bearer token; the static dashboard shell and GitHub numbers are public. No token in URL/storage. CORS restricts the browser origin but is not authentication for public event ingestion. The endpoint is deliberately public, can be spoofed, and accepts at most 5000 events per UTC day. Configure Cloudflare rate limiting if abuse occurs; this is indicative telemetry, not a billing/security metric.
- Do not enable collection before checking the privacy wording and Worker configuration. Telemetry should never prevent installation.

## Analytics 2.0
V2 is additive: the original events table and /event and /summary APIs remain supported. New clients use /event-v2, falling back to /event only on a 404 from an older Worker. The new table tracks successful automatic downloads from cache or release and a random operation ID per installation, never per device or user. Retry IDs are stable; no persistent client queue. Attempts are attributed to the Vietnam calendar day on which they were received and matched outcomes are grouped with the attempt. Event charts count received events by day. Legacy UTC counts remain separate; old rows cannot be reconstructed or reliably deduplicated. Both tables retain 90 calendar days. The Today filter applies to V2; legacy uses UTC. On-device OTA, manual downloads, confirmed boot and unique devices are not measured. GitHub asset counters are reference only and include automated downloads. No synthetic production events are inserted.
