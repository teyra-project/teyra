# ROOT005 Git package test split

This is a test-only capacity split of the frozen `compiler/tests/git_workspace_packages_test.te` from source commit `d07282b604c4ae2991db3d6dc6fb938540958f97`. Every original test body/assertion and the common imports/helper prefix are retained byte-for-byte; reconstruction check passed. The first four graph/compiler/index/LSP cases are in `git_workspace_packages_core_test.te`; the remaining twelve lock/cache/security/fetch cases are in `git_workspace_packages_security_test.te`. The original aggregate file was removed so repository-wide discovery cannot run duplicate copies.

The original 16-name set equals the disjoint union below.

## Core (4)

- `Pinned Git package cache resolves identically for compiler, index, and LSP`
- `Workspace package graph records absent lock and nearer manifest candidates`
- `Failed package resolution watches ancestor manifest and lock candidates`
- `Git package lock and cache misses are offline and source-located`

## Security and fetch (12)

- `Git package lock rejects duplicate identities, mutable revisions, and URL mismatch before cache access`
- `Git package cache rejects wrong origin, wrong HEAD, dirty files, and untracked source`
- `Git package verification does not execute a clean filter from an untrusted cache`
- `Git package verification ignores an external attributes file from local config`
- `Git package relative imports cannot escape their checkout`
- `Git package cache path and pinned tree reject symlinks`
- `Explicit Git package fetch acquires only the locked commit and then becomes a no-op`
- `Git fetch rejects an unreachable pin and leaves only a confined staging directory`
- `Git fetch rejects a mismatched lock before creating staging or starting network`
- `Git fetch fails closed when a preexisting acquisition lock blocks stage creation`
- `Git fetch rejects unsafe commit trees before checkout`
- `Git fetch enforces per-blob size before checkout`
