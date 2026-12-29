# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Repository overview

This repository ships three things from one codebase:

- **`omarchy-plugin-manager`** — standalone native Qt 6 / C++17 Qt Quick desktop app.
- **`omarchy-pm`** — agent-friendly CLI for managing Omarchy shell plugins.
- **An Omarchy 4.5/4.6+ bar-widget plugin** at the repository root
  (`manifest.json`, `BarWidget.qml`, `Panel.qml`, `preview.png`), published on GitHub as
  `io.github.itsme-lucas.omarchy-plugin-manager`.

All three share the static core library **`omarchy-pm-core`** and the same on-disk state.
Canonical docs, keep them in sync when behavior changes:

- `README.md` — user-facing install, plugin setup, removal, build/test, CLI quickstart.
- `AGENT_GUIDE.md` — full CLI reference, JSON schemas, exit codes, safety rules, env vars,
  troubleshooting. Installed to `~/.local/share/doc/omarchy-plugin-manager/AGENT_GUIDE.md`
  and printed by `omarchy-pm guide`.
- `COLLAB_API.md` — core ↔ CLI contract (engine methods, gating, origin rules, backup
  semantics, schemas).
- `share/skills/omarchy-pm/SKILL.md` — short agent operating checklist.

## Commands

```bash
bin/build                      # configure + build all targets in build/ (Release)
bin/test                       # build then ctest: core, gui, cli (offscreen)
bin/test -R gui                # single ctest suite (core | gui | cli); -V for verbose
cmake --install build --prefix ~/.local
```

Single tests:

```bash
QT_QPA_PLATFORM=offscreen ./build/opm-core-tests originRulesDirect
QT_QPA_PLATFORM=offscreen ./build/opm-gui-tests themeFollowsLiveThemeSwitch
python3 tests/test_cli.py build/omarchy-pm CliTest.test_no_logs_omits_logs_from_success_only
./build/opm-core-tests -functions   # list QtTest function names
```

QML and plugin checks:

```bash
for f in src/Main.qml src/components/*.qml; do qmllint -I build "$f"; done
omarchy plugin validate .
qmllint -I "$OMARCHY_PATH/shell" BarWidget.qml Panel.qml
omarchy agent look plugin . --out /tmp/plugin-look.png
```

Run/visual checks:

```bash
./build/omarchy-plugin-manager
omarchy agent look app --size 1280x820 --after 3 --out /tmp/app.png -- ./build/omarchy-plugin-manager
omarchy agent look app --theme catppuccin-latte --size 1280x820 --after 3 --out /tmp/app-light.png -- ./build/omarchy-plugin-manager
```

Plugin setup / release:

- `bin/build-app` downloads the pinned x86_64 GitHub release archive, verifies its
  SHA-256, and installs into `~/.local` (or `$PREFIX`). `bin/build-app --source` forces a
  local CMake build. Test without touching the real prefix:
  `XDG_CACHE_HOME=/tmp/cache PREFIX=/tmp/prefix bin/build-app`.
- When cutting a release, bump `version`, `asset`, and `release_sha256` in `bin/build-app`,
  stage `cmake --install build --prefix <stage>/omarchy-plugin-manager-<version>-x86_64`,
  add `README.md` under `share/doc/omarchy-plugin-manager/`, tar the directory, and attach
  it to the matching GitHub release tag (see README "Build and test").

## Architecture

### Shared core (`omarchy-pm-core`)

`CMakeLists.txt` lists the core sources; it links only `Qt6::Core` + `Qt6::Network` (no
GUI/QML types) so the CLI needs no display.

- `src/engine.h` + `src/engine_state.cpp` — `Engine::loadState` merges the official catalog
  (cache/network), local plugins under `~/.config/omarchy/plugins/`, and `omarchy plugin
  list --json` / `omarchy plugin catalog` discovery. Also `catalogList`, `status`,
  `historyList`, `planReenable` (GUI History re-enable planning), origin detection
  (`detectOrigin`), counts, filtering, validated install URLs.
