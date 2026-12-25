# Console rewrite

## Changed
- `apps/console/` replaced: tree, status bar, 14 pages, plain ES modules and CSS. Largest file 164 lines. Fonts, licences, logo kept.
- Configuration is drawn only from `schema`. Fleet overrides come from schema group `fleet.recovery`.
- Field names follow the implemented backend, not the first contract draft. Includes provider replacement: states standby, replacing, broken; "Thay cho" marker; history with old and new provider; read-only identity panel with creation time and what happens next.
- Words follow the schema: "nhóm provider", "provider", "dịch vụ AI".
- `tests/console/`: fixture data and server (test only, not in `apps/console`, so not embedded), `browser_check.py`, `screenshots.py`.

## Checked
- Fixture, Chrome headless: 25 behaviour checks pass, no browser errors. Covers invalid values, rules between values, drafts, server refusals, search, presets, JSON import, fleet create and edit, scroll, focus, trace, paused events, server loss and recovery.
- Screenshots: every page, both themes, 1366x768 and 1920x1080, plus degraded, blocked and empty states: `tmp/ui/new/` (110 files). Layout probe found no sideways scroll or cut status bar, also at 1024x768 with 50 providers. Looked at a sample by eye, not all 110.
- Real gateway built from the 14:27-14:37 sources in `out/work-console`, own ports and state, stand-in for 9Router: 40 requests, trace, settings write, preset save, proxies, source, fleet save, errors on the exact field, clearing an override. All worked.

## Not checked
- Replacement UI added after the real gateway run: fixture only.
- Real 9Router: combos, connections, model list, a provider reaching ready, real replacement, tunnel routes, inferred trace steps. These were seen with fixture data only.
- Process controls (start, stop, update, rollback, login, restart AnyDrip) against the real manager.
- Server loss against the real gateway, and browsers other than Chrome.
- Backend sources newer than that build.

## Notes
- One isolated gateway process of mine was gone about 10 minutes after start. No crash entry in the Windows log, cause unknown. The next one ran until I stopped it.
- Files added to `apps/console` need a gateway rebuild, even with `--ui`: the served file list is fixed at build time.

## Open, for the owners
1. control-plane: `monitor.input.baseUrl`; until then the overview has no client address.
2. control-plane: member `reasonCode` and `nextAttemptAt` (requested). Until then a 429 wait and a pause after repeated errors share one state label and differ only in the reason text, and the end of the wait is not shown per provider.
3. control-plane: no usable count per proxy type, no next fetch time of a source, no 9Router page address. Those items are left out of the console.
4. data-plane: request rows have no path, start time or size. Start time is derived; path and size are left out.
