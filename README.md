# Omarchy Plugin Manager

A standalone native desktop app and agent-friendly CLI (`omarchy-pm`) for managing
Omarchy shell plugins: installed and not-yet-installed plugins from the official
[plugins.omarchy.org](https://plugins.omarchy.org/) catalog, plus your own custom/local
plugins.

The GUI is native Qt Quick/C++ (not a TUI, browser tab, or panel) and opens as its own
window/process from the app launcher. The GUI and CLI share the same C++ core library,
state store, history log, origin detection, lockfile, and backup gate.

```text
~/Projects/omarchy-plugin-manager
├── src/                      C++ core, Qt Quick UI, and omarchy-pm CLI frontend
├── tests/                    core, GUI and black-box CLI tests
├── share/                    .desktop entry and pastel geometric SVG icon
├── AGENT_GUIDE.md            complete agent/CLI reference and schemas
└── bin/build, bin/test       build/test helpers
```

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

Dependencies are already present on Omarchy: Qt 6.5+ (Core, Gui, Qml, Quick,
QuickControls2, Concurrent, Network, Test), CMake, a C++17 compiler, Python 3 (CLI
integration tests), `tar`, `xz` and/or `7z`.

```bash
cd ~/Projects/omarchy-plugin-manager
bin/build
bin/test
```

`bin/test` runs the core tests, the real QML window tests offscreen, and the black-box
`omarchy-pm` CLI integration suite. CLI tests use temporary directories, fake
`omarchy`/`omarchy-shell` binaries and a local catalog server; they never touch your real
plugins or shell.

Install for your user (binary, CLI, `.desktop`, icon):

```bash
cmake --install build --prefix ~/.local
```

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
`~/.local/share/doc/omarchy-plugin-manager/AGENT_GUIDE.md`), and a shared skill at
`~/.agents/skills/omarchy-pm/SKILL.md` (linked into Claude Code and Codex) summarizes
the safe workflow and points back to the guide.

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