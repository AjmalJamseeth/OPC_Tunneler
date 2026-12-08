# Owner reply — 8 December 2026, 08:21

Recorded by the chat assistant while a build session was running. The session should act on it after WP-1.4 is merged.

1. **Mbed TLS licence option: Apache-2.0 confirmed.** Update ADR-0005 (licence no longer open).
2. **Default port 4855: agreed.** Update ADR-0011 status from provisional to decided. No IANA application for now.
3. **Allow-list: every partner IP must be listed.** A listening link with an empty allow-list admits **no** source address (today it admits any, with a warning). Change the WP-1.2 code, its tests, the configuration validation and the log/overview message so the reason is clear ("allow-list empty: no partner can connect"). Do this as a small fix package after WP-1.4, with a full run, and record it as an addendum to ADR-0011 or WP-1.2.
4. **Legacy lab:** the owner will try to build a Windows Server 2012 virtual machine this weekend for the WP-0.2 / WP-0.5 lab run.
