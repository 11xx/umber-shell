# umber-shell

C11 platform host and desktop toolkit bridging `umber` (rendering and text) and `gishur` (layout and hit-testing) to native Wayland/SDL3 consumers. Companion to `ushpar` (editable UI SDK); direct consumers (`fari`, `rotulus`, `mahaf`, `muzaiten`, `loop-scrobbler`) use `umber-shell` directly via `pkg-config umber-shell` or `pkg-config umber-shell-host`.

## Capability map

Public headers install under `<includedir>/umber-shell/`:

| Capability | Header | Key entry points |
| --- | --- | --- |
| Wayland layer-shell overlays, subsurfaces, border strips, CPU/Vulkan layer targets | `umber-shell/layer.h` | `ush_layer_open`, `ush_layer_surface_*`, `ush_layer_cpu_target_*`, `ush_layer_strip_*`, `ush_layer_surface_set_blur` (compositor blur behind a surface), `ush_layer_surface_set_glass` (compositor glass, `umber-shell/glass.h`) |
| SDL3 desktop host, render loop, drop batches, font/text scale snapping | `umber-shell/host.h`, `host_testing.h` | `ush_host_open_v2`, `ush_desktop_prepare`, `ush_snap_font_px`, `ush_snap_text_scale` |
| Text input/area, scroll/scrollbar, toggles, numeric steppers, menu nav, overlay placement | `umber-shell/controls.h` | `ush_text_input_*`, `ush_text_area_*`, `ush_text_measure_ops_from_umber`, `ush_scroll`, `ush_overlay_scrollbar`, `ush_toggle`, `ush_numeric`, `ush_menu_nav_key`, `ush_overlay_place`, `ush_overlay_stack` |
| `.skin` / `.layout` / `.keybindings` DSL parser | `umber-shell/dsl.h` | `ush_dsl_parse`, `ush_dsl_opts_skin`, `ush_dsl_opts_layout` |
| Desktop portal (appearance, reduced motion, file dialogs), Fontconfig discovery, XDG paths, atomic writes | `umber-shell/plat.h` | `ush_portal_*`, `ush_fonts_discover`, `ush_xdg_resolve`, `ush_file_write_atomic` |
| Image sniff, decode, resample, average RGB | `umber-shell/media.h` | `ush_image_decode_*`, `ush_image_resample_*` |
| Accessibility tree and Linux AT-SPI bridge | `umber-shell/access.h`, `atspi.h` | `ush_atspi_open`, `ush_atspi_publish` |

## Non-obvious invariants

- Check sibling `umber` (`AGENTS.md`, including `umber/cpu.h`) and `gishur` (`AGENTS.md`) before adding rendering or layout primitives here; `umber-shell` owns platform surfaces, input/control state, and desktop integration.
- `umber-shell/glass.h` has the compositor draw umber's transmissive material beneath a surface (`ush_layer_surface_set_glass`, `ush_host_set_glass`), so it bends the real desktop. Only the `umber-glass-hyprland` plugin offers it today, and it can come and go while an application runs: ask `ush_layer_has_glass` or `ush_host_has_glass` each frame and paint an own background, with blur, when it says no.
- `ush_snap_font_px` and `ush_snap_text_scale` currently live in `host.h` even when needed by `layer.h`-only consumers.
- `umber-shell/media.h` handles images only (not audio/video decoding).
- On Wayland compositors such as Hyprland, a subsurface parent must have an attached buffer to map child strips, and synced child subsurfaces extending below a parent layer surface can be clipped to the parent box unless accounted for in geometry.
- `pkg-config --static --libs umber-shell-host` links `gishur`, `umber`, and `umber_cpu` transitively; direct consumers still need to include `gishur.h` or `umber/cpu.h` explicitly to use them.

## Mockups and experiments

The sibling `umber-gallery` repository holds every visual option tried for overlays, controls and compositor effects, with the chosen one marked. Search it (`./gallery find WORDS`) before designing, and draw new options there first, following its `AGENTS.md`. Its `tools/nested-hyprland` runs a layer surface in a real Hyprland that no monitor shows: use it to check blur, layer rules and frame time.
