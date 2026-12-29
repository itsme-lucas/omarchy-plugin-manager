# AGENT_GUIDE.md — operating Omarchy Plugins from an AI agent

`omarchy-pm` is the agent-facing CLI for **Omarchy Plugin Manager**. It links the same
C++ core library (`omarchy-pm-core`) as the native desktop GUI and reads/writes the same
state store, so an agent never has to scrape UI state. Every command is deterministic and
has a machine-readable JSON mode.

The repository root is also an Omarchy 4.5/4.6+ bar-widget plugin
(`io.github.itsme-lucas.omarchy-plugin-manager`) whose first-run setup installs the app and
CLI from a pinned release; see §10.1.

Read the safety rules first, then use the quick-start recipes. All examples are copy-pasteable.

---

## 1. Safety rules for agents (read before mutating anything)

1. **Plugins execute unsandboxed with your user privileges.** Installing or enabling one can
   run arbitrary code, read files and change the desktop. `enable` always returns a security
   warning; show it to the user if a human is in the loop.
2. **Always preview with `--dry-run --json` first** for `enable`, `disable`, `delete` and
   `backup restore`. Dry-run is side-effect free: no plugin changes, no backups, no history,
   no origin/cache writes, and no lock is taken. (Read-only scans such as
   `omarchy plugin list --json` still run.)
3. **Never pass `--yes` to `delete` without explicit user approval.** `--yes` bypasses the
   interactive confirmation gate; the backup gate still runs first, but the plugin files are
   then removed. In non-interactive/JSON mode `--yes` is required for `enable`, `disable`,
   `delete`, and `backup restore`; without it the CLI returns `confirmation_required` (exit 2)
   and changes nothing.
4. **`disable` is origin-aware and destructive for official plugins.**
   - Official (catalog) plugin → disables **and uninstalls** its files.
   - Custom/local plugin → disables only; user files are kept. Never deleted by `disable`.
   - First-party built-in (`protected: true`) → disables only; system files are never removed.
5. **Explicit `delete` only works on custom/local plugins and is backup-gated.**
   If archive creation or verification fails, deletion is blocked (exit 3) and the plugin
   remains untouched.
6. **Do not invent plugin IDs.** Discover them with `catalog list --json` or copy them from
   `status`/`history list` output. Valid IDs match `^[A-Za-z0-9][A-Za-z0-9._-]*$` and never
   contain `..`.
7. **Inspect `ok`, `error.code` and exit code — never parse human text.** Logs from external
   commands are inside `data.logs` (success) or `error.details.logs` (failure).
8. **In tests or automation, isolate state** with the environment variables in §11. Never
   point test fixtures at the real `~/.config/omarchy/plugins`.

---

## 2. Mental model and state store

```text
catalog (https://plugins.omarchy.org/catalog.json)
        │  cached atomically (TTL 600 s, --refresh forces network)
        ▼
   merged state ──► official catalog entries (installed or not)
        │        └─► local plugins under ~/.config/omarchy/plugins/
        │            + `omarchy plugin list --json` discovery (incl. built-ins)
        ▼
   origin detection → custom | official (+ originReason, protected built-in)
        ▼
   actions (Engine) ── QLockFile ── QProcess (argv only, no shell) ── QSaveFile
        ├─ plugins dir (~/.config/omarchy/plugins/<id>)
        ├─ history.json   (audit trail)
        ├─ origins.json   (explicit origin overrides)
        └─ backups/       (<id>-<UTC>.tar.xz | .7z + .meta.json sidecar)
```

Default state locations:

| Path | Purpose |
|---|---|
| `~/.local/share/omarchy-plugin-manager/catalog-cache.json` | Raw official catalog cache |
| `~/.local/share/omarchy-plugin-manager/origins.json` | Explicit origin overrides (`origin set/clear`) |
| `~/.local/share/omarchy-plugin-manager/history.json` | Persistent action history, newest first |
| `~/.local/share/omarchy-plugin-manager/state.lock` | Cross-process `QLockFile` (created while mutating) |
| `~/.local/share/omarchy-plugin-manager/backups/` | Backup archives + `<archive>.meta.json` sidecars |
| `~/.config/omarchy/plugins/` | User plugins (directories, git clones, symlinks) |
| `/usr/share/omarchy/shell/plugins/` | First-party Omarchy built-ins (read-only/protected) |

Source data used for merging:

- `omarchy plugin list --json` — discovered IDs, enabled/active, kinds, `canDisable`,
  `firstParty`, `clonedFrom`.
- `omarchy plugin catalog` — manifest paths used for discovered built-ins outside the user
  plugins dir.
- `<pluginsDir>/<id>/manifest.json` — installed `name`, `version`, `description`, author, etc.
- `<pluginsDir>/<id>/.git` remote (`git remote get-url origin`) and symlink status.
- Official catalog `plugins[]` — `id, name, description, author, version, repo, category,
  tags, kind, status, sourceType, installAvailable, installCommand, license, stars, …`.

---

## 3. Output modes and JSON envelope

- `--json` forces machine-readable output. **When stdout is not a TTY, JSON is the default**
  even without `--json` (so subprocess/agent calls always get parseable output).
- In JSON mode, stdout contains **exactly one JSON document** and nothing else. Human messages
  and interactive prompts go to stderr only in non-JSON TTY mode.
- In a TTY without `--json`, output is a compact human table/text; errors go to stderr.
- `--help` / `-h` and `--version` / `-V` print text and exit 0. `--json --version` returns a
  JSON envelope with `{name, version}`.
- `--no-logs` removes `data.logs` from successful responses (errors still include
  `error.details.logs`). Use it for compact agent context: `status <id> --no-logs --json`
  drops from ~59 KB to ~3 KB because read-only scans (`omarchy plugin list`,
  `omarchy plugin catalog`) are no longer echoed.