- `src/engine_actions.cpp` — `enable`, `disable`, `deletePlugin`, `backupCreate`,
  `setOrigin`, `clearOrigin`. Actions are gated by `ActionOptions {dryRun, confirmed,
  plannedBackupPath}`; non-dry-run mutations without `confirmed` return
  `confirmation_required`. Origin-aware rules: official disable = disable + uninstall;
  custom disable = disable only and keep files; protected built-ins are never uninstalled;
  delete is custom-only and backup-gated (backup failure blocks deletion, exit 3).
  Mutations hold `LockGuard` (`QLockFile` at `<dataDir>/state.lock`), write JSON atomically
  via `QSaveFile`/`JsonStore`, and append history.
- `src/engine_restore.cpp` — `backupRestore` (archive safety checks, symlink preservation,
  no overwrite of existing targets).
- Supporting modules: `paths.*` (`Config::fromEnvironment`, all `OMARCHY_PM_*` overrides),
  `catalog.*`, `localplugins.*`, `origins.*`, `history.*`, `backup.*` (tar + `xz -9e`
  LZMA2 extreme preferred, `7z` LZMA2 Ultra fallback, `<archive>.meta.json` sidecar,
  verification/list/safe extraction), `commandrunner.*` (`QProcess` argv-only, never a
  shell; logs stdout/stderr/exit code), `lockguard.*`, `jsonstore.*`, `types.h`
  (`ActionResult`, `toEnvelope()`, exit codes `0/2/3/4`).

Default state: `~/.local/share/omarchy-plugin-manager/` (`catalog-cache.json`,
`origins.json`, `history.json`, `state.lock`, `backups/`); plugins live in
`~/.config/omarchy/plugins/`. All paths and external commands are environment-overridable
(see AGENT_GUIDE §11).

### CLI (`omarchy-pm`)

`src/cli_main.cpp` (QCoreApplication) → `src/cli/cli.cpp` (`opm::Cli::run`). The CLI is a
thin front end: argv parsing, confirmation prompts, human formatting, and JSON output; all
state/action logic stays in `Engine`.

- `--json` (also default when stdout is not a TTY) prints one envelope
  `{ok, data, error, warnings}`; exit codes `0` success/idempotent/dry-run, `2`
  usage/missing/confirmation/refusal, `3` backup/archive/abort, `4`
  external/network/I/O/lock.
- Global flags: `--dry-run`, `--yes/-y`, `--no-logs` (strips `data.logs` from successful
  responses, keeps error logs), `--json`, `--help`, `--version`.
- Commands: `catalog list`, `status`, `enable`, `disable`, `delete`/`remove`,
  `origin set|clear`, `history list`, `backup create|restore`, `guide`.
- `guide` locates `AGENT_GUIDE.md` via `OMARCHY_PM_GUIDE`, installed
  `../share/doc/omarchy-plugin-manager/`, `~/.local/share/doc/...`,
  `/usr/share/doc/...`, or the compile-time source dir fallback.

### GUI (`omarchy-plugin-manager`)

`src/main.cpp` loads `qrc:/Main.qml` (via `src/resources.qrc`) with `Backend` and `Theme`
injected as initial properties. `QQuickStyle::setStyle("Basic")` is intentional.

- `src/backend.h/.cpp` — `PluginListModel` (`QAbstractListModel`) plus `Backend`, which runs
  `Engine` calls on worker threads via `QtConcurrent` and exposes filters, counts, logs,
  history, selected plugin, and dialog state as Q_PROPERTY/Q_INVOKABLE to QML. Actions go
  through plan → confirmation dialog → `confirmPending()`; `applySnapshot` pushes state to
  the model on the GUI thread. Noisy read-only scan logs are summarized for the log panel
  while full logs remain in data/CLI.
- `src/theme.h/.cpp` — watches `~/.local/state/omarchy/current/theme/colors.toml` (plus
  `light.mode`/`mode`/`theme.name`/`theme.generation`) with a debounced re-arming
  `QFileSystemWatcher`; derives a contrast-safe palette (surfaces, borders, accent
  foreground, soft ANSI status tints) and light/dark polarity, with a dark fallback.
  `Main.qml` binds `root.theme` from `appTheme.palette`.
