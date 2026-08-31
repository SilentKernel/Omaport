# assets/

Nothing in this directory ships.

- `logo.png` — original Omaport art: a blocky lighthouse, generated for this
  project and licensed MIT with the rest of the repository. Its opaque white
  corners have been flooded to transparent, because they painted four bright
  wedges around the tile on a dark background. It is the reference the shipped
  icon, `pkgbuild/omaport.svg`, was traced from — and only a reference: the
  shipped mark is hand-written, because the generated art measured out onto
  half-units with three taper steps too fine to survive a 16 px render.
  `tests/icon_tests.cpp` is the real specification. This art is not derived
  from any other project's, which would not be ours to use.
- `screenshot.png` — the hero capture at the top of `README.md`: an SFTP
  session browsing a remote home directory, in a green Omarchy theme.
- `screenshot-shortcuts.png` — the `?` keyboard-shortcuts sheet, shown in the
  README's browser section.

Replace both with current captures when the UI changes.