- `omarchy-pm guide` prints this file; `omarchy-pm guide --json` returns
  `{path, content}`. The guide is installed at
  `~/.local/share/doc/omarchy-plugin-manager/AGENT_GUIDE.md` and can be overridden with
  `OMARCHY_PM_GUIDE`.
- **Shared agent skill:** installs to
  `~/.local/share/omarchy-plugin-manager/skills/omarchy-pm/SKILL.md`. Symlink or copy it to
  `~/.agents/skills/omarchy-pm` (and your harness skill directory, e.g. `~/.claude/skills`
  or `~/.codex/skills`) to make it auto-discoverable. It gives agents a short operating
  checklist and points to `omarchy-pm guide` for the full reference.

### 3.1 Envelope (always has all four keys)

Success:

```json
{
  "ok": true,
  "data": { "...": "command-specific object" },
  "error": null,
  "warnings": []
}
```

Failure:

```json
{
  "ok": false,
  "data": null,
  "error": {
    "code": "plugin_not_found",
    "message": "plugin 'foo.bar' was not found in the catalog or locally",
    "details": {}
  },
  "warnings": []
}
```

- `warnings` is always an array of strings; warnings may have a stable prefix such as
  `already_enabled: ...`, `not_installed: ...`, `catalog_refresh_failed: ...`,
  `history_write_failed: ...`, `rescan_failed: ...`. Enable/delete warnings include the plain
  prose security warning.
- `error.code` is a stable snake_case identifier. `error.message` is human-readable.
  `error.details` is an object; it carries `logs`, planned fields (`steps`, `backupArchive`,
  `deleteCommand`, …) and any failure context.

### 3.2 Exit codes

| Code | Meaning | Examples |
|---|---|---|
| `0` | Success, idempotent no-op, or dry-run | `catalog list`, `enable --yes`, `disable --dry-run`, `delete --dry-run` |
| `2` | Invalid arguments / usage / missing plugin / invalid state / refusal / confirmation required | `plugin_not_found`, `invalid_argument`, `invalid_plugin_id`, `confirmation_required`, `official_plugin`, `protected_plugin`, `custom_not_installed`, `target_exists`, `archive_not_found`, `unsafe_archive`, `install_unavailable` |
| `3` | Backup failed or aborted; corrupt archive/sidecar | `backup_failed`, `corrupt_archive`, interactive delete/restore declined (`aborted`) |
| `4` | External command, network, I/O, or lock error | `catalog_unavailable`, `lock_busy`, `install_failed`, `enable_failed`, `disable_failed`, `uninstall_failed`, `delete_failed`, `restore_failed`, `external_tool_unavailable`, `origins_invalid`, `io_error` |

Other error codes you may see: `invalid_origin`, `plugin_not_installed`, `plugin_path_mismatch`,
`unsupported_archive`, `invalid_archive_name`, `archive_metadata_mismatch`,
`uninstall_verification_failed`, `enable_failed`, `no_backup_available` (GUI History helper).
CLI-only usage errors use `unknown_option`, `missing_option_value`, `invalid_arguments`, and
interactive decline uses `aborted`.

### 3.3 Command logs

Every external command is executed through `QProcess` with an argument list (never a shell)
and logged:

```json
{
  "step": "enable",
  "command": "omarchy plugin enable acme.weather",
  "argv": ["omarchy", "plugin", "enable", "acme.weather"],
  "exitCode": 0,
  "stdout": "Enabled acme.weather\n",
  "stderr": "",
  "started": true
}
```

`command` and `argv` are logged for display/debugging; `error` is present when the process
could not start. `step` names include `list_plugins`, `catalog_lookup`, `install`, `enable`,
`disable`, `remove`, `backup_tar`, `backup_xz`, `verify_tar`, `backup_7z`, `verify_7z`,
`disable` (delete step), `delete_local`, `rescan`, `inspect_archive`, `restore_extract`, etc.

---

## 4. Command reference (copy-pasteable)

All commands accept `--json`; it may appear in any position. Flags shown with `<value>` can
also be written `--flag=value`.

### 4.1 Version, help and guide

```bash
omarchy-pm --version
omarchy-pm --help
omarchy-pm --json --version
omarchy-pm guide
omarchy-pm guide --json
```

### 4.2 `catalog list`

Merged official catalog + local plugins, with search and filters.

```bash
omarchy-pm catalog list --json
omarchy-pm catalog list --refresh --json
omarchy-pm catalog list --search "weather" --json
omarchy-pm catalog list --origin official --state not_installed --limit 25 --offset 0 --json
omarchy-pm catalog list --origin custom --json
omarchy-pm catalog list --state enabled --json
```

Options: `--refresh`, `--search TEXT` (case-insensitive; whitespace separates AND-ed terms),
`--origin official|custom`, `--state enabled|disabled|not_installed|installed|custom`,
`--limit N` (`0` = all, **default 0 = all**), `--offset N` (default 0).

`data`:

```json
{
  "items": [ /* PluginRecord — see §5 */ ],
  "total": 6076,
  "returned": 6076,
  "limit": 0,
  "offset": 0,
  "counts": {
    "total": 6086, "official": 6076, "custom": 10, "installed": 67,
    "enabled": 39, "disabled": 28, "notInstalled": 6019, "builtin": 45, "customLocal": 10
  },
  "catalog": {
    "generatedAt": "2026-12-21T16:11:16.082Z", "stateSchemaVersion": 2, "mode": "production",
    "catalogWarnings": [], "source": "cache", "fetchedAt": "2026-12-21T16:26:14.000Z",
    "cachePath": "/home/omarchy/.local/share/omarchy-plugin-manager/catalog-cache.json"
  },
  "logs": [ /* read-only scans, e.g. omarchy plugin list */ ]
}
```

Notes:

- `counts` are computed over the full merged state before filters; `total` is after filters.
- `catalog.source` is `network`, `cache`, or `none`. A network refresh failure with a usable
  cache returns success plus warning `catalog_refresh_failed: ...`. No cache + network failure
  is `catalog_unavailable`, exit 4.
