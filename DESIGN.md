# ShadowRipper UI design

Direction: a dark, console-style control panel. Big cover tiles, a clear progress ring,
and a dock that always shows what will happen when you press Start. It is used on a
TV-side phone, a PC, and the PS5 browser, often with a D-pad, so it favours large
targets, visible focus and no decoration that carries no information.

Constraints: 375px phone width and the PS5 browser. Plain CSS custom properties, no web
fonts, no external scripts. JavaScript is ES5 style (`var`, `function`, no arrow
functions or template strings). Every control is reachable by Tab, arrow keys and Enter.

## Colour tokens

| Token | Dark (default) | Light | Role |
|---|---|---|---|
| `--bg` | #0b0d12 | #eef1f7 | page, with soft accent glows |
| `--card` | #161a23 | #ffffff | panels, dock |
| `--card2` | #1d2331 | #f1f4fa | tiles, drive cards, inputs |
| `--line` | #283042 | #d8dfeb | borders, dividers |
| `--text` | #eef2f8 | #121826 | body text |
| `--muted` | #9aa4b8 | #56617a | secondary text |
| `--accent` | #6d8dff | #2f5bea | selection, progress, primary action |
| `--accent2` | #a382ff | #6b4fe0 | gradient partner (progress, switch on) |
| `--ok` | #34d399 | #0f8a5f | verified, finished, disc present |
| `--warn` | #f5b547 | #94600a | skipped, not mounted, cancelled |
| `--bad` | #ff6b6b | #c2353a | failed, cancel, drive not usable |
| `--focus` | #b6c8ff | #2f5bea | 3px focus ring (never removed) |

Light mode follows `prefers-color-scheme: light`, and `data-theme` can force either.

## Type and spacing
System font stack. Scale: 11.5 / 12.5 / 13.5 / 15 / 16 / 19 / 26px. Labels are uppercase
at 11.5px with 0.12em tracking. Numbers use tabular figures.
Spacing on a 4px base. Panels 16px radius, tiles 16px, controls 10–12px, pills fully round.

## Components
- **Brand mark:** planet with a ring and moon, drawn in the accent colour.
- **Status pills (header):** disc presence (green dot when a disc is in the drive) and job state (pulsing blue while ripping).
- **Drive card:** radio-style. Shows filesystem chip, usage meter and free space. Non-exFAT and read-only drives are disabled with the reason.
- **Switch:** verify on/off, gradient when on.
- **Filter chips:** All, Installed, Folders, PKG, Disc. Only kinds present are shown, with counts.
- **Game tile:** square cover art (`/api/icon`, or a gradient with initials from the title ID when there is no art), a kind label, a checkbox-style tick, a "Not mounted" band on unavailable titles. Selected tiles get an accent ring. The tile is a `role="checkbox"` with `aria-checked`.
- **Activity ring:** SVG progress ring. Accent while copying, green while verifying.
- **Step track:** Scan, Copy, Verify, Done, with the current step highlighted.
- **Result card:** name, ID, status chip (Verified, Copied, Failed, Skipped, Cancelled), path and details.
- **Dock:** sticky bottom bar with the selection summary (count, size, space left after the job), Cancel and Start. Start is disabled when nothing is selected, no usable drive is connected, or the selection will not fit.
- **Toast:** short confirmation at the bottom, auto-dismissed after about 3.5s.

## Interaction
- Tap or click a tile to toggle it. Enter or Space does the same.
- Arrow keys move between tiles by row and column. The grid works with a D-pad.
- Cancel asks for confirmation, because it leaves a partial copy behind.
- Polling: status every 1s while ripping, every 2.5s when idle. Disc presence is checked every few idle polls.

## Accessibility
Text contrast is at least 4.5:1 for body text in both themes. Focus is always visible.
Reduced motion turns off transitions and the pulse. Live status is announced through
`aria-live` on the toast region.

## Icons
Cover art comes from the console. Other marks are inline SVG (check, refresh) with
`currentColor`. No emoji and no icon font.
