# monoleaf. Analytics

The dashboard is hosted at https://dochoithuvi.github.io/Monoleaf/analytics/. Its public section reads GitHub's release asset download counters. Actual installation events are private and disabled until a Worker is configured.

## Activate (one-time setup)
1. Sign in to Cloudflare and create a D1 database named `monoleaf-analytics`. Copy its database ID.
2. Clone this repo, enter `analytics/`, copy `wrangler.toml.example` to `wrangler.toml`, and replace the database ID. Keep the template origin restriction unless the public installer domain changes.
3. Run `npx wrangler login`, then `npx wrangler d1 execute monoleaf-analytics --remote --file=schema.sql`, then `npx wrangler deploy`.
4. Generate a strong random admin token (at least 32 characters; for example `openssl rand -hex 32`). Run `npx wrangler secret put ADMIN_TOKEN` and paste it at the prompt. Save it privately. Do not commit it, share it in chat, or put it in the Worker URL.
5. Set only the deployed HTTPS Worker origin (without trailing slash) in `docs/analytics/config.mjs`, commit to main, and let Pages deploy. Open the dashboard and enter the token. The optional statistics checkbox appears on both installers once configured. Test the complete path with an opted-in install. Before activation the installer sends nothing.

D1 schema, Worker and dashboard require no firmware changes. To disable collection, clear the public origin and deploy; delete or disable the Worker for immediate server-side stop. Rotate the token with wrangler secret put. For Cloudflare setup see https://developers.cloudflare.com/d1/get-started/.

## Measurement contract
- page_view: once per page after explicit opt-in; checkbox resets on reload.
- download: successful automatic download accepted by the installer (manual downloads not measured).
- attempt: after chip and partition preflight, immediately before the write procedure.
- verified: only after the write and MD5 verification succeed, even if automatic reset fails.
- failed: an exception after the attempt but before verification. Closing a tab or losing connectivity may leave an attempt without an outcome.
- Version is a public release tag or "unlisted"; platform is the installer page, not device fingerprint; mode is keep/full/clean.
- Success percentage uses verified / (verified + failed) reported outcomes, not unique users. No retroactive data, no on-device OTA events.
- Events are optional, best effort and never awaited by the flash logic. No device serial, IP, user agent, file names, book contents or Wi-Fi credentials in the database; Cloudflare necessarily processes network metadata. Disable request logs, traces and other analytics exports if not needed. Daily cleanup retains 90 calendar days in D1; provider backups may persist separately.
- Admin summary requires a secret bearer token; the static dashboard shell and GitHub numbers are public. No token in URL/storage. CORS restricts the browser origin but is not authentication for public event ingestion. The endpoint is deliberately public, can be spoofed, and accepts at most 5000 events per UTC day. Configure Cloudflare rate limiting if abuse occurs; this is indicative telemetry, not a billing/security metric.
- Do not enable collection before checking the privacy wording and Worker configuration. Optional telemetry should never prevent installation.