- Filter `installed` = `installed == true`; `custom` = `origin == "custom"`.
- Unknown filter values fail with `invalid_argument` (exit 2).
- `--dry-run` on `catalog list` avoids writing the catalog cache.

### 4.3 `status`

```bash
omarchy-pm status acme.weather --json
omarchy-pm status com.example.custom --json
```

`data` is the merged `PluginRecord` (§5) plus `catalog` metadata and `logs`. Missing plugin →
`plugin_not_found`, exit 2. Status tolerates network failure by warning and using cache/local
data.

### 4.4 `enable`

```bash
omarchy-pm enable com.example.custom --dry-run --json
omarchy-pm enable com.example.custom --yes --json
omarchy-pm enable acme.weather --yes --json        # official, not installed: installs then enables
```

Behavior:

| Origin / state | Action | History |
|---|---|---|
| Official, not installed | Confirm → `omarchy plugin add <validated installUrl> --yes` then `omarchy plugin enable <id>` | `installed` (success) + `enabled` (success), or `failed` on error |
| Official, installed (enabled or disabled) | Confirm → `omarchy plugin enable <id>` | `enabled` |
| Custom/local, installed | Confirm → `omarchy plugin enable <id>`; **never web-installs** | `enabled` |
| Custom/local, not installed | Error `custom_not_installed` (exit 2) | none |
| Built-in, known | Confirm → `omarchy plugin enable <id>` | `enabled` |
| Already enabled | Idempotent success, `changed:false`, warning `already_enabled: ...`, no confirmation, no history | none |

- Install URL is derived only from the catalog entry's `installCommand` / `repo`, validated to
  be a safe git URL that matches the catalog repo. Arbitrary shell text is never executed.
- `--dry-run` data includes `action:"enable"`, `mode` (`install_and_enable_official`,
  `enable_official_installed`, `enable_custom_local`, `enable_builtin`), `steps:[{step,
  command, argv}]`, `securityWarning`, `confirmationMessage`, `version`, `origin`,
  `originReason`, `installed`, `enabled`, `logs`.
- Success data adds `changed:true`, `idempotent:false`, `installedNow`, `installed:true`,
  `enabled:true`, `state:"enabled"`, `logs`.
- Failures: `install_failed` (install step failed; `installed` failed history), `enable_failed`
  (install may have succeeded; `installed` success + `enabled` failed history), both exit 4.

### 4.5 `disable`

```bash
omarchy-pm disable com.example.custom --dry-run --json
omarchy-pm disable com.example.custom --yes --json
omarchy-pm disable org.demo.installed --yes --json    # official: disable AND uninstall
```

Behavior:

| Origin / state | Action | History action |
|---|---|---|
| Official (catalog, non-built-in), installed | If enabled, `omarchy plugin disable <id>`; then `omarchy plugin remove <id> --yes`; verifies the plugin path is gone | `disabled_and_uninstalled` |
| Official, not installed | Idempotent success `changed:false`, warning `not_installed: ...`, no confirmation, no history | none |
| Custom/local, enabled | **Only** `omarchy plugin disable <id>`; files/symlinks kept (`keepsFiles:true`) | `disabled_local` |
| Custom/local, disabled | Idempotent success `changed:false`, warning `already_disabled: ...`, no history | none |
| Built-in protected, enabled | Confirm → `omarchy plugin disable <id>`; system files never removed | `disabled_builtin` |
| Built-in protected, disabled | Idempotent success, no history | none |

- Official removal is verified by checking that the plugin path no longer exists. Failures:
  `disable_failed`, `uninstall_failed`, `uninstall_verification_failed` (exit 4).
- Plan data: `action:"disable"`, `mode` (`disable_and_uninstall_official`,
  `disable_custom_local`, `disable_builtin`), `path`, `uninstalls`, `keepsFiles`, `steps`,
  `confirmationMessage`. Dry-run includes `dryRun:true`, `changed:false`.
- Success data adds `changed:true`, `idempotent:false`, resulting `installed`/`enabled`/`state`,
  `filesKept` or `removed:true`/`verifiedGone:true`, `logs`.

### 4.6 `delete` (backup-gated custom deletion; alias `remove`)

```bash
omarchy-pm delete com.example.custom --dry-run --json
omarchy-pm delete com.example.custom --yes --json
omarchy-pm backup restore ~/.local/share/omarchy-plugin-manager/backups/com.example.custom-20261221T170126Z.tar.xz --dry-run --json
```

- Only custom/local **installed** plugins may be deleted. Unknown → `plugin_not_found`;
  official → `official_plugin`; built-in → `protected_plugin`; not installed →
  `plugin_not_installed`; path not directly `<pluginsDir>/<id>` → `plugin_path_mismatch`.
  All are exit 2 with no history and no changes.
- **Backup gate (always runs before deletion):**
  - Preferred: `.tar.xz` using LZMA2 extreme preset: `tar -cf <tmp>/plugin.tar -C <pluginsDir>
    -- <id>` then `xz -9e -k -f <tmp>/plugin.tar` (ratio over speed, single-threaded).
  - Fallback when `xz`/`tar` is unavailable or fails: `.7z` with LZMA2 Ultra:
    `7z a -t7z -m0=lzma2 -mx=9 -snl -bd -y <tmp>/plugin.7z <id>` run in `<pluginsDir>`.
  - If neither works → `backup_failed`, **exit 3**, plugin not disabled/deleted, failed history
    event `backed_up_and_deleted` recorded.
  - Archive is verified: exists, non-empty, and listable (`tar -tJf` / `7z l`), then renamed
    atomically into `~/.local/share/omarchy-plugin-manager/backups/` as
    `<plugin-id>-<UTC yyyyMMddTHHmmssZ>.tar.xz` (or `.7z`; collisions get `-2`, `-3`, …).
  - A JSON sidecar `<archive>.meta.json` stores `pluginId, pluginName, origin, version,
    originalPath, isSymlink, symlinkTarget, createdAt, format`.
  - **Symlinks are never dereferenced**: tar archives the link itself; 7z uses `-snl`; the
    sidecar records the link target (and 7z restore repairs a stripped absolute target from
    the sidecar). Deleting a symlink plugin unlinks only the symlink; the external target is
    never touched.
