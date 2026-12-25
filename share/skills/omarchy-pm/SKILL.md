---
name: omarchy-pm
description: >
  Manage Omarchy shell plugins from the command line with omarchy-pm: discover official and custom/local plugins, inspect state, enable/disable, set origins, create/restore backups, and delete custom plugins safely. Use when asked to list, install, enable, disable, remove, inspect, back up, or restore Omarchy plugins, or to manage plugin state without the desktop GUI.
---

# Omarchy Plugin Manager CLI (`omarchy-pm`)

`omarchy-pm` shares state, history, origin overrides, locks, and backups with the
Omarchy Plugin Manager desktop app. It is on `PATH` (`~/.local/bin/omarchy-pm`) and is
built for agents.

If `omarchy-pm` is not installed yet, add the Omarchy plugin
`io.github.itsme-lucas.omarchy-plugin-manager`:

```bash
omarchy plugin add https://github.com/itsme-lucas/omarchy-plugin-manager.git --enable
```

Then open the puzzle icon's panel and choose **Set up app**. On x86_64 it downloads the
pinned GitHub release archive, verifies its SHA-256, and installs `omarchy-pm` and the
desktop app into `~/.local` without needing build tools or root access (source build
fallback: `bin/build-app --source`). Confirm with `omarchy-pm --version` before running
any command below; existing installs can update the plugin with
`omarchy plugin update io.github.itsme-lucas.omarchy-plugin-manager`.

**Before mutating anything, read the full guide:** run `omarchy-pm guide` (or read
`~/.local/share/doc/omarchy-plugin-manager/AGENT_GUIDE.md`, or `AGENT_GUIDE.md` in the
app repo). `omarchy-pm --help` lists every command and exit code.

## Safety rules (non-negotiable)

1. Plugins execute unsandboxed with user privileges. Enabling one is a security decision:
   show the user the warning when a human is in the loop.
2. Preview every mutation first with `--dry-run --json`. Dry-run never changes plugins,
   history, origins, locks, or backups.
3. Never pass `--yes` to `delete` (or `enable`/`disable`/`backup restore`) without explicit
   user approval. Non-interactive/JSON mode requires `--yes`; without it you get
   `confirmation_required` (exit 2) and nothing changes.
4. `disable` is origin-aware: official plugins are disabled **and uninstalled**; custom/local
   plugins are disabled only and keep their files; protected built-ins are never uninstalled.
5. `delete` works only on custom/local plugins and is backup-gated. If the backup fails,
   deletion is blocked (exit 3) and the plugin stays intact.
6. Never delete or edit plugin files directly; use `omarchy-pm` so history, backups, and
   locks stay consistent.
7. Use `--json` (or piped output, which defaults to JSON) and inspect `ok`, `error.code`,
   and the exit code; never parse human text. Logs are in `data.logs` /
   `error.details.logs`; add `--no-logs` to keep successful JSON compact.

## Core commands

```bash
omarchy-pm catalog list --json                          # all plugins: official + custom
omarchy-pm catalog list --search weather --state not_installed --json
omarchy-pm catalog list --origin custom --json
omarchy-pm status <plugin-id> --no-logs --json          # origin, state, path, version
omarchy-pm enable <plugin-id> --dry-run --json          # plan (no side effects)
omarchy-pm enable <plugin-id> --yes --json              # after user approval
omarchy-pm disable <plugin-id> --dry-run --json
omarchy-pm disable <plugin-id> --yes --json
omarchy-pm delete <plugin-id> --dry-run --json          # backup-gated custom deletion
omarchy-pm delete <plugin-id> --yes --json
omarchy-pm origin set <plugin-id> custom|official --dry-run --json
omarchy-pm origin clear <plugin-id> --dry-run --json
omarchy-pm history list --limit 20 --json
omarchy-pm backup create <plugin-id> --json
omarchy-pm backup restore <archive-path> [--enable] --dry-run --json
omarchy-pm backup restore <archive-path> [--enable] --yes --json
omarchy-pm guide                                        # full AGENT_GUIDE.md
```

## Standard workflow

1. Discover the exact plugin id:
   `omarchy-pm catalog list --search <text> --json` (or `status <id> --json`).
2. Inspect state and origin: `omarchy-pm status <id> --no-logs --json`.
3. Preview: `... --dry-run --json`; show the user the plan, security warning, backup path,
   and deletion paths.
4. After explicit approval: re-run with `--yes --json`.
5. Verify with `status`, `history list --json`, and the returned `logs` / `backupArchive`.

## Output contract

- JSON envelope: `{"ok": bool, "data": ..., "error": null | {"code", "message", "details"}, "warnings": [...]}`.
- Exit codes: `0` success/no-op/dry-run; `2` invalid args, missing plugin, invalid state,
  confirmation required; `3` backup failed/aborted or corrupt archive; `4` external command,
  network, I/O, or lock error.
- Idempotent: enabling an enabled plugin or disabling a disabled plugin is a successful no-op
  with a warning.
- Origin detection: explicit override (`origins.json`) wins; then local/symlink/git info;
  catalog membership marks official; custom otherwise. `status --json` reports `origin`,
  `originReason`, `state`, `protected`.

## Environment overrides (for tests / isolation)

`OMARCHY_PM_DATA_DIR`, `OMARCHY_PM_BACKUP_DIR`, `OMARCHY_PM_PLUGINS_DIR`,
`OMARCHY_PM_OMARCHY_BIN`, `OMARCHY_PM_SHELL_BIN`, `OMARCHY_PM_CATALOG_URL`,
`OMARCHY_PM_LOCK_TIMEOUT_MS`, `OMARCHY_PM_GUIDE`. Always point tests at temporary
directories; never mutate the real `~/.config/omarchy/plugins`.
