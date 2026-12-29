# Core ↔ CLI collaboration contract

> **Packaging/publishing note:** the repository root is also an Omarchy 4.5/4.6+ bar-widget
> plugin (`manifest.json`, `BarWidget.qml`, `Panel.qml`, `preview.png`). First-run setup
> (`bin/build-app`) installs the pinned x86_64 GitHub release archive after verifying its
> SHA-256 into `~/.local`, and falls back to a local CMake build with `--source` or when the
> download fails. See `README.md` and `AGENT_GUIDE.md` §10.1 for the user/agent flow.

Owner: OpenCode (`feature/core-gui`).
Consumers: GUI (`src/backend.*`, `src/Main.qml`) and CLI (`src/cli_main.cpp`, `src/cli*`, owned by Claude on `feature/cli-docs`).

The static library **`omarchy-pm-core`** (target name `omarchy-pm-core`) contains every
`src/*.cpp` listed in `CMakeLists.txt` under `OPM_CORE_SOURCES`; it links only
`Qt6::Core` + `Qt6::Network`. The CLI must only need `QCoreApplication` (no display).

`CMakeLists.txt` already adds the `omarchy-pm` target automatically when
`src/cli_main.cpp` exists (it globs `src/cli_main.*`, `src/cli*.*`, `src/cli/*`),
links `omarchy-pm-core`, installs it, and expects the CLI to print exactly one
JSON document to stdout for `--json`.

## Entry point

```cpp
#include "engine.h"   // pulls paths.h, types.h, commandrunner.h, catalog.h, localplugins.h, origins.h, history.h, backup.h
opm::Engine engine;                // opm::Config::fromEnvironment() inside
opm::ActionResult r = engine.catalogList(forceRefresh, search, originFilter, stateFilter, limit, offset, writeCache);
// r.ok, r.data (QVariantMap), r.error {code,message,details}, r.warnings (QStringList), r.exitCode (0/2/3/4)
QJsonDocument(r.toEnvelope()).toJson(QJsonDocument::Compact)  // always has ok,data,error,warnings
```

`ActionResult::toEnvelope()` guarantees the four-key envelope:
success `{"ok":true,"data":<object>,"error":null,"warnings":[...]}`,
failure `{"ok":false,"data":null,"error":{"code","message","details"},"warnings":[...]}`.
On failure print the JSON to stdout when `--json`/non-TTY, human message to stderr,
and exit with `r.exitCode`. Warnings are `QString`s, usually prefixed with a stable
code such as `already_enabled: ...`, `catalog_refresh_failed: ...`,
`security: ...` is **not** used — the security warning text is plain prose.

CLI owns: argv parsing, `--help`, `--version`, interactive TTY prompts (`y/N`),
flag validation (`confirmation_required` handling), human-readable formatting.
Engine does all state, locks, prompts-plan data, backups, history, external commands.

## Methods (all synchronous, thread-safe to call from one worker thread)

```cpp
static QString securityWarning();               // exact warning text
static QString validatedInstallUrl(const CatalogEntry&, QString* error = nullptr);

MergedState loadState(const LoadOptions& = {}) const;   // merged catalog + local records
ActionResult catalogList(bool forceRefresh, const QString& search, const QString& originFilter,
                         const QString& stateFilter, int limit, int offset, bool writeCache) const;
ActionResult status(const QString& pluginId) const;
ActionResult historyList(int limit) const;               // limit 0 = all, newest first

ActionResult enable(const QString& pluginId, const ActionOptions&) const;
ActionResult disable(const QString& pluginId, const ActionOptions&) const;
ActionResult deletePlugin(const QString& pluginId, const ActionOptions&) const; // CLI: delete / alias remove
ActionResult backupCreate(const QString& pluginId, const ActionOptions&) const;
ActionResult backupRestore(const QString& archivePath, bool enableAfter, const ActionOptions&) const;
ActionResult setOrigin(const QString& pluginId, const QString& origin, bool dryRun) const;
ActionResult clearOrigin(const QString& pluginId, bool dryRun) const;
ActionResult planReenable(const QString& pluginId) const; // dry-run plan used by GUI History
```

`ActionOptions { bool dryRun=false; bool confirmed=false; QString plannedBackupPath; }`

### Confirmation / `--yes` pattern (CLI)