- **Confirmation gate:** interactive TTY prints `confirmationMessage` (backup path, backup
  format, exact deletion command/paths, irreversibility and security warnings) and asks
  `Proceed? [y/N]`. Declining returns `aborted` exit 3 with no backup and no deletion.
  Non-interactive/JSON without `--yes` returns `confirmation_required` exit 2 with the plan in
  `error.details` and changes nothing.
- **Execution after verified backup:** if enabled, `omarchy plugin disable <id>`; then remove
  the directory recursively or unlink the symlink (safe path validation/`QDir`/`QFile`, never
  follows a symlink target); optional non-fatal `omarchy-shell shell rescanPlugins`. History
  `backed_up_and_deleted`, origin `custom`, `backupArchive` set, status `success`/`failed`.
- Plan/dry-run data: `action:"delete"`, `mode:"backup_then_delete"`, `pluginId, pluginName,
  origin, originReason, version, installed, enabled, targetPath, isSymlink, symlinkTarget,
  deleteCommand` (`rm -rf -- '<path>'` for directories, `rm -f -- '<path>'` for symlinks),
  `backupArchive` (planned path), `sidecarPath, format` (`tar.xz`/`7z`), `backupFormat,
  toolsAvailable, steps, securityWarning, irreversibilityWarning, confirmationMessage, logs`.
  In dry-run `backupArchive` is only a planned name; nothing is created.
- Success data adds `dryRun:false, changed:true, idempotent:false, archiveCreated:true,
  deleted:true, pluginDeleted:true, installed:false, enabled:false, state:"not_installed",
  backupArchive, sidecarPath, format, logs`.
- Failure after backup: `disable_failed` (backup kept, plugin not deleted, history failed with
  `backupArchive`), `delete_failed` (backup kept, history failed with `backupArchive`), exit 4.

### 4.7 `origin set` / `origin clear`

```bash
omarchy-pm origin set my-hover-bar custom --json
omarchy-pm origin set acme.weather official --dry-run --json
omarchy-pm origin clear my-hover-bar --json
```

- `origin set <plugin> <custom|official>` atomically writes an override to `origins.json` under
  the state lock. The plugin must be known in the catalog or locally; an unknown ID →
  `plugin_not_found` (exit 2), an invalid ID → `invalid_plugin_id` (exit 2).
- `--dry-run` shows the decision (`data.dryRun:true`) without writing.
- Protected built-ins accept the call but remain `official`/`builtin` with warning
  `builtin_protected: ...`; overrides never weaken their protection.
- `data` for set: `action:"origin_set", dryRun, pluginId, pluginName, found, builtin, origin
  (requested), override (stored), previousOverride (string|null), changed/overrideChanged,
  overrideStored, detectedOrigin, detectedOriginReason, previousEffectiveOrigin,
  previousEffectiveOriginReason, effectiveOrigin, effectiveOriginReason`.
- `origin clear` removes the override (`action:"origin_clear"`, `override:null`,
  `changed:true` if one existed); no override → success `changed:false`, warning
  `no_override: ...`. Dry-run reports `changed` without writing.
- Corrupt `origins.json` → `origins_invalid`, exit 4. Origin changes are **not** written to
  plugin history.

### 4.8 `history list`

```bash
omarchy-pm history list --json
omarchy-pm history list --limit 20 --json
```

`data`: `{events:[HistoryEvent...], total, returned, limit}` — newest first. `limit 0` = all
(default 0). Each event is described in §7.

### 4.9 `backup create`

```bash
omarchy-pm backup create com.example.custom --dry-run --json
omarchy-pm backup create com.example.custom --json
```

- Makes the same verified archive as the delete gate without deleting anything. **No
  confirmation gate** (non-destructive); `--yes` is accepted but unnecessary.
- Missing plugin → `plugin_not_found`; built-in → `protected_plugin`; not installed →
  `plugin_not_installed`; backup/tool failure → `backup_failed`, exit 3.
- Success data: plan fields + `backupArchive, archivePath, sidecarPath, format, metadata,
  changed:true, archiveCreated:true, logs`. Records history action `backed_up`.
- Dry-run returns the plan (`action:"backup_create"`, `backupArchive` planned path, `format`,
  `sidecarPath`, `targetPath`) without creating files.

### 4.10 `backup restore`

```bash
omarchy-pm backup restore ~/.local/share/omarchy-plugin-manager/backups/com.example.custom-20261221T170126Z.tar.xz --dry-run --json
omarchy-pm backup restore ~/.local/share/omarchy-plugin-manager/backups/com.example.custom-20261221T170126Z.tar.xz --yes --json
omarchy-pm backup restore com.example.custom-20261221T170126Z.tar.xz --yes --enable --json
```

- `<archive>` may be a path or a bare filename (looked up in the backups dir). Supported
  extensions: `.tar.xz`, `.7z`.
- Validation:
  - Missing/not a file → `archive_not_found` exit 2; unsupported extension →
    `unsupported_archive` exit 2.
  - Zero-byte, corrupt/unreadable, invalid sidecar → `corrupt_archive` exit 3.
  - Sidecar plugin ID disagrees with filename → `archive_metadata_mismatch` exit 2.
  - Cannot derive a valid plugin ID from sidecar or `<id>-<UTC>` filename →
    `invalid_archive_name` exit 2.
  - Absolute/traversal/empty/wrong-folder entries → `unsafe_archive` exit 2. Only regular
    files, directories, and a single top-level symlink named exactly `<id>` are allowed;
    nested symlinks/hardlinks/special files are refused (so a directory backup that contains
    symlinks cannot be restored with this version).
  - Existing `<pluginsDir>/<id>` → `target_exists` exit 2 (restore never overwrites; this is
    checked even in `--dry-run`).
