# Omarchy Plugin Manager

A standalone native desktop app, agent-friendly CLI (`omarchy-pm`), and Omarchy
bar-widget plugin for managing Omarchy shell plugins: installed and not-yet-installed
plugins from the official [plugins.omarchy.org](https://plugins.omarchy.org/) catalog,
plus your own custom/local plugins.

The GUI is a standalone native Qt Quick/C++ window (not a TUI or browser tab) that opens
from the app launcher. The repository root is also a valid Omarchy 4.5/4.6+ bar-widget
plugin (`io.github.itsme-lucas.omarchy-plugin-manager`): its puzzle icon opens a panel that
launches the desktop app, shows live installed/enabled plugin counts, and offers to build
and install the app from this repository when it is missing. The GUI, CLI, and plugin all
share the same core library, state store, history log, origin detection, lockfile, and
backup gate.

```text
omarchy-plugin-manager/
├── manifest.json             Omarchy plugin manifest (bar-widget)
├── BarWidget.qml             bar icon entry point
├── Panel.qml                 popup: launch app, plugin counts, first-run setup
├── preview.png               marketplace preview image
├── src/                      C++ core, Qt Quick UI, and omarchy-pm CLI frontend
├── tests/                    core, GUI and black-box CLI tests
├── share/                    .desktop entry, SVG icon, shared agent skill
├── AGENT_GUIDE.md            complete agent/CLI reference and schemas
├── bin/build, bin/test       build/test helpers
├── bin/build-app             installs the pinned release, or builds from source with --source
└── CMakeLists.txt
```

## Install as an Omarchy plugin

Requires Omarchy 4.5 / 4.6+ with the Quickshell bar. The plugin itself has no extra
runtime dependencies beyond Omarchy. On x86_64, first-run setup downloads the pinned
GitHub release archive, verifies its SHA-256, and installs the desktop app and CLI into
`~/.local`; no build tools or root access are needed. Backups need `tar` plus `xz` (or
`7z`), which Omarchy already includes.

The pinned release is [v1.0.0](https://github.com/itsme-lucas/omarchy-plugin-manager/releases/tag/v1.0.0):
asset `omarchy-plugin-manager-1.0.0-x86_64.tar.gz`, SHA-256
`1818fada8557a87cf275fc9317f78c04c93737fb79225751a776f67b8fac696a`. The archive contains the
app and CLI binaries built from this repository's source at the release commit, plus the
`.desktop` entry, icon, guide, README, LICENSE, and skill payload.

```bash
omarchy plugin add https://github.com/itsme-lucas/omarchy-plugin-manager.git --enable
```

1. Click the puzzle icon in the bar.
2. Choose **Set up app** the first time. A floating terminal runs `bin/build-app`, which
   downloads the pinned x86_64 release, verifies its SHA-256, and installs the desktop
   app (`omarchy-plugin-manager`), the CLI (`omarchy-pm`), the `.desktop` entry, icon,
   guide, and skill payload into `~/.local`. Reopen the panel when it finishes.
3. Choose **Open Plugin Manager** (or right-click the bar icon) to open the desktop app.
   The panel also shows the current installed/enabled plugin counts.

On other architectures, offline machines, or with `bin/build-app --source`, setup falls
back to a local source build. That needs Qt 6.5+ development packages (Core, Gui,
Network, Qml, Quick, QuickControls2, Concurrent, Test), the Qt 6 SVG image format plugin
(`qt6-svg`), CMake 3.21+, and a C++17 compiler; everything still installs into `~/.local`
and `~/.cache` with no root access.

Manual build from a checkout (same result as `bin/build-app --source`):

```bash
bin/build
bin/test
cmake --install build --prefix ~/.local
```

Then launch **Omarchy Plugin Manager** from the app launcher (`Super + Space`) or run
`omarchy-plugin-manager`; the CLI is available as `omarchy-pm` (on Omarchy's default PATH,
`~/.local/bin`).

### Remove

```bash
omarchy plugin remove io.github.itsme-lucas.omarchy-plugin-manager
```

To also remove the desktop app, CLI, launcher entry, icon, guide, and agent skill payload:

```bash
rm -f ~/.local/bin/omarchy-plugin-manager ~/.local/bin/omarchy-pm
rm -f ~/.local/share/applications/omarchy-plugin-manager.desktop
rm -f ~/.local/share/icons/hicolor/scalable/apps/omarchy-plugin-manager.svg
rm -rf ~/.local/share/doc/omarchy-plugin-manager
rm -rf ~/.local/share/omarchy-plugin-manager
rm -rf ~/.cache/omarchy-plugin-manager
```

`~/.local/share/omarchy-plugin-manager/` holds the catalog cache, history, origin
overrides, lockfile, backups, and installed skill copy. Backups are deleted too, so copy
any archive you want to keep from its `backups/` folder first. If you linked the installed
skill into `~/.agents/skills` (or a harness skill directory), remove those symlinks too;
they point at that folder and stop resolving once it is removed.

## Features

- Official catalog + local state merged into one searchable list (6,000+ catalog plugins):
  **Installed + Enabled**, **Installed + Disabled**, **Not Installed**, **Custom (Local)**.
- Origin detection and badges:
  **Official (Web)** vs **Custom (Local)**, with reasons (`catalog_listed`, `remote_match`,
  `not_in_catalog`, `symlink`, `remote_mismatch`, `unmanaged_local`, `explicit_override`).
- Enable/disable actions are origin-aware:
  - Official not installed → install via the Omarchy plugin workflow, then enable.
  - Official installed → disable **and uninstall** its files (never left installed disabled).
  - Custom/local → disable only; **your code is kept**.
  - Protected first-party Omarchy built-ins → disable only; system files are never removed.
- Explicit custom-plugin deletion is **backup-gated**: `.tar.xz` with LZMA2 extreme
  (`xz -9e`) by default, `.7z` LZMA2 Ultra fallback, verified non-empty/listable archive in
  `~/.local/share/omarchy-plugin-manager/backups/`, symlink-safe, and blocked if backup fails.
- Persistent **History** view/log shared by GUI and CLI, with backup archive paths and
  one-click re-enable/use-again.
- Full action logs (stdout/stderr/exit code) and clear errors in the GUI and JSON CLI.
- Follows the active **Omarchy theme** live: colors are read from
  `~/.local/state/omarchy/current/theme/colors.toml` (and `light.mode` / `mode`) and the
  app switches between light and dark palettes when the system theme changes, with derived
  surfaces, borders, accents and readable status tints. Sharp-cornered flat UI throughout:
  1 px borders, zero rounded corners, no gradients, blur, glassmorphism, shadows, or glow.

## Build and test

Dependencies: Qt 6.5+ development packages (Core, Gui, Network, Qml, Quick,
QuickControls2, Concurrent, Test), the Qt 6 SVG image format plugin (`qt6-svg`), CMake
3.21+, a C++17 compiler, Python 3 (CLI integration tests), `tar`, `xz` and/or `7z`.

```bash
cd ~/Projects/omarchy-plugin-manager
bin/build
bin/test
```

`bin/test` runs the core tests, the real QML window tests offscreen, and the black-box
`omarchy-pm` CLI integration suite. CLI tests use temporary directories, fake
`omarchy`/`omarchy-shell` binaries and a local catalog server; they never touch your real
plugins or shell.

Plugin checks (same rules as the marketplace):

```bash
omarchy plugin validate .
qmllint -I "$OMARCHY_PATH/shell" BarWidget.qml Panel.qml
```

Install for your user (binary, CLI, `.desktop`, icon, guide, skill payload):

```bash
cmake --install build --prefix ~/.local
```

To cut a new release, bump `version` and `release_sha256` in `bin/build-app`, build with
`bin/build`, stage the install tree into `omarchy-plugin-manager-<version>-x86_64/` (adding
`README.md` under `share/doc/omarchy-plugin-manager/`), tar it as
`omarchy-plugin-manager-<version>-x86_64.tar.gz`, and attach it to the matching GitHub
release tag.

Then launch **Omarchy Plugin Manager** from the app launcher (`Super + Space`) or run
`omarchy-plugin-manager`; the CLI is available as `omarchy-pm` (on Omarchy's default PATH,
`~/.local/bin`).

## Keyboard shortcuts

| Key | Action |
|---|---|
| `Ctrl+R` | Refresh catalog/local plugins from network |
| `1` | Catalog view |
| `2` | History view |
| `/` | Focus search (Catalog) |
| `?` or `F1` | Show all shortcuts |
| `Esc` | Close dialog / shortcuts panel |
| `Ctrl+Q` | Quit |

Single-key shortcuts are disabled while typing in a field or while a dialog is open.
Search, origin filters, state filters, the detail pane, action buttons, confirmation
dialogs, and the log panel are all mouse- and keyboard-usable.

## CLI in 60 seconds

```bash
omarchy-pm catalog list --search weather --json
omarchy-pm status io.github.maajix.spotlight --json
omarchy-pm enable acme.weather --dry-run --json
omarchy-pm enable acme.weather --yes --json
omarchy-pm disable com.example.custom --yes --json       # files kept (custom)
omarchy-pm disable acme.weather --yes --json             # official: disable + uninstall
omarchy-pm delete com.example.custom --dry-run --json    # backup path + exact deletion command
omarchy-pm delete com.example.custom --yes --json        # backup gate, then delete
omarchy-pm history list --json
omarchy-pm backup create com.example.custom --json
omarchy-pm backup restore com.example.custom-20261221T170126Z.tar.xz --yes --json
```

JSON is the default when stdout is not a TTY, so agents always get
`{ok, data, error, warnings}`. Exit codes: `0` success/dry-run, `2` invalid/missing/
confirmation required, `3` backup failed/aborted, `4` external/network/lock error.
`--no-logs` omits raw scan logs from successful responses so agent context stays small.

**Agents** can run `omarchy-pm guide` to print the full guide (installed at
`~/.local/share/doc/omarchy-plugin-manager/AGENT_GUIDE.md`). A shared skill payload is
installed at `~/.local/share/omarchy-plugin-manager/skills/omarchy-pm/SKILL.md`; link or
copy it into `~/.agents/skills/omarchy-pm` (and your agent's skill directory, such as
`~/.claude/skills` or `~/.codex/skills`) to make it auto-discoverable. It summarizes the
safe workflow and points back to the guide.

The **complete command reference, exact JSON schemas, origin rules, disable/delete
semantics, locking behavior, dry-run recipes, environment overrides and troubleshooting**
are in [`AGENT_GUIDE.md`](AGENT_GUIDE.md).

## Data and safety

- Plugins execute unsandboxed with your user privileges. Enable/install shows a warning;
  only install code you trust.
- `disable` never deletes custom/local plugin files. It does disable **and remove** official
  catalog plugins so none are left installed-disabled; protected built-ins are never removed.
- `delete` only applies to custom/local plugins and always creates/verifies a
  maximum-compression archive first. If backup creation or verification fails, deletion is
  blocked and the plugin is untouched.
- Default state: `~/.local/share/omarchy-plugin-manager/` (catalog cache, history, origin
  overrides, lock, backups); plugins live in `~/.config/omarchy/plugins/`. All paths and
  external commands can be overridden for testing (see `AGENT_GUIDE.md`).

## License

MIT — see [`LICENSE`](LICENSE).