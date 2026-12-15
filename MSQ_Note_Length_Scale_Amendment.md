# MSQ Amendment — Note Length Scale (PENDING BUILD)

Status: **requested by owner 2026-12-15 ("put the feature for
MSQ into the pending queue as well"), designed here, NOT
built.** Pending build queue with the DSQ Hit Density,
Librarian Legend 32ch/stem-naming, and Sample Jockey Loop
Tempo Sync amendments. Build only on owner go-ahead, through
MSQ's full completion cycle.

## Request and existing behaviour

Owner asked for a knob to lengthen/shorten notes in a pattern
globally. MSQ already has **Gate Length** (1–100%, default
50%): at playback, effective gate % = per-step
`gateLengthOverride` when set, otherwise global Gate Length.
Turning Gate Length rescales all non-override notes live.

What the existing knob does *not* do:
1. It does not scale notes carrying per-step gate-length
   overrides (set by transforms such as tie/glide).
2. It is absolute (% of step), not a relative multiplier.

## Amendment design (frozen for the future build)

- **New appended parameter `Note Length Scale`** (appended at
  the ParamId enum end, existing patches never remap):
  range **10–200%**, default **100%**, spoken as percent.
  Panel widget appended in the existing Gate Length control
  group, existing positions unmoved.
- **Behaviour:** effective gate percentage =
  `basePct × scale`, where basePct is the per-step override
  when set, otherwise global Gate Length. Applied uniformly
  in the playback gate calculation (including arp/chop
  sub-step gates, which use the same gateLenPct value). At
  100% playback is byte-identical to the current build.
  The 100%-of-step ceiling is a **global context-menu
  setting** `Note Length Overrun` (owner decision
  2026-12-15, stored in module JSON `noteLengthOverrun`,
  default Clamp):
  - **Clamp to Step (default):** effective gate clamped to
    100% of the step (notes never overrun).
  - **Overrun into Rests:** gate may extend past the step
    end while following steps are rests; it is cut at the
    next note onset (builder freeze). Effective percentage
    itself is still clamped to the scale range output
    (max 200% of base) — overrun length comes from the
    following rest steps' durations, not from exceeding
    the percentage calculation.
- **Non-destructive:** stored steps/overrides are never
  rewritten by this knob; it is a live playback multiplier,
  fully reversible by returning to 100%.
- **Persistence:** param value persists as a normal patch
  param; optional JSON key (`noteLengthScale`) for
  preset/config round-trips, loaded with default 100 when
  absent. Old patches load unchanged.
- **Accessibility:** one named knob "Note Length Scale"
  speaking percent, grouped with Gate Length in tab order;
  no new menus.

## Verification preview (future build checklist)

- [ ] Scale 100%: playback identical to current build
      (replica trace incl. arp/chop sub-gates).
- [ ] Scale <100% shortens override and non-override notes
      proportionally; >100% lengthens both (Clamp mode: to
      100% of step; Overrun mode: into following rests, cut
      at next onset); Gate Length knob still applies as the
      base for non-override notes (both knobs compose:
      effective = gate% × scale).
- [ ] Old patches/presets load at 100% unchanged; JSON
      round-trip preserves the scale.
- [ ] Panel audit + Rack Scanner clean; full completion
      sweeps before packaging (build only on go-ahead).