- Confirmation: dry-run needs none; non-dry-run needs `--yes` / TTY confirmation;
  interactive decline → `aborted` exit 3.
- Execution: extracts to `<pluginsDir>/.omarchy-pm-restore-<uuid>/`, verifies the single top
  entry, moves it into place, optionally rescans, records history action `restored`
  (origin from sidecar, version from restored manifest/sidecar). With `--enable` it then runs
  the normal enable path and records `enabled` (or `enable_failed` exit 4; plugin stays
  restored and disabled, `details.archiveRestored:true`).
- Success data: plan fields + `restored:true`, `archiveRestored:true`, `installed:true`,
  `enabled`, `state` (`enabled` or `disabled`), `pluginName`, `version`, `logs`.

---

## 5. PluginRecord schema and origin detection

`catalog list` items and `status` data contain:

```json
{
  "id": "io.github.maajix.spotlight",
  "name": "Spotlight",
  "description": "Raycast-style command palette …",
  "version": "1.1.2",
  "catalogVersion": "1.7.21",
  "author": "Max Randhahn",
  "repo": "https://github.com/maajix/omarchy-spotlight",
  "kind": "Overlay",
  "kinds": ["overlay", "menu"],
  "category": "Productivity",
  "origin": "official",
  "originReason": "remote_match",
  "installed": true,
  "enabled": true,
  "active": false,
  "state": "enabled",
  "local": true,
  "path": "/home/omarchy/.config/omarchy/plugins/io.github.maajix.spotlight",
  "isSymlink": false,
  "symlinkTarget": "",
  "gitRemote": "https://github.com/maajix/omarchy-spotlight.git",
  "builtin": false,
  "protected": false,
  "canDisable": true,
  "installAvailable": true,
  "installCommand": "omarchy plugin add https://github.com/maajix/omarchy-spotlight.git --enable",
  "installUrl": "https://github.com/maajix/omarchy-spotlight.git",
  "stars": 123,
  "updatedAt": "",
  "catalogListed": true,
  "sourceType": "community",
  "manifestPath": "/home/omarchy/.config/omarchy/plugins/io.github.maajix.spotlight/manifest.json",
  "tags": ["launcher"],
  "license": "MIT",
  "discovered": true,
  "clonedFrom": ""
}
```

- `version` = installed manifest version when installed, otherwise catalog version.
- `state`: `"enabled"` when enabled; `"disabled"` when installed but not enabled;
  `"not_installed"` when not installed (catalog-only).
- `local`: installed directly under the user plugins directory. `protected` is true only for
  first-party built-ins; `builtin` marks them as well.
- `catalogListed`: present in the official catalog.
- `canDisable`: from `omarchy plugin list --json` for discovered plugins (bar plugins report
  `false` in the native plugin system).

### 5.1 Origin detection rules (precedence order)

1. **Protected first-party built-in** (`builtin`/`firstParty`, source under
   `/usr/share/omarchy/shell/plugins`, catalog `sourceType: "builtin"`): always
   `origin: "official"`, `originReason: "builtin"`, `protected: true`. Explicit overrides
   never apply.
2. **Explicit override** from `origin set` (`origins.json`): `origin` = override,
   `originReason: "explicit_override"`. This wins over detected-origin rules below.
3. **Local plugin not in the official catalog**: `origin: "custom"`,
   `originReason: "not_in_catalog"`.
4. **Catalog-listed local plugin with modified/unmanaged local layout** → `custom`:
   - path under `<pluginsDir>` is a symlink → `originReason: "symlink"` (when the plugin is
     catalog-listed; non-catalog symlinks report `not_in_catalog` but are still custom);
   - `.git` remote differs from the catalog `repo` → `originReason: "remote_mismatch"`;
   - installed directory has no `.git` → `originReason: "unmanaged_local"`.
5. **Catalog-listed local git clone whose remote matches catalog repo** (normalized: scheme,
   `.git`, trailing `/`, `git@host:owner/repo` vs `https://…`, case-insensitive) →
   `origin: "official"`, `originReason: "remote_match"`.
6. **Catalog-listed but not installed** → `origin: "official"`,
   `originReason: "catalog_listed"`.

Observed examples on a default Omarchy setup (for intuition; always trust current `status`):

| Local plugin | Why it is what it is |
|---|---|
| `my-hover-bar` (no catalog entry) | custom, `not_in_catalog` |
| `bo.omacast`, `macos.dock` (symlinks into external dev/marketplace paths) | custom (symlink; not in catalog) |
| `io.github.omamenu` (git remote not in catalog) | custom, `not_in_catalog` (or `remote_mismatch` if its ID were listed) |
| `io.github.maajix.spotlight`, `hello-lock` (git clones matching catalog repos) | official, `remote_match` |
| A catalog plugin you have not installed | official, `catalog_listed`, `not_installed` |
| `omarchy.*` shell built-ins | official, `builtin`, `protected` |

Use `origin set <id> custom|official` to override detection deliberately; use
`origin clear <id>` to return to detected rules.

---

## 6. Action semantics summary

### Enable / disable / delete matrix

| Origin | `enable` (not installed) | `enable` (installed) | `disable` | `delete` |
|---|---|---|---|---|
| **Official (web catalog)** | Install via `omarchy plugin add <url> --yes`, then `omarchy plugin enable <id>` | `omarchy plugin enable <id>` | `omarchy plugin disable <id>` (if enabled) **then** `omarchy plugin remove <id> --yes`; verify path gone | Refused (`official_plugin`, exit 2) |
| **Custom / local** | Refused (`custom_not_installed`, exit 2) — never web-installs | `omarchy plugin enable <id>` | **Only** `omarchy plugin disable <id>`; files kept | Backup gate → disable if enabled → delete local path/symlink |
| **Protected built-in** | `omarchy plugin enable <id>` | `omarchy plugin enable <id>` | Only `omarchy plugin disable <id>`; system files kept | Refused (`protected_plugin`, exit 2) |

