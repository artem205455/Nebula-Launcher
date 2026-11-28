# CI without a machine of your own

The checks this repository needs are the jobs in `.github/workflows/ci.yml`:
`test` and `build`. They do not run today — every job answers *"The job was not
started because recent account payments have failed or your spending limit needs
to be increased"* — and **no self-hosted runner is part of this repository**.

`.gitlab-ci.yml` mirrors the two jobs on GitLab.com's free plan: 400 compute
minutes a month, cost factor 1 for a small Linux runner and 1 for the Windows
fleet (beta, tag `saas-windows-medium-amd64`). The free tiers that were
checked, and why the others do not fit, are in
`Nebula-Installer/docs/CI.md`.

## What is in this branch

| GitLab job | GitHub job | What it runs |
| --- | --- | --- |
| `test` | `test` | `go vet ./internal/...`, `go test -race ./internal/...` |
| `build` | `build` | `wails build` for windows/amd64 with the manifest URLs and the Microsoft client ID baked in, the size check, the client ID inside the executable, both icon checks and the checksum |

## It tests the merged repository, not an older one

* **The Go toolchain** is the image's `golang:1.25`, which builds both a `go
  1.22` module and a `go 1.25` one.
* **The Wails CLI** is read from `go.mod`
  (`go list -m -f '{{.Version}}' github.com/wailsapp/wails/v2`) and installed
  as exactly that release, so a merge that moves the library moves the CLI.
* `LAUNCHER_MANIFEST_URL` and `CLIENT_MANIFEST_URL` are GitLab CI/CD variables;
  when they are empty the built-in defaults are used, exactly like a GitHub build
  without repository variables.
* The Skins address and its port are asserted by `internal/config`'s test, which
  the `test` job runs — not by this file.

## How to import the repository and run it

Pull mirroring is a Premium feature, so on Free the way in is the GitHub
importer, which copies every branch once:

1. Create a free gitlab.com account; no card is asked for.
2. **New project → Import project → GitHub**, authorize GitLab, grant it this
   private repository, and import it.
3. **Settings → CI/CD → General**: keep *Instance runners* on. Nothing is
   registered and nothing is installed on any machine.
4. **Build → Pipelines → Run pipeline**, choose the branch (`ci/gitlab-pipeline`
   first, then `main` after the fixes are merged).
5. The `build` job selects the Windows fleet by tag; the `test` job uses the
   shared Linux fleet.

The import is a snapshot: a later commit on GitHub is not pulled in on Free.

## What is not verified

* No pipeline here has run: there is no GitLab account, so both jobs are
  **NOT RUN**. Nothing is claimed as a passing build or test.
* The Windows fleet is beta and provisions a fresh virtual machine per job.
* 400 minutes a month cover roughly 25–40 Windows builds.