1. If `--dry-run`: call action with `{dryRun=true}`. Side-effect free (no data dir/lock/cache/
   backup/history writes; network fetch read-only; never writes cache). Returns plan in
   `data` (`dryRun:true`, `steps`, `backupArchive`, `deleteCommand`, ...). Read-only runs
   `omarchy plugin list --json` / `catalog` may still execute. Dry-run never requires `--yes`.
2. If idempotent no-op (`already enabled`, custom already disabled, official not installed
   on disable): engine returns **success** with `data.changed=false, data.idempotent=true`,
   warnings containing `already_enabled:` / `already_disabled:` / `not_installed:`
   **without** confirmation, before planning. No history is written.
3. Otherwise, without `--yes`/`confirmed`, call action with `{dryRun=false, confirmed=false}`:
   engine validates everything and returns failure `confirmation_required` (exit **2**),
   `error.message` = confirmation question, `error.details` = the plan (same keys as dry-run
   plus `confirmationMessage`, `securityWarning`/`irreversibilityWarning` where relevant,
   `steps`). CLI behavior:
   - interactive TTY without `--json`: print `confirmationMessage` (and warnings), prompt
     `Proceed? [y/N]`; decline => exit **3**, code `aborted` (no side effects at all);
     accept => call again with `{dryRun=false, confirmed=true}`.
   - non-interactive / `--json` without `--yes`: just print the `confirmation_required`
     failure envelope (exit 2).
4. With `--yes` (or after TTY accept): call with `{dryRun=false, confirmed=true}`.
   The plan's archive path (`error.details.backupArchive` for delete, computed fresh for
   backup) can be passed back as `plannedBackupPath` (optional; engine picks a fresh
   name and appends `-2`, `-3` on collision).

`backupCreate` needs no confirmation (`--yes` not required). `backupRestore` follows the
same pattern as delete (`--dry-run`, `confirmed`/`--yes`, TTY prompt, decline => CLI `aborted` exit 3).

### Exit codes (`opm::ExitCode`)

| code | meaning |
|------|---------|
| 0 | success, idempotent no-op, dry-run |
| 2 | usage / invalid id / filter / unknown plugin / invalid state / refusal / `confirmation_required` / `target_exists` / `archive_not_found` / `unsafe_archive` / `protected_plugin` / `official_plugin` / `custom_not_installed` / `install_unavailable` |
| 3 | backup failed / corrupt archive / corrupt sidecar |
| 4 | external command failure, network/catalog unavailable, IO, `lock_busy`, `origins_invalid` |

Engine-populated failure codes: `invalid_plugin_id`, `invalid_argument`, `invalid_origin`,
`plugin_not_found`, `plugin_not_installed`, `custom_not_installed`, `protected_plugin`,
`official_plugin`, `plugin_path_mismatch`, `install_unavailable`, `confirmation_required`,
`catalog_unavailable`, `lock_busy`, `io_error`, `origins_invalid`, `archive_not_found`,
`unsupported_archive`, `invalid_archive_name`, `archive_metadata_mismatch`, `unsafe_archive`,
`target_exists`, `backup_failed`, `corrupt_archive`, `external_tool_unavailable`,
`install_failed`, `enable_failed`, `disable_failed`, `uninstall_failed`,
`uninstall_verification_failed`, `delete_failed`, `restore_failed`.
CLI adds its own usage errors (suggest `invalid_argument`/`missing_argument`, exit 2) and
`aborted` (exit 3, interactive decline).

## Catalog list

- `forceRefresh` = `--refresh`; succeeds from cache on network failure with warning
  `catalog_refresh_failed: ...`; no cache + failure + strict => `catalog_unavailable` exit 4.
- Filters: `originFilter` `""`/`"all"`/`"official"`/`"custom"`.
  `stateFilter` `""`/`"all"`/`"enabled"`/`"disabled"`/`"not_installed"`/`"installed"`/`"custom"`
  (also accepts `not-installed`, `notinstalled`, `custom_local`, `official`).
  `installed` = installed true; `custom` = origin custom; unknown filter => `invalid_argument` exit 2.
- Search: case-insensitive, whitespace splits AND terms across id/name/description/author/repo/
  category/kind/kinds/tags/version/origin.
- `limit`: `0` = all; negative => `invalid_argument`. **CLI default: 100** (caller passes it).
  `offset`: >= 0, default 0.