### Idempotency

| Operation | State | Result |
|---|---|---|
| `enable` | already enabled | `ok:true`, `changed:false`, `idempotent:true`, warning `already_enabled: ...`, exit 0, no confirmation, no history |
| `disable` custom/built-in | already disabled | `ok:true`, `changed:false`, `idempotent:true`, warning `already_disabled: ...`, exit 0, no history |
| `disable` official | not installed | `ok:true`, `changed:false`, `idempotent:true`, warning `not_installed: ...`, exit 0, no history |
| `origin set` | same override already stored | `ok:true`, `changed:false`, warning `override_unchanged: ...`, no write |
| `origin clear` | no override stored | `ok:true`, `changed:false`, warning `no_override: ...`, no write |
| `delete` / `backup restore` | plugin/archive missing | failure exit 2 (`plugin_not_found` / `plugin_not_installed` / `archive_not_found`); never treated as success |

Retries after a failure are safe: actions re-read current state under the lock, so re-running
after an interrupted install/disable/delete re-evaluates the actual state (for example,
`enable` after a successful install but failed enable only runs the enable step).

---

## 7. History schema

`~/.local/share/omarchy-plugin-manager/history.json` is written atomically under the state
lock and shared by CLI and GUI:

```json
{
  "schemaVersion": 1,
  "events": [
    {
      "id": "evt-3f0c8a5d-6f6e-4e0b-9e5d-2c9b8f0a1b2c",
      "pluginId": "com.example.custom",
      "pluginName": "Custom Local",
      "origin": "custom",
      "action": "backed_up_and_deleted",
      "backupArchive": "/home/omarchy/.local/share/omarchy-plugin-manager/backups/com.example.custom-20261221T170126Z.tar.xz",
      "timestamp": "2026-12-21T17:01:26.512Z",
      "version": "1.0.0",
      "status": "success",
      "error": null,
      "detail": "Backed up '…/plugins/com.example.custom' to … and deleted the plugin directory",
      "logs": [ /* CommandLog entries captured up to completion */ ]
    }
  ]
}
```

- Events are stored newest first (`history list` returns them in that order).
- Fields always present: `id`, `pluginId`, `pluginName`, `origin` (`custom`|`official`),
  `action`, `backupArchive` (string or `null`), `timestamp` (ISO-8601 UTC with milliseconds),
  `version` (string or `null`), `status` (`success`|`failed`), `error` (string or `null`).
  `detail` and `logs` may be present.
- `action` values:
  - `installed` — official plugin installed via `omarchy plugin add`
  - `enabled` — plugin enabled (including after restore with `--enable`)
  - `disabled_and_uninstalled` — official plugin disabled and removed
  - `disabled_local` — custom/local plugin disabled; files kept
  - `disabled_builtin` — protected built-in disabled; system files kept (extension)
  - `backed_up_and_deleted` — custom delete attempt (success means backup verified and plugin
    deleted; failed means backup or deletion failed — check `backupArchive`, which may be
    `null` if backup failed, and `error`)
  - `backed_up` — standalone `backup create` (success/failed) (extension)
  - `restored` — backup archive restored
- If writing history itself fails, the primary action result stays as it is and adds a warning
  `history_write_failed: ...`; the action's logs and exit code still report the truth.

---

## 8. Concurrency, locking and atomic writes

- All mutating operations (`enable`, `disable`, `delete`, `backup create`, `backup restore`,
  `origin set`, `origin clear`) acquire an exclusive cross-process `QLockFile` at
  `~/.local/share/omarchy-plugin-manager/state.lock` **before** reading state and hold it
  through any history/origin writes and the external commands. GUI and CLI share the same
  lock, so simultaneous calls serialize instead of corrupting state.
- If the lock cannot be acquired within `OMARCHY_PM_LOCK_TIMEOUT_MS` (default `15000` ms), the
  command fails with `lock_busy` and exit 4, changing nothing. Agents should treat this as
  retryable: wait a few seconds (or for the other action/history event to finish), inspect
  `status`/`history list`, then retry idempotently.
- `--dry-run` does **not** take the lock and does not write anything.
- `history.json`, `origins.json`, the catalog cache, and backup sidecars are written with
  `QSaveFile` and `setDirectWriteFallback(false)` (atomic temp-file + rename, no in-place
  truncation); archives are written to a temp directory, verified, then renamed into place.
- External commands always use `QProcess` with an argument list; no shell interpolation of
  plugin IDs or paths. Plugin IDs and paths are validated before use.

---

## 9. Safe agent workflows

### 9.1 Discover, inspect, preview, act

```bash
# 1. Find a plugin
omarchy-pm catalog list --search "spotlight" --limit 10 --json

# 2. Inspect its merged state and origin
omarchy-pm status io.github.maajix.spotlight --json

# 3. Preview exactly which commands will run (no side effects)
omarchy-pm enable io.github.maajix.spotlight --dry-run --json

# 4. After the user approves the plan and the security warning:
omarchy-pm enable io.github.maajix.spotlight --yes --json

# 5. Verify and inspect history/logs
omarchy-pm status io.github.maajix.spotlight --json
omarchy-pm history list --limit 10 --json
```

### 9.2 Safe custom-plugin cleanup

```bash
omarchy-pm status com.example.custom --json
omarchy-pm delete com.example.custom --dry-run --json   # inspect backupArchive + deleteCommand + warnings
# Require explicit human approval before --yes:
omarchy-pm delete com.example.custom --yes --json
# If exit 3 / backup_failed: plugin was NOT deleted; read error.details.logs.
# Restore from the reported backupArchive if needed:
omarchy-pm backup restore <archive> --dry-run --json
omarchy-pm backup restore <archive> --yes --json
```

