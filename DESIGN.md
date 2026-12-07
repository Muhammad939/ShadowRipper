# ShadowRipper UI design

Direction: a calm, technical utility. It is used on a couch, on a phone or the
PS5 browser, often by d-pad, so it favours big targets, clear state and no
decoration. The direction is **not** based on UXKIN reference sites (the
connector was unavailable); it comes from the tool's job and the constraints below.

Constraints: works at 360px wide and on the PS5 browser (plain CSS variables,
no `:has`, `inset`, `aspect-ratio`, no web fonts, ES5 JS); every control reachable
by keyboard/d-pad with a visible focus ring; follows the system light/dark setting.

## Color (roles, light / dark)

| Token | Light | Dark | Role |
|---|---|---|---|
| `--bg` | #f4f6fa | #0e1116 | page |
| `--surface` | #ffffff | #161b22 | cards, panels |
| `--surface-2` | #eef1f6 | #1d242d | inset areas, bar track |
| `--line` | #d9dfe8 | #2a323d | borders |
| `--text` | #141a24 | #e8ecf2 | body text (15.9:1 / 14.6:1) |
| `--muted` | #566174 | #9aa6b8 | secondary text (5.9:1 / 6.9:1) |
| `--accent` | #2352d8 | #7aa2ff | primary action, copy progress |
| `--accent-ink` | #ffffff | #0b1020 | text on accent |
| `--ok` | #12805c | #3ecf9b | verified, verify progress |
| `--warn` | #94610a | #f0b24a | skipped, cancelled, not ready |
| `--bad` | #c0302f | #ff7b78 | failed, cancel |

One accent only. Copy = accent, verify = green, so the bar colour tells the phase.

## Typography
System stack (`system-ui`), mono stack for title IDs and paths. Scale: 12 / 13 / 15 / 17 / 22 / 34px.
Weights 400, 600, 700. Body 15px (17px for the selection summary), line height 1.45.
Big percentage uses tabular numbers so it does not jitter.

## Spacing, shape, depth
4px base scale: 4 8 12 16 24 32. Content width 960px. Radius 8 (controls) / 14 (panels).
One shadow for the sticky action bar only; everything else is bordered, not shadowed.
Touch targets at least 44px high.

## Components
- **Title row**: whole row is the checkbox label. Kind icon, name, mono ID + version, size, state badge. Disabled rows are dimmed with the reason underneath.
- **Buttons**: primary (accent fill), quiet (bordered), danger (red outline). Hover, focus-visible ring (2px accent + offset), disabled at 45%.
- **Phase stepper**: Scan, Copy, Verify, Done. Current step filled, finished steps ticked.
- **Result row**: status badge (verified / copied / failed / skipped / cancelled), ShadowMountPlus path, counts.
- **Action bar**: sticky bottom, selection count and size vs free space, Start and Cancel.

## Icons
One inline-SVG set, 20px, 1.75 stroke, `currentColor`: disc (installed), folder, package (PKG), usb, check, alert. No emoji.
