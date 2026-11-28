# Contributing

The plugin targets Windows x64 and the OBS version pinned by `scripts/build.ps1`. Follow the [build instructions](README.md#build) to compile, run CTest, and package the plugin. For output, timing, and frontend changes, run the affected [controlled loopback checks](docs/VALIDATION.md#controlled-endpoint) in a portable OBS lab before testing a production endpoint.

For buffering or splice changes, cover the live-fill and holding-screen modes, plus reconnects during an active delay.
For dock readout changes, check both buffering modes and confirm the RAM warning appears for risky targets and clears for shorter ones.
For menu changes, check stream startup, setting persistence, and diagnostics through the dock's Options menu.

Keep commits focused and describe the behavior they change. Update the changelog and the relevant documentation for user-visible changes. See [THIRD-PARTY.md](THIRD-PARTY.md) for upstream code and notices.

## GitHub Actions

The **Windows x64** workflow compiles the plugin, runs the CTest suite, and uploads the installable ZIP, unsigned installer, DLL, source archive, and SHA-256 manifest as the `obs-dynamic-delay-windows-x64` artifact. Open the relevant run under **Actions** to download the package. The integration and hardware tests use the Windows OBS lab described in the [validation guide](docs/VALIDATION.md).

## Versioned releases

Publish only on request. Set the version in `CMakeLists.txt` and add a matching version heading to `CHANGELOG.md`. The workflow uses that section as the release notes. After pushing and checking `main`, dispatch **Windows x64** on `main` with a new `release_tag` matching the project version. Use the full three-part tag, such as `v1.0.0` for v1.0. The workflow builds and tests that commit, verifies the packaged checksums, and attaches the files to the new GitHub release. An existing version is left intact.

```powershell
gh workflow run windows.yml --ref main -f release_tag=v1.0.0
```
