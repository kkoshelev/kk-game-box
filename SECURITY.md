# Security Policy

## Reporting a Vulnerability

If you discover a security vulnerability in **KK Game Box**, please **do not** open a public GitHub issue with exploit details. Instead, use GitHub's private Security Advisory ("Report a vulnerability") on this repository so the issue can be resolved before public disclosure.

## Handheld Security Model

1. **Zero secrets in public images:** Clean firmware images contain no tokens, Wi-Fi PSKs, SSH keys, or Moonlight certificates.
2. **On-device private keys:** Moonlight TLS private keys (`key.pem`, `chmod 600`) are generated strictly on the handheld and never leave the device during zero-touch `:pairClient` enrollment.
3. **Scoped Bearer tokens & burn-after-read provisioning:** Device tokens are stored with `chmod 600` (`wake_token`), `provision.json` is deleted immediately after ingestion, and **Leave Server** revokes the token server-side and wipes local credentials & cached server branding.
4. **Archive safety:** Downloaded directory archives (such as ScummVM `.zip` packs) validate every ZIP Central Directory entry against path traversal (`..`), absolute paths, and symlinks before extraction.
5. **Friend/family cards:** Omit SSH `authorized_keys` and home Wi-Fi `.nmconnection` files when preparing handhelds for friends or family (`docs/secrets-and-provisioning.md`).
