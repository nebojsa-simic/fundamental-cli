# Spec Delta

## REMOVED Requirements

### Requirement: Shell vendor script uses explicit paths from its own location
**Reason**: `vendor-fundamental.sh` is deleted because the repository no longer tracks `vendor/` and dependencies are installed from the pinned manifest.
**Migration**: Run the bootstrap/build script (which uses `fun install`) or set `fundamental = git+file://../fundamental@<ref>` for local fundamental development.

### Requirement: Shell vendor script validates required sources before copying
**Reason**: `vendor-fundamental.sh` is deleted with the sibling-copy vendoring workflow.
**Migration**: Use `fun install` from the pinned manifest; installation failures are reported by the dependency installer.

### Requirement: Shell vendor script copies and verifies the source trees
**Reason**: `vendor-fundamental.sh` is deleted because vendor content is installed by `fun install` rather than copied from a sibling checkout.
**Migration**: Use bootstrap (`bootstrap-fun.sh` plus `fun install`) or the smoke-test local-fundamental mode.

### Requirement: Vendoring does not delete stale destination files
**Reason**: Both vendor scripts are deleted; dependency installers now own the staged replacement of `vendor/<name>`.
**Migration**: Re-run `fun install` to replace installed vendor trees cleanly.

### Requirement: Windows vendor script validates required sources before copying
**Reason**: `vendor-fundamental.bat` is deleted because the repository no longer tracks `vendor/`.
**Migration**: Run `bootstrap-fun.ps1`/`build-windows-amd64.bat` or use `git+file://../fundamental@<ref>` with `fun install`.

### Requirement: Windows vendor script copies and verifies the source trees
**Reason**: `vendor-fundamental.bat` is deleted with the sibling-copy vendoring workflow.
**Migration**: Use `bootstrap-fun.ps1` plus `fun install`, or the smoke-test local-fundamental mode, to populate `vendor/fundamental`.
