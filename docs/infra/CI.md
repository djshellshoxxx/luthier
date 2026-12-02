# Native CI

Pull requests into `master`, `main` and the integration branch run the Pro and Free builds on Linux, Windows and macOS. The historical release PR has its own Pro-only configuration. Each build uses its compiled binaries for the unit suite and platform validators. The quick preflight, sanitizer jobs and CodeQL run under their own workflow triggers.

| Run | Unit-test execution |
| --- | --- |
| Ordinary pull request, Linux | Two isolated processes share each edition’s compiled test binary. |
| Ordinary pull request, Windows or macOS | The full suite runs inside each platform and edition job. |
| Release with distributed shards | The build uploads its test and render binaries once. Each matrix job downloads the matching binaries and runs its assigned `TEST_SHARD`. |
| Manual Linux package | A separate concurrency group allows a package build and a push build on the same ref to finish independently. |

## Reproduce a Linux run

From the repository root, configure and build the checkout once. The CI script supports 1–8 local test processes.

```bash
scripts/ci_build.sh deps configure build
TEST_SHARDS=2 scripts/ci_build.sh test
```

The test runner lists registrations in execution order. Local shard 1 runs the first registration, then every second registration in a two-process run. Shard 2 runs the others. The harness checks each process’s exit status, pass count and ordered list of completed tests against the full registry. This preserves duplicate registrations and detects a repeated or missing test even when both shards report the expected counts.

Each local shard has its own home, temporary directory and XDG settings. Headless Linux shards start Xvfb in separate display-number ranges. The combined log and `unit-tests-shard-*.log` files are in `build-ci/logs/` by default. A failed shard’s summary or last output lines also appear in the PR digest.

## Dependency cache

Unix and Windows read their JUCE tag and CLAP extension commit from [ci-dependencies.env](../../scripts/ci-dependencies.env). The native source cache key includes that file and the JUCE and CLAP patch scripts. Compiler caches remain separate by platform, edition and LTO setting.

The [build workflow](../../.github/workflows/build.yml), [PR verification](../../.github/workflows/pr-verification.yml) and [push cadence](../../.github/workflows/ci-cadence.yml) define the active jobs.
