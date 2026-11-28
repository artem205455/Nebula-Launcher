# CI without a machine of your own

The checks this repository needs are the jobs in `.github/workflows/ci.yml`:
`test` and `build`. They do not run today — every job answers *"The job was not
started because recent account payments have failed or your spending limit needs
to be increased"* — and **no self-hosted runner is part of this repository**. A
home PC is not a build server.

`.gitlab-ci.yml` mirrors the two jobs, command for command, on GitLab.com's free
plan: 400 compute minutes a month, cost factor 1 for a small Linux runner and 1
for the Windows fleet (beta, tag `saas-windows-medium-amd64`). The free tiers
that were checked, and why the others do not fit, are written down once in
`Nebula-Installer/docs/CI.md` — Azure Pipelines needs an Azure subscription
attached to the organization, AppVeyor has no free tier for a private repository,
and GitHub Actions is blocked at the account level rather than by minutes.

## What is in this branch

| GitLab job | GitHub job | What it runs |
| --- | --- | --- |
| `test` | `test` | `go vet ./internal/...`, `go test -race ./internal/...` |
| `build` | `build` | `wails build` for windows/amd64 with the manifest URLs and the Microsoft client ID baked in, the size check, the client ID inside the executable, both icon checks and the checksum |

## How to run it

1. Create a GitLab account; nothing here creates one for you.
2. Import the GitHub repository (**Import project → GitHub**, or repository
   mirroring with a read-only GitHub token stored in GitLab).
3. Keep the instance runners enabled; the Windows job selects its fleet by tag.
4. Push a branch or open a merge request — the pipeline starts by itself.

`LAUNCHER_MANIFEST_URL` and `CLIENT_MANIFEST_URL` are read as GitLab CI/CD
variables; when they are empty the built-in defaults are used, exactly like a
GitHub build without repository variables.

## What is not verified

* No pipeline in this file has run: there is no GitLab account, so every job is
  **NOT RUN**. Nothing is claimed as a passing build or test.
* The Windows fleet is beta and provisions a fresh virtual machine per job.
* The 400 minutes a month cover roughly 25–40 Windows builds.
