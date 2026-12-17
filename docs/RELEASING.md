# Preparing a Release

Update Directory.Build.props and the changelog together. Use an annotated tag with the corresponding semantic version, starting at v0.1.0. Build the native pair, run the test suite and create the distribution with scripts/New-ReleasePackage.ps1. The script stages and extracts the ZIP, verifies that the native host, runtime and VexoraInjector.exe are present, runs the real runtime health check, and emits SHA-256 and build provenance alongside the ZIP.

Review the staged Git diff, history, upstream dependency commit, package inventory, signatures, and test logs. The GitHub workflow uploads verification artifacts. Publishing a release is a separate maintainer action after approval. Preserve current branch history and keep visibility private until the owner authorizes a change.