- `data`: `{items:[PluginRecord...], total, returned, limit, offset, counts:{total,official,
  custom,installed,enabled,disabled,notInstalled,builtin,customLocal}, catalog:{generatedAt,
  stateSchemaVersion, mode, catalogWarnings, source:"cache"|"network"|"none", fetchedAt,
  cachePath, stale?, refreshError?, error?}, logs:[...]}`.
- `counts` are computed over the full merged state before filters.

## PluginRecord JSON (`data.items[]`, `data` of `status`, `record`)

Always present: `id, name, description, version, catalogVersion, author, repo, kind, kinds,
category, origin ("official"|"custom"), originReason, installed, enabled, active, state
("enabled"|"disabled"|"not_installed"), local, path, isSymlink, symlinkTarget, gitRemote,
builtin, protected, canDisable, installAvailable, installCommand, stars, updatedAt,
catalogListed, sourceType, manifestPath, tags, license, installUrl, discovered, clonedFrom`.
- `version` = installed manifest version when installed, else catalog version.
- `local` = installed directly in the user plugins dir.
- `originReason`: `builtin` | `explicit_override` | `not_in_catalog` | `symlink` |
  `remote_mismatch` | `unmanaged_local` | `remote_match` | `catalog_listed`.
- Origin precedence: builtin/protected first (always official, overrides never apply),
  then explicit override (`origins.json`), then local not in catalog => custom,
  symlink => custom, git remote mismatch vs catalog repo => custom, no `.git` => custom,
  matching remote => official, catalog-only => official.