### 9.3 Disabling without losing code

```bash
# Custom plugin: only disables; files stay in ~/.config/omarchy/plugins/<id>
omarchy-pm disable com.example.custom --dry-run --json
omarchy-pm disable com.example.custom --yes --json

# Official plugin: intentionally uninstalls its files after disabling; re-enable later
# reinstalls from the catalog.
omarchy-pm disable org.demo.installed --dry-run --json
omarchy-pm disable org.demo.installed --yes --json
```

### 9.4 Interactive vs non-interactive

- Non-interactive/JSON: always pass `--yes` for `enable`, `disable`, `delete`,
  `backup restore` once the plan is approved. Without `--yes`, expect exit 2
  `confirmation_required` and no changes. `backup create` and `origin set/clear` do not need
  `--yes`.
- On an interactive TTY without `--json`: the CLI prints warnings/confirmation message and
  prompts `Proceed? [y/N]`; answering anything other than `y`/`yes` aborts with exit 3
  (`aborted`) for delete/restore and exit 2 for enable/disable. Nothing is changed on abort.

---

## 10. GUI overview (same core and state)

### 10.1 Installing the Omarchy plugin, app and CLI

The repository root is a marketplace-ready Omarchy 4.5 / 4.6+ `bar-widget` plugin:

```bash
omarchy plugin add https://github.com/itsme-lucas/omarchy-plugin-manager.git --enable
omarchy plugin update io.github.itsme-lucas.omarchy-plugin-manager   # later updates
```

Click the puzzle icon in the bar to open its panel. It shows live installed/enabled
plugin counts from `omarchy plugin list --json`, and offers:

- **Open Plugin Manager** when `omarchy-plugin-manager` is installed (or right-click the
  bar icon).
- **Set up app** when it is missing. This opens a floating terminal running the plugin's
  `bin/build-app`: on x86_64 it downloads the pinned GitHub release archive
  (`omarchy-plugin-manager-1.0.0-x86_64.tar.gz`), verifies its SHA-256, and installs
  `omarchy-plugin-manager`, `omarchy-pm`, the `.desktop` entry, icon, guide, README,
  LICENSE and skill payload into `~/.local`. No build tools or root access are needed.
- **Check again** to re-probe the app/CLI and plugin counts.

On other architectures, with `bin/build-app --source`, or when the download fails, setup
falls back to a local CMake build. That needs Qt 6.5+ development packages (Core, Gui,
Network, Qml, Quick, QuickControls2, Concurrent, Test), the Qt 6 SVG image format plugin
(`qt6-svg`), CMake 3.21+, a C++17 compiler, and `tar` plus `xz` (or `7z`) for backups.
Everything still installs into `~/.local` and `~/.cache` with no root access. Manual
build from a checkout: `bin/build`, `bin/test`, `cmake --install build --prefix ~/.local`.

Remove the plugin with `omarchy plugin remove io.github.itsme-lucas.omarchy-plugin-manager`.
To remove the app/CLI as well, delete the installed binaries, desktop entry, icon, docs,
and state directories listed in `README.md` (back up any archives under
`~/.local/share/omarchy-plugin-manager/backups/` first).

`omarchy-plugin-manager` is a standalone native Qt Quick desktop window (launched from the
app launcher or `omarchy-plugin-manager`). It shares `omarchy-pm-core`, `history.json`,
`origins.json`, the catalog cache, backups and `state.lock` with the CLI.

- **Catalog view:** search, origin filters (All / Official (Web) / Custom (Local)), state
  filters (All / Enabled / Disabled / Not Installed / Custom Local), counts, Refresh, and a
  virtualized list of the merged catalog plus local plugins with origin/state badges and
  contextual Enable / Disable / Delete / Details actions.
- **History view:** newest-first history with origin/action/status/version/backup path,
  buttons to open or locate backup archives, and a one-click re-enable/use-again action
  (official plugins reinstall from catalog; custom plugins restore the newest backup before
  enabling when needed).
- **Confirmation dialogs:** enable shows the unsandboxed-code security warning; disable
  explains origin-specific behavior (official = disable + uninstall, custom = disable only,
  files kept); delete shows the backup archive path, backup format, exact deletion path and
  deletion command, and states that deletion is blocked if backup fails.
- **Logs/errors panel:** shows stdout/stderr/exit codes from every external step.
- Visual design follows the active Omarchy theme live (colors from
  `~/.local/state/omarchy/current/theme/colors.toml`, light/dark polarity from `mode` or
  `light.mode`, with derived surfaces, borders, accents and readable status tints), while
  keeping sharp geometry: 1 px crisp borders, zero rounded corners, no gradients, blur,
  glass or glow effects. A built-in dark fallback palette is used when no Omarchy theme
  file is present.

Manual GUI/visual verification commands are in `README.md`.

---

## 11. Environment overrides

Useful for testing, sandboxing, or non-default installs:

| Variable | Default | Meaning |
|---|---|---|
| `OMARCHY_PM_DATA_DIR` | `~/.local/share/omarchy-plugin-manager` | State directory (cache, history, origins, lock, default backups) |
| `OMARCHY_PM_BACKUP_DIR` | `<dataDir>/backups` | Backup archive directory |
| `OMARCHY_PM_PLUGINS_DIR` | `~/.config/omarchy/plugins` | User plugins directory |
| `OMARCHY_PM_CATALOG_URL` | `https://plugins.omarchy.org/catalog.json` | Catalog URL (`http(s)://`, `file://`, or a plain path) |
| `OMARCHY_PM_OMARCHY_BIN` | `omarchy` | Omarchy CLI binary used for plugin commands |
| `OMARCHY_PM_SHELL_BIN` | `omarchy-shell` | Shell binary used for optional rescans |
| `OMARCHY_PM_LOCK_TIMEOUT_MS` | `15000` | Lock acquisition timeout (ms) |
| `OMARCHY_PM_CATALOG_TTL_SEC` | `600` | Catalog cache freshness window (seconds) |
| `OMARCHY_PM_NETWORK_TIMEOUT_MS` | `30000` | Catalog network timeout (ms) |
| `OMARCHY_PM_CATALOG_MAX_BYTES` | `67108864` | Maximum catalog response size in bytes (64 MiB) |
| `OMARCHY_PM_GUIDE` | auto-detected | Path to the guide printed by `omarchy-pm guide` |

