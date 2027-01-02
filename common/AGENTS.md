# Shared assets and tooling

## Icons

[icons/README.md](icons/README.md) defines editable masters, generated outputs, and export/check commands.
[export_icons.py](icons/export_icons.py) owns generation; [requirements.txt](icons/requirements.txt) owns dependencies.

Consumers are [android/app/build.gradle.kts](../android/app/build.gradle.kts),
[desktop/resources/dot.qrc](../desktop/resources/dot.qrc), and [desktop/resources/dot.rc](../desktop/resources/dot.rc).
Check the consuming manifests when changing asset paths.

## Release tooling

- [component_commits.cjs](release/component_commits.cjs): filters commits by component paths for analysis and notes.
- [package.json](release/package.json): release-tool dependencies and Node requirements.
- [release.config.cjs](release/release.config.cjs): component paths, tags, changelogs, and version-update assets.
- [set_version.cjs](release/set_version.cjs): validates and updates the component's persisted version fields.

The [semantic-release workflow](../.github/workflows/semantic-release.yml) invokes these from the repository root.
Use [Versioning](#versioning) for release policy; do not hand-maintain another version list here.
Shared-path changes may affect both components according to the release configuration and CI path filters.

## Versioning

The [version workflow](../.github/workflows/semantic-release.yml) runs on its configured schedule or by manual dispatch on
`main`. It versions Android and desktop dot independently, running them sequentially to avoid competing pushes.

[release.config.cjs](release/release.config.cjs) defines each component's tag, version files, changelog, and release
path filters.

semantic-release uses conventional commits: `feat:` bumps minor, `fix:` and `perf:` bump patch, and breaking changes
(`!` or a `BREAKING CHANGE:` footer) bump major. Without an existing component tag, its first version is `1.0.0`.
Non-breaking documentation, chore, and refactor commits alone do not trigger a version.

Android's `versionName` follows its semantic version; `versionCode` increases once per new Android version. Desktop
versions stay synchronized, and C++/Windows executable metadata is generated from CMake's project version.
The version workflow pushes version commits and tags only; it does not publish binaries.
See [Android release signing](../android/README.md#release-signing) for optimized APK builds and protected-tag
verification.

Set the repository Actions secret `RELEASE_TOKEN` to a repository-scoped PAT with **Contents: read/write**. Its identity
must be allowed to push directly to `main` and create tags. Checkout uses a read-only workflow token without persisting
credentials; a missing or invalid release token fails the workflow. Do not delete or move version tags.

## Coverage

[coverage_patch.ps1](scripts/coverage_patch.ps1) checks changed executable lines against Cobertura or JaCoCo reports.
Its parameter help defines report/path mapping; use the consuming [Android](../.github/workflows/android-ci.yml),
[desktop](../.github/workflows/ci.yml), and [Rust](../.github/workflows/rust-ci.yml) workflow calls for
component-specific arguments.