- `installUrl` is the validated URL for `omarchy plugin add <url> --yes` (empty when not
  web-installable; `status` doesn't expose the validation error). `installAvailable` is the
  raw catalog flag.

`status(pluginId)`: strict id validation; tolerates an unavailable catalog (warns and continues
with local/cache data) so it works offline; unknown id => `plugin_not_found` exit 2. `data` is
the record + `catalog` meta + `logs`.
`historyList(limit)`: `data {events:[HistoryEvent...], total, returned, limit}`; limit 0 = all.
CLI default limit for `history list`: **100** (document it).

## Enable

- Official + not installed: validated `installUrl` required (else `install_unavailable` exit 2).
  Runs `omarchy plugin add <url> --yes` (step `install`), appends history `installed` success;
  then `omarchy plugin enable <id>` (step `enable`), appends `enabled` success. Install failure
  => history `installed` failed, error `install_failed` exit 4. Enable-after-install failure =>
  `installed` stays success, `enabled` failed appended, error `enable_failed` exit 4.
- Official + installed: only `omarchy plugin enable <id>`; history `enabled` success/failed.
- Builtin: same direct enable; history `enabled` success/failed.
- Custom + installed: direct enable, **never web install**; history `enabled`.
- Custom + not installed: `custom_not_installed` exit 2, no history.
- Already enabled: success `changed:false, idempotent:true, alreadyEnabled:true`, warning
  `already_enabled: ...`, no history, no confirm. (Warnings still include the security warning.)
- Confirmation plan (`dryRun` data / `confirmation_required` details): `action:"enable"`,
  `mode`: `enable_builtin` | `enable_custom_local` | `enable_official_installed` |
  `install_and_enable_official`, `pluginId, pluginName, origin, originReason, installed,
  enabled, builtin, repo, version, steps:[{step,command,argv}], securityWarning,
  confirmationMessage, logs` (plus `dryRun:true` on dry-run). Success `data` adds `changed:true,
  idempotent:false, installedNow, installed, enabled, state:"enabled"` and all `logs`.
  `confirmMessage` for builtin is "Enable built-in plugin..."; securityWarning is still in
  warnings for every enable call that found a plugin.

## Disable

- Builtin installed: if not enabled => idempotent success (`already_disabled`), no history.
  Else confirm => `omarchy plugin disable <id>`; history action **`disabled_builtin`**
  success/failed; files kept. Never removes. Builtin not reported installed => `plugin_not_installed` exit 2.
- Custom/local installed: not enabled => idempotent success (`already_disabled`), no history.
  Else confirm => ONLY `omarchy plugin disable <id>`; history `disabled_local` success/failed;
  never deletes files/symlinks. Custom not installed => `plugin_not_installed` exit 2.
- Official (non-builtin): not installed => idempotent **success** `changed:false,
  idempotent:true`, warning `not_installed: ...`, no history, no confirm. Installed =>
  confirm; if enabled run `omarchy plugin disable <id>`, then `omarchy plugin remove <id> --yes`;
  verify `record.path` no longer exists; history `disabled_and_uninstalled` success/failed;
  disable failure aborts before remove (`disable_failed` exit 4); remove failure =>
  `uninstall_failed` exit 4; path still present => `uninstall_verification_failed` exit 4.
- Plan: `action:"disable"`, `mode`: `disable_builtin` | `disable_custom_local` |
  `disable_and_uninstall_official`, `pluginId, pluginName, origin, installed, enabled,
  builtin, path, uninstalls, keepsFiles, steps, confirmationMessage`.
- Unknown => `plugin_not_found` exit 2.

## Delete (CLI `delete`, alias `remove`)

Only custom/local installed plugins; refuses (exit 2, no history): builtin => `protected_plugin`,
origin official => `official_plugin`, not installed => `plugin_not_installed`, path not
`<pluginsDir>/<id>` => `plugin_path_mismatch`, unknown => `plugin_not_found`.
- Backup gate: preferred `tar -cf <tmp>/plugin.tar -C <pluginsDir> -- <id>` + `xz -9e -k -f <tmp>/plugin.tar`
  => `<id>-<UTC yyyyMMddTHHmmssZ>.tar.xz`; fallback `7z a -t7z -m0=lzma2 -mx=9 -snl -bd -y
  <tmp>/plugin.7z <id>` (cwd pluginsDir) => `.7z`. Verified non-empty + listable
  (`tar -tJf` / `7z l`), atomically renamed into backup dir with sidecar `<archive>.meta.json`.
  Neither tool available/failed => `backup_failed` exit 3, **deletion blocked**, failed
  history `backed_up_and_deleted`, nothing deleted. Dry-run/confirmation with no tools also
  fails `backup_failed` exit 3 (with plan in details).
- Plan: `action:"delete"`, `mode:"backup_then_delete"`, `pluginId, pluginName, origin,
  originReason, version, installed, enabled, targetPath, isSymlink, symlinkTarget,
  deleteCommand` (`rm -f -- '...'` for symlink, `rm -rf -- '...'` for dir), `backupArchive`
  (planned path), `sidecarPath, format ("tar.xz"|"7z"), backupFormat, toolsAvailable,
  steps`, `securityWarning, irreversibilityWarning, confirmationMessage, logs`.
  Warnings include both security + irreversibility warnings on every delete call after the
  record is found.
- Execution: backup; if enabled `omarchy plugin disable <id>` (failure => backup kept, plugin
  NOT deleted, failed history with `backupArchive`, `disable_failed` exit 4); delete via unlink
  for symlink or recursive remove for dir (never follows symlink target); optional
  `omarchy-shell shell rescanPlugins` (non-fatal, warning `rescan_failed: ...`); history
  `backed_up_and_deleted` success with `backupArchive`, `version`, logs.
- Success `data`: plan keys + `dryRun:false, changed:true, idempotent:false, archiveCreated:true,
  deleted:true, pluginDeleted:true, installed:false, enabled:false, state:"not_installed", logs`.

## Backup create / restore

`backupCreate(pluginId, opts)`:
- unknown => `plugin_not_found`; builtin => `protected_plugin`; not installed =>
  `plugin_not_installed` (all exit 2). No confirmation needed. Dry-run => success plan
  (`action:"backup_create"`, `mode:"backup_only"`, `backupArchive`, `format`, `sidecarPath`,
  `targetPath`, `isSymlink`, `symlinkTarget`, `toolsAvailable`, `confirmationMessage`).
  Failure tools/backup => `backup_failed` exit 3 (failed history `backed_up` when not dry-run).
  Success => history `backed_up`, data includes `backupArchive, archivePath, sidecarPath,
  format, metadata, changed:true, archiveCreated:true, logs`.

`backupRestore(archivePath, enableAfter, opts)`:
- Bare file name (no `/`) is also looked up in backup dir. Missing/not a file =>
  `archive_not_found` exit 2; unsupported extension => `unsupported_archive` exit 2; zero-byte /
  unreadable / invalid tool output => `corrupt_archive` exit 3; invalid sidecar =>
  `corrupt_archive` exit 3; sidecar/file-name id mismatch => `archive_metadata_mismatch` exit 2;
  no usable id => `invalid_archive_name` exit 2; absolute/traversal/wrong-folder/empty entries
  => `unsafe_archive` exit 2; nested symlinks/hardlinks/special files => `unsafe_archive` exit 2
  (only regular files, dirs and a single top-level symlink named exactly `<id>` are allowed;
  backups of dirs that contain symlinks are therefore refused on restore); existing target =>
  `target_exists` exit 2. Tool missing/unstartable => `external_tool_unavailable` exit 4.
- Plan (`action:"restore"`, `mode:"restore"|"restore_and_enable"`, `pluginId, pluginName,
  origin, version, archivePath, backupArchive, format, sidecarPath, metadata, targetPath,
  enableAfter, steps, confirmationMessage`, plus `securityWarning` when `enableAfter`).
  `dryRun` returns success plan, no staging/plugins dir creation. Non-dry-run requires
  `confirmed` (else `confirmation_required` exit 2).
- Execution: extract into `<pluginsDir>/.omarchy-pm-restore-<uuid>/`, check top entry,
  7z top-level symlink target is rebuilt from sidecar (7z mangles absolute link targets; tar
  preserves them verbatim), rename entry into place without overwrite, optional
  `omarchy-shell shell rescanPlugins` (non-fatal warning), history `restored` success/failed;
  then if `enableAfter` run `omarchy plugin enable <id>`, append history `enabled`
  success/failed. Enable failure => `enable_failed` exit 4, `details.archiveRestored:true`,
  plugin stays restored and disabled. Success `data`: plan keys + `pluginName, version
  (restored manifest preferred), dryRun:false, changed:true, idempotent:false, restored:true,
  archiveRestored:true, installed:true, enabled, state, logs`. History `restored` event uses
  `origin` from sidecar (default `custom`) and version from restored manifest or sidecar.

## Origin set / clear

`origin set <plugin> <custom|official>`:
- Invalid id => `invalid_plugin_id`; bad origin => `invalid_origin` (exit 2). Valid unknown
  plugin ids are allowed (override stored for future use). No history. Builtin plugins accept
  the override but stay `official`/`builtin` with warning `builtin_protected: ...`.
- Already the same override: success `changed:false`, warning `override_unchanged: ...`, no write.
- `data`: `action:"origin_set", dryRun, pluginId, pluginName, found, builtin, origin (requested),
  override (stored value), previousOverride (string|null), changed (= overrideChanged),
  overrideChanged, overrideStored (bool, false on dry-run/same), detectedOrigin
  (nullable), detectedOriginReason, previousEffectiveOrigin, previousEffectiveOriginReason
  (both nullable), effectiveOrigin, effectiveOriginReason, warnings[].`

`origin clear <plugin>`:
- Removes override if present; no override => success `changed:false, overrideStored:false`,
  warning `no_override: ...`, no write. `data`: `action:"origin_clear", dryRun, pluginId,
  pluginName, builtin, override:null, previousOverride (string|null), changed (true if an
  override existed, even on dry-run), overrideChanged, overrideStored (false on dry-run),
  detectedOrigin, detectedOriginReason, previousEffectiveOrigin,
  previousEffectiveOriginReason, effectiveOrigin, effectiveOriginReason, warnings[]`.
- Corrupt `origins.json` => `origins_invalid` exit 4.

## History event schema

`history.json`: `{schemaVersion:1, events:[newest first]}`; each event:
`id ("evt-<uuid>"), pluginId, pluginName, origin ("custom"|"official"), action, backupArchive
(string|null), timestamp (ISO-8601 UTC ms), version (string|null), status
("success"|"failed"), error (string|null), detail (optional string), logs (array, omitted
when empty)`.
Actions: `installed, enabled, disabled_and_uninstalled, disabled_local, disabled_builtin
(builtin extension), backed_up_and_deleted, backed_up, restored`.
History is appended while the operation lock is held; `HistoryStore::appendWithLock` is the
standalone helper. If persisting history fails, the primary result still reports success but
adds warning `history_write_failed: ...`.

## Command logs

Every `CommandRunner::run` log: `{step, command, argv:[program,args...], exitCode, stdout,
stderr, started, error?}`. `command` is display-only quoting; execution is always
`QProcess::setProgram/setArguments` (no shell). Every engine action returns all logs in
`data.logs` (success) or `error.details.logs` (failure). History failure/success events store
the logs captured up to that point. Dry-run plans have logs from read-only scans only.

## Locking / atomic writes / dry-run

- Mutating operations (`enable`, `disable`, `delete`, `backupCreate`, `backupRestore`,
  `setOrigin`, `clearOrigin`) take exclusive `QLockFile` at `<dataDir>/state.lock`
  (`OMARCHY_PM_LOCK_TIMEOUT_MS`, default 15000, stale 30s) before reading state and hold it
  through history append. Busy => `lock_busy` exit 4. `HistoryStore::appendWithLock` takes it
  for standalone appends.
- `--dry-run` never acquires the lock, creates the data/backup/plugins dirs, writes cache,
  origin, history, sidecars or backups. It may read files and run read-only external commands
  (`omarchy plugin list --json`, `catalog`, archive listing for restore).
- `catalogList` strict (no tolerant flag) is the only method that returns `catalog_unavailable`
  when network fails and no usable cache exists. `status` and all actions tolerate a missing
  catalog (warn + continue with local data), so local operations work offline.
- `QSaveFile` with `setDirectWriteFallback(false)` for catalog cache, origins, history, sidecars.

## Environment overrides (Config::fromEnvironment)

`OMARCHY_PM_DATA_DIR` (default `~/.local/share/omarchy-plugin-manager`),
`OMARCHY_PM_BACKUP_DIR` (default `<dataDir>/backups`),
`OMARCHY_PM_PLUGINS_DIR` (default `~/.config/omarchy/plugins`),
`OMARCHY_PM_CATALOG_URL` (default `https://plugins.omarchy.org/catalog.json`; `file://` and
plain paths supported), `OMARCHY_PM_OMARCHY_BIN` (`omarchy`), `OMARCHY_PM_SHELL_BIN`
(`omarchy-shell`), `OMARCHY_PM_LOCK_TIMEOUT_MS` (15000), plus extra tuning:
`OMARCHY_PM_CATALOG_TTL_SEC` (600), `OMARCHY_PM_NETWORK_TIMEOUT_MS` (30000),
`OMARCHY_PM_CATALOG_MAX_BYTES` (67108864, catalog response ceiling).
Files: `<dataDir>/catalog-cache.json`, `origins.json`, `history.json`, `state.lock`.

## CLI command → Engine call mapping

| CLI | Engine |
|-----|--------|
| `catalog list [--json] [--refresh] [--search t] [--origin o] [--state s] [--limit N] [--offset N]` | `catalogList(refresh, search, origin, state, limit, offset, true)` (default limit 100; `--limit 0` all) |
| `status <plugin> [--json]` | `status(id)` |
| `history list [--json] [--limit N]` | `historyList(limit)` (default 100) |
| `enable <plugin> [--dry-run] [--yes] [--json]` | `enable(id, opts)` |
| `disable <plugin> [--dry-run] [--yes] [--json]` | `disable(id, opts)` |
| `delete <plugin> [--dry-run] [--yes] [--json]` (alias `remove`) | `deletePlugin(id, opts)` |
| `origin set <plugin> <origin> [--dry-run] [--json]` | `setOrigin(id, origin, dryRun)` |
| `origin clear <plugin> [--dry-run] [--json]` | `clearOrigin(id, dryRun)` |
| `backup create <plugin> [--dry-run] [--json]` | `backupCreate(id, opts)` |
| `backup restore <archive> [--enable] [--dry-run] [--yes] [--json]` | `backupRestore(archive, enable, opts)` |

`catalogList` writeCache: pass `true` for normal CLI runs. CLI usage/argument errors that never
reach the engine should produce the same envelope with exit 2.

## Deviations / notes for docs

- `status` & actions tolerate an unavailable catalog with warnings; only `catalog list` is strict.
- Builtin disable records history action `disabled_builtin` (documented extension).
- `origin set` accepts unknown valid ids and stored overrides have no effect on protected builtins.
- Restore refuses archives with nested symlinks/hardlinks/special files as an anti-traversal measure.
- 7z-extracted top-level symlink target is repaired from the sidecar (7z strips the leading `/`).
- `planReenable(pluginId)` is a GUI helper (dry-run only) that returns either an enable plan
  (official/custom installed) or a restore+enable plan for the newest usable backup archive;
  no archive => `no_backup_available` exit 2.