- `src/Main.qml` + `src/components/*.qml` — Catalog/History views, details pane, log panel,
  confirmation dialogs, keyboard shortcuts, and custom flat controls (`FlatButton`, `Badge`,
  `PluginRow`, `HistoryRow`, `ActionDialog`, `FlatScrollBar`).
- Visual constraints are deliberate: follow the live Omarchy palette, keep sharp flat
  geometry (1 px borders, zero rounded corners, no gradients/blur/glass/shadows/glow).
  `qmllint` must stay clean and GUI tests fail on any QML warning.

### Omarchy plugin wrapper (repository root)

- `manifest.json` — id `io.github.itsme-lucas.omarchy-plugin-manager`, kind `bar-widget`,
  entry point `BarWidget.qml`, `defaultSection: "right"`.
- `BarWidget.qml` — `BarWidget` + `WidgetButton` puzzle glyph (`󰐱`), forwards panel
  lifecycle (`opened`, `open/close/toggle`, `closeForPopoutSwitch`, `injectPanel`) to a
  `Loader` of `Panel.qml`.
- `Panel.qml` — `Panel` + `KeyboardPanel`/`PanelKeyCatcher`; probes
  `omarchy-plugin-manager` via `sh -c`, reads counts from `omarchy plugin list --json`,
  launches the app, or runs `bin/build-app` through
  `omarchy-launch-floating-terminal-with-presentation` when missing.
- `bin/build-app` — downloads pinned release archive + SHA-256 check and installs into
  `~/.local`; falls back to CMake source build on non-x86_64, `--source`, or download
  failure. Keep `version`/`asset`/`release_sha256` in sync with the GitHub release.
- `preview.png` — required marketplace root preview. Marketplace requirements: one root
  `manifest.json`, root `README.md`, root `LICENSE`, root preview, no symlinks in the plugin
  folder, valid `omarchy plugin validate` and `qmllint` against `$OMARCHY_PATH/shell`, and a
  clean Automated Security Baseline (it scans root README, QML, shell/script files, and
  executable files: avoid download-to-shell, unpinned remote git/cargo execution,
  sudoers/privilege patterns, and package-manager calls). The marketplace listing is bound
  to an exact commit; changing repo files requires revalidation on the submission issue.

### Packaging and CI

`CMakeLists.txt` builds `omarchy-pm-core`, `omarchy-pm`, `omarchy-plugin-manager`,
`opm-core-tests`, `opm-gui-tests`; installs binaries, `.desktop`, icon, `AGENT_GUIDE.md`,
skill payload, and `LICENSE`. `.github/workflows/test.yml` runs `bin/build` and `bin/test`
in an Arch container as a non-root user; dependencies include `qt6-base`,
`qt6-declarative`, `qt6-tools`, and `qt6-svg` (needed at runtime for the SVG app icon).

## Testing conventions

- Tests must never touch the real Omarchy config, plugins, or live shell. They use
  temporary directories via `OMARCHY_PM_DATA_DIR`, `OMARCHY_PM_BACKUP_DIR`,
  `OMARCHY_PM_PLUGINS_DIR`, fake `omarchy`/`omarchy-shell` binaries via
  `OMARCHY_PM_OMARCHY_BIN`/`OMARCHY_PM_SHELL_BIN`, and a local catalog HTTP server in
  `tests/test_cli.py`; `tests/fixture.h` provides shared fixture helpers for Qt tests.
  Do not invoke live `omarchy-shell shell rescanPlugins` from tests.
- `tests/core_tests.cpp` exercises core modules/engine; `tests/gui_tests.cpp` loads the real
  `Main.qml` offscreen and fails on any QML warning, including theme switching; both run
  with `QT_QPA_PLATFORM=offscreen`.
- `tests/test_cli.py` is black-box Python `unittest`; it takes the CLI binary path as its
  first argument and covers JSON envelopes, exit codes, origin rules, backup blocking,
  archive restore, locks, guide, and `--no-logs`.