The desktop app and CLI read the same variables (set them in the environment that launches
each process).

---

## 12. Troubleshooting

| Symptom | Likely cause / fix |
|---|---|
| `catalog_unavailable` (exit 4) | No network and no usable cache. Check `OMARCHY_PM_CATALOG_URL`, proxy/DNS, then retry. `catalog list --refresh` with a cache falls back with warning `catalog_refresh_failed`. |
| Warning `catalog_refresh_failed: ...` but exit 0 | Network failed; results came from cache/local state. Retry later with `--refresh`. |
| `lock_busy` (exit 4) | Another GUI/CLI action holds `state.lock`. Wait for it to finish, inspect `history list`/`status`, then retry. Increase `OMARCHY_PM_LOCK_TIMEOUT_MS` only if actions legitimately run long. |
| `backup_failed` (exit 3) on delete | Backup tools missing/failing, backup dir not writable, or tar/xz/7z error. Plugin was **not** deleted. Read `error.details.logs` (steps `backup_tar`, `backup_xz`, `backup_7z`, …). Install `xz`/`tar` or `7z`; ensure `~/.local/share/omarchy-plugin-manager/backups/` is writable. |
| Slow backups | Expected: `xz -9e` (LZMA2 extreme) prioritizes ratio over speed. Fallback `.7z` uses LZMA2 Ultra `-mx=9`. |
| `install_failed` / `enable_failed` / `disable_failed` / `uninstall_failed` (exit 4) | The underlying `omarchy` command failed; inspect `data.logs` or `error.details.logs` for stdout/stderr, then check `status`. `omarchy` missing from PATH? Set `OMARCHY_PM_OMARCHY_BIN`. |
| `plugin_not_found` (exit 2) | ID typo or plugin not discovered yet. Run `omarchy plugin list --json` / `omarchy-shell shell rescanPlugins`, or check `catalog list --search <text> --json`. |
| `plugin_not_installed` / `custom_not_installed` | The plugin is catalog/local metadata only or its files are absent. For official plugins run `enable` to install; custom plugins must exist under the plugins dir. |
| `official_plugin` / `protected_plugin` on delete | `delete` is only for custom/local plugins. Use `disable` for official plugins (this disables + uninstalls) and never deletes protected built-ins. |
| `target_exists` on restore | A plugin with that ID already exists under the plugins dir. Remove/rename it first (custom delete or backup); restore never overwrites. |
| `corrupt_archive` (exit 3) / `unsafe_archive` (exit 2) | Archive is damaged, empty, has an invalid sidecar, or contains unsafe entries (absolute/traversal paths, nested symlinks, hardlinks, special files). Restore refuses it. Check with `tar -tJf <archive>` or `7z l <archive>`. Missing archive/unsupported extension are exit 2. |
| `history_write_failed: ...` warning | Action succeeded but history could not be saved (permissions/disk). Check `~/.local/share/omarchy-plugin-manager/` ownership and free space. |
| `origins_invalid` (exit 4) | `origins.json` is corrupt/unreadable. Inspect/fix or move it aside; origin detection falls back only when the file is absent. |
| `external_tool_unavailable` (exit 4) | `tar`, `xz`, or `7z` missing/unstartable during restore/inspect. Install the relevant package or restore on a machine that has it. |
| QML/UI error or blank panel | Launch from a terminal to see stderr/QML warnings, check the in-app log panel, and run `bin/test` offscreen. |
| Catalog list is large | Default `--limit` is `0` (all). Use `--search`, `--origin`, `--state`, `--limit N`, `--offset N` to narrow results. |
| JSON output is large | `status` and `catalog list` include raw scan logs in `data.logs`. Add `--no-logs` to omit them (error diagnostics are kept). |
| `build-app: missing 'cmake'` on first-run setup | An older plugin checkout was trying to build from source. Update the plugin (`omarchy plugin update io.github.itsme-lucas.omarchy-plugin-manager`, or remove and re-add it) and click **Set up app** again; current `bin/build-app` installs the pinned x86_64 release without build tools. |

---

## 13. Known constraints and assumptions

- Built-in first-party plugins (`protected: true`) are managed as system plugins: they can be
  enabled/disabled, but their files are never uninstalled or deleted, and their origin cannot
  be overridden away from `official`. This is a deliberate exception to the "official disable
  removes files" rule.
- `omarchy plugin enable` may reject bar-replacing plugins (`kinds` includes `bar`) in the
  native CLI; such failures are surfaced verbatim in logs as `enable_failed` (exit 4).
- Restore only supports regular files, directories, and one top-level symlink; directory
  backups containing symlinks are valid backups but restore refuses nested symlinks as an
  anti-traversal measure.
- External tools (`tar`, `xz`, `7z`, `omarchy`, `omarchy-shell`, `git`) are discovered through
  `PATH` (or the overrides above). Backup prefers `.tar.xz` via `xz -9e`; if tar/xz fails and
  `7z` exists, it falls back to `.7z` LZMA2 Ultra.
- The catalog is fetched as a single ~16 MB JSON document and cached; the first uncached
  `catalog list`/`status`/action call can take several seconds. The desktop app refreshes
  asynchronously and opens from cache/local state first.
- `origin set` requires the plugin to be known in the merged catalog/local state; it cannot
  pre-seed an override for an unknown ID (`plugin_not_found`, exit 2).
