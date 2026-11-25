# Project instructions

- Check the working tree and fetch the configured remote before starting work. The default branch is `main`. Preserve existing local and remote changes.
- Commit and push each completed feature, fix, UI change, or optimization to GitHub with a descriptive commit message. Run the relevant build checks and tests before pushing. For streaming or timing changes, use the controlled OBS lab documented in `docs/VALIDATION.md` before testing a production account.
- Keep the remote synchronized with the latest working project. If a push is rejected because the remote advanced, fetch and inspect the new commits, integrate them while preserving the existing history, then recheck the result. Never force-push or overwrite remote changes without the user's permission.
- Verify the pushed commit and the GitHub Actions status for that revision. Report build failures or tests that could not run.
- Track the source, UI assets, build scripts, reproducible dependency definitions, tests, and documentation. Keep credentials, stream keys, machine-specific OBS profiles and settings, caches, and temporary artifacts out of Git. Use the build workflow to distribute compiled packages.
- Put new Dynamic Delay settings and plugin commands in the dock's Options menu. Keep that menu as the entry point for any future settings dialogs.
- Update `README.md`, `CHANGELOG.md`, `CONTRIBUTING.md`, and the relevant installation, build, or validation documentation when behavior or requirements change. Preserve the license and third-party notices. Dispatch a versioned GitHub release only when requested.
