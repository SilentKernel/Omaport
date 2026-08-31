# Omaport — Agent Guide

Omaport is a native file-transfer client for [Omarchy](https://omarchy.org):
bookmarks, a remote file browser, and a transfer queue for SFTP, FTP, WebDAV,
S3, B2 and the ~60 other backends [rclone](https://rclone.org) speaks. Qt Quick
(QML, Material style) UI following the live Omarchy theme, with rclone as the
transfer engine.

**Every line here is written for this project.** Omaport is MIT, and copies no
code from any other transfer client — most of which are GPL, and none of which
are ours to take from. What another program *does* may inform this one; how it
is written never may. Functionality and file formats are not copyrightable;
source code is. Study the former, never take the latter.

## Principles

- **Native and instant.** Qt Quick, one binary, no Electron, no Java. Opening a
  bookmark shows a directory listing immediately.
- **rclone does the transferring.** Never re-implement a protocol. If a feature
  exists as an `rclone rc` endpoint, call it.
- **Omarchy aesthetics.** The UI follows `colors.toml` and the shell text size
  from the current Omarchy theme, live. Uses `omarchy-notification-send` when
  available.
- **Secrets stay secret.** Passwords and tokens live in the Secret Service
  keyring, are passed to rclone in POST bodies (never argv, never a shared
  `rclone.conf`), and are obscured with `core/obscure`. The one file that
  leaves the machine with passwords in it — the bookmark export — is sealed
  with OpenSSL's AES-256-GCM under a PBKDF2 key, never anything hand-rolled.
- **No backwards compatibility.** Break config formats, keybindings and
  internals whenever it keeps the code simpler. No migration shims.

## Repository layout

| Path | Purpose |
|---|---|
| `src/main.cpp` | Entry point: Material style, desktop file, engine bootstrap |
| `src/theme.{h,cpp}` | Omarchy `colors.toml` palette + `shell.toml` text size, live `QFileSystemWatcher` reload |
| `src/rcdaemon.{h,cpp}` | Lifecycle of the `rclone rcd` child process |
| `src/rcclient.{h,cpp}` | JSON-RPC client for the rclone remote-control API |
| `src/sshagent.{h,cpp}` | Finds a live ssh-agent socket for the rclone child, and explains its absence |
| `src/settings.{h,cpp}` | The six preferences and their `settings.json` store |
| `src/protocols.{h,cpp}` | Backend catalogue: fields, labels and options per protocol |
| `src/bookmarks.{h,cpp}` | Bookmark model, JSON store, connection-string builder, `Connector` |
| `src/keychain.{h,cpp}` | Secret Service (libsecret) credential storage |
| `src/vault.{h,cpp}` | The export envelope: PBKDF2-HMAC-SHA256 + AES-256-GCM |
| `src/bookmarkexport.{h,cpp}` | Bookmarks (and their keyring passwords) in and out of that file |
| `src/localpane.{h,cpp}` | The local pane: a `Navigator`/`ListingModel` pair on `:local:/`, its visibility, and the folder it remembers |
| `src/listing.{h,cpp}` | `QAbstractTableModel` of one remote directory, plus its file operations |
| `src/navigator.{h,cpp}` | Current path, back/forward history, breadcrumbs, path normalisation |
| `src/transfers.{h,cpp}` | Transfer queue model, async jobs, `core/stats` progress |
| `src/folderpicker.{h,cpp}` | xdg-desktop-portal folder chooser for "Download to…" |
| `src/fileinfo.{h,cpp}` | Per-file stat, metadata, backend capabilities, on-demand checksum |
| `src/fileeditor.{h,cpp}` | Edit-in-`$EDITOR` round-trip with save-back |
| `src/backend.{h,cpp}` | QML-facing facade, exposed as the `backend` context property |
| `src/*.qml` | UI, embedded in the binary via `src/resources.qrc` |
| `tests/` | Headless QtTest suites — real rclone against `:local:` / `:memory:` |
| `tests/sftp/` | Dockerised end-to-end demos — `demo.sh` (file round trip), `agent-demo.sh` (ssh-agent auth). Not part of `bin/test` |
| `pkgbuild/` | Arch package: `PKGBUILD`, desktop entry, `omaport.svg` (the icon that ships) |
| `assets/` | Reference art only (`logo.png`) and the README screenshot slot. Nothing here ships |
| `CMakeLists.txt`, `tests/CMakeLists.txt` | The build: one `omaport-core` library, one executable, fifteen suites |
| `Makefile` | `build`, `smoke`, `tidy`, `qt-tidy`, `check`, `check-all`, `install`, `clean` |
| `.clang-tidy` | The checks `make tidy` enforces, and why each exclusion is unavoidable. clangd reads it too |
| `bin/build`, `bin/test`, `bin/install` | The only entry points you need |

## Architecture

```
omaport (Qt6 / QML Material)
   │  JSON-RPC over 127.0.0.1, per-run user/pass in the environment
   ▼
rclone rcd                       ← one child process, spawned at startup
   ├─ operations/list            → browser rows
   ├─ operations/mkdir|deletefile|movefile|copyfile
   ├─ sync/copy (_async, _group) → queued transfers → job/status
   └─ core/stats?group=          → per-transfer progress
```

`core/stats` scoped to a group reports that job's `bytes`, `totalBytes`, and
its `speed` once a transfer outlasts one poll. It never fills the group's
`eta` — rclone only sets that on per-file `transferring[]` entries — so
`TransferModel` derives ETA from remaining bytes and speed. Completion and
failure come from `job/status`, the only place rclone's error text appears.

`Settings` is the one place a user choice crosses into the models: `Backend`
applies `concurrentTransfers` to `TransferModel`, `showHidden` to both
`ListingModel`s, `downloadFolder` to the queue, `localFolder` and
`localPaneVisible` to the local pane — and nothing else reads `settings.json`. `ListingModel` itself defaults to showing everything; the
*preference* is what hides dotfiles, so a model built in a test behaves like
the directory it looks at.

The browser is two panes of the same component. `src/FilePane.qml` is one
directory as a table — rows, selection, keyboard, file operations, drops — and
knows nothing about which side it is drawing; `src/Browser.qml` hosts the
remote one and `src/LocalPane.qml` the local one, and each host decides which
way bytes travel. The local pane browses rclone's own `:local:` backend
(`fs = ":local:/"`, path = the absolute directory minus its leading slash), so
there is no second listing implementation and no second set of file
operations. Every objectName inside a pane is built from its `namePrefix`,
which is why `listingTable` still means the remote one.

Transfers refresh by destination, not by button: a completed transfer refreshes
whichever pane is showing the directory it landed in, debounced so a ten-file
drop costs one listing per side.

An `xdg-open sftp://…` becomes an ad-hoc `Bookmark` through
`bookmarks::fromUrl()` and `Connector::resolveWith()`: no id, never saved,
never touches the keyring, and its window title comes from
`bookmarks::displayNameForUrl()` — not from the connection string, which
carries the password.

Bookmarks are **never** written to `~/.config/rclone/rclone.conf`. Each is
rendered at call time into an rclone connection string
(`:sftp,host=example.com,user=me,pass=OBSCURED:/srv`) and passed in the
request body. Omaport's own state lives in `~/.config/omaport/`.

## Invariants — and the test that enforces each

Break one of these and a suite fails; where none does yet, the invariant is
stated here so you do not learn it from a security report.

- **No secrets on argv, ever.** Connection strings, passwords and the rcd
  credentials travel in POST bodies or the child's environment.
- **Never read or write `~/.config/rclone/rclone.conf`.**
- **Theme sizes are properties, never a `Q_INVOKABLE`.** QML captures binding
  dependencies on property reads; a size computed through an invokable freezes
  at window-open. Write every size as it should look at base-size 12 — text as
  `theme.fontBody` and friends, structure as `Math.round(N * theme.textScale)`.
  A ui_test fails on any `font.pixelSize:` literal. What deliberately does
  *not* scale: the window minimum size, `Layout.minimumWidth`s that let rows
  compress, hairline separators, corner radii. theme_tests walks base-size
  9–20 at two window widths and fails if the toolbar overflows its pane.
- **The browser owns its selection; `TableView` does not.** Both of
  TableView's built-in navigations — `pointerNavigationEnabled` and
  `keyNavigationEnabled` — *clear* the selection on their way to moving the
  current index, so with either one on a click or an arrow key leaves the table
  with a cursor and nothing lit. Both are off in `src/Browser.qml`, and
  `selectRow` / `toggleRow` / `extendTo` / `selectAllRows` drive the
  `ItemSelectionModel` themselves. A ui_test clicks a real row with
  `QTest::mouseClick` and fails if the selection does not survive it.
- **Accent fills ask `Theme::textOn()` for their label colour.**
  `src/AccentButton.qml` is that rule as a component. Material's
  `highlighted: true` is forbidden on accent fills — its label is hardcoded
  white under a dark theme.
- **The help sheet is checked against reality.** A ui_test collects every
  `Shortcut` in the loaded QML tree and fails if one is missing from
  `src/HelpSheet.qml`, or if the sheet lists a key that binds to nothing. Add
  a `Shortcut`, add its row.
- **A delegate never shadows `index`, and never binds to an invokable.** A
  ListView delegate declares its own required `index`; a component that also
  has a property of that name shadows it, and every row silently paints row
  zero. And a binding written as `model.get(index)` depends on nothing, so it
  is evaluated once and never again — roles are what a view is told about.
  Both bugs were live in the transfer panel; a ui_test now reads what each row
  is actually painting.
- **Vault crypto is OpenSSL only.** PBKDF2-HMAC-SHA256 (600k iterations) +
  AES-256-GCM in `src/vault.cpp`. Never hand-roll, never lower the parameters.
- **The local pane's folder falls back, and never forgets.** First run opens
  `$HOME`; after that the folder it was last showing; a folder that has been
  deleted, moved or made unreadable opens `$HOME` *without* overwriting what
  was remembered, so an unmounted drive comes back. `localpane::startingFolder()`
  is the whole rule and localpane_tests walks all four cases.
- **The local pane opens in the shape it was left in.** `Ctrl+L` is written to
  `Settings::localPaneVisible` the moment it is pressed, and `Backend` applies
  it before the QML loads, so a pane that was open last run is painted open on
  the first frame. Remembered state, not a Preferences control — the dialog
  does not list it. localpane_tests restarts a real `Backend` on both shapes.
- **A request the daemon never answered is sent again, once.**
  QNetworkAccessManager reuses its connections to `rcd`, and a reused connection
  can be one the server is closing at that instant: the request goes out, and no
  status line and no body come back. `RcCall::handleReply()` retries exactly that —
  `RemoteHostClosedError` **and** no HTTP status **and** zero bytes, which
  together prove rclone never ran it, so `mkdir` and `deletefile` are as safe
  to resend as `list`. Any other error, or a connection lost mid-body, still
  fails. Two rcclient_tests drive both sides against a `QTcpServer` that drops
  on cue; before this, one run in six of the parallel suite died on a
  "Connection closed" that had nothing to do with the test.
- **Degrade gracefully.** No rclone → a clear "install rclone" state. No
  keyring → session-only passwords, said out loud. Never crash, never write
  plaintext passwords to disk as a fallback.

## Build and verify

```bash
./bin/build     # cmake + ninja → build/omaport
./bin/test      # every suite, in parallel, offscreen (args go to ctest)
./bin/install   # build, then makepkg -fsi from pkgbuild/

make check      # build + suites + both linters on what you changed
make check-all  # the same, linting the whole tree — run this before a commit
```

Always run `./bin/test` after behavioural changes; it takes about half a
minute. Narrow it with ctest's own flags — `./bin/test -R theme`,
`./bin/test --rerun-failed`.

`src/` is compiled once into the `omaport-core` static library, and the
executable and all fifteen suites are thin shells over it. Add a suite by
writing `tests/<name>.cpp` and naming it in `tests/CMakeLists.txt` — in
`OMAPORT_SERVER_SUITES` if it drives a real rclone through
`tests/rctestserver.cpp`, in `OMAPORT_TEST_SUITES` otherwise.

Suites run concurrently and must stay independent: take a port from the kernel,
write into a `QTemporaryDir`, and never touch the developer's real config or
keyring. Nothing carries a CTest `RESOURCE_LOCK` and nothing should need one.

`make tidy` (clang-tidy) and `make qt-tidy` (clazy) read the compile database
and fail the build on a finding. Both are clean across the tree; keep them that
way rather than adding an exclusion. Where a check genuinely cannot be satisfied
the reason is written down next to it — in `.clang-tidy`, in `CLAZY_CHECKS` in
the Makefile, or as a `NOLINTNEXTLINE` / `clazy:excludeall` comment on the spot.
Note that clazy runs under `-Werror`, so it reports one finding per file and the
next appears only once you have fixed that one. Both default to the files that differ from the
branch point; `make check-all` sweeps everything. Neither is installed by
necessity — when the tool is missing the target says so and skips.

The suites are not mocks: the model and transfer suites spawn a **real**
`rclone rcd` on rclone's
built-in `:local:` and `:memory:` backends, so a passing run means real
listings and real byte-for-byte copies, with no network and no Docker.

`tests/sftp/demo.sh` (file round trip) and `tests/sftp/agent-demo.sh`
(ssh-agent auth with no `SSH_AUTH_SOCK`) prove the same against a real
Dockerised SFTP server; both need Docker and stay outside the suite, which
must remain runnable without it.

Build deps (Arch): `cmake ninja qt6-base qt6-declarative qt6-svg libsecret
openssl`. Optional and picked up when present: `ccache`, `clang-tidy` (in
`clang`), `clazy`.
Runtime deps: `rclone`, `xdg-desktop-portal`, a Secret Service provider
(e.g. `gnome-keyring`).

## Release process

1. Bump `pkgver` in `pkgbuild/PKGBUILD`.
2. `make check-all`, then `./bin/install` to verify packaging.
3. Commit and tag `v<version>`. **Never commit or push without being asked.**

Keep `README.md` in sync with user-facing behaviour, and this file in sync
with the layout and build commands.
