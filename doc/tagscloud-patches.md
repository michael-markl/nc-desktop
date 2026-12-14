<!--
  - SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
  - SPDX-License-Identifier: GPL-2.0-or-later
-->

# The Tagscloud patch series

Tagscloud is the Nextcloud desktop client with a series of commits on top. The `stable` branch is
always an upstream release tag, such as `v35.0.6`, followed by that series and nothing else. When
upstream releases a new version, the series is rebased onto the new tag, so the history of `stable`
is rewritten then. Release tags (`v<version>`) keep pointing to the commits they were built from.

To see the series on top of the upstream release that `stable` is based on (`VERSION.cmake` says
which one):

```bash
git fetch https://github.com/nextcloud/desktop.git tag v35.0.6
git log --oneline v35.0.6..origin/stable
```

## The commits

The series is ordered from the most general to the most fork-specific, so that the first commits
can be offered to upstream on their own and later commits build on earlier ones.

**Fixes that are not specific to Tagscloud.** Each of them could go to upstream as it is; once
upstream has it, it drops out of the series at the next rebase.

| Commit | What it does |
| --- | --- |
| `fix(gui): give the tray's sync status helper its own name` | Removes a name clash that breaks unity builds when GUI sources are added. |
| `test: pad fake file IDs to eight digits like the server` | Makes the fake server format file IDs like the real one, so tests do not fail at random. |
| `fix: keep a sync journal that another program has locked` | Leaves a sync journal alone that another client has locked, instead of deleting it as broken. |

**Tag synchronization.** The reason the fork exists; see [tag-synchronization.md](tag-synchronization.md).

| Commit | What it does |
| --- | --- |
| `feat: synchronize local file tags with the personal tags app` | Keeps local file tags in step with the personal tags server app. |
| `feat(gui): show and configure tag synchronization per account` | Adds the "Tags" panel to the account settings. |
| `feat: keep tags the server rejects local and report them` | Lists local tags the server cannot take, with the reason. |
| `feat: synchronize system tags as local "shared/" and "hidden/" tags` | Adds system tags, with the systemtags_sync server app. |

**The fork itself.**

| Commit | What it does |
| --- | --- |
| `ci: build and test the fork on its own branches` | "Tagscloud build" for Linux and "Tagscloud macOS", with compiler caches. Upstream's own workflows stay unchanged. |
| `feat: brand the client as Tagscloud` | Own name, IDs, icons and colour, so it installs next to the official client. |
| `feat: ask to quit the Nextcloud client after taking over its folders` | The takeover notice after importing the official client's setup. |
| `ci: release Tagscloud from a manual workflow` | The "Tagscloud release" workflow. |
| `ci: check daily for new upstream releases` | The "Tagscloud upstream check" workflow. |
| `feat: check for updates from the Tagscloud release feed` | The updater, its feeds on GitHub Pages and their signing. |
| `feat: ship tagscloudcmd in the Linux AppImage` | `tagscloudcmd` in the AppImage, started with `<AppImage> cmd`. |
| `docs: describe Tagscloud in the README` | The README and this document. |

## Keeping the series clean

- **One topic per commit.** A later fix of a commit is folded into that commit instead of being
  added on top; the commit message then describes the result, not how it came about.
- **Pull requests are merged as usual,** which puts merge commits and new commits on top of the
  series. At the next rebase onto an upstream release they are folded into the series: a fix into
  the commit it fixes, anything new as a commit of its own in the group it belongs to.
- **Files are changed where upstream will not.** New behaviour goes into new files where possible,
  and the fork's CI lives in its own workflows, so that upstream changes rarely conflict with the
  series. When upstream adds an equivalent of something the series does, the series switches to
  upstream's version, as it did for the Sparkle key setting `APPLICATION_SPARKLE_PUBLIC_ED_KEY`.
- **Rebasing onto a new release** happens on a `ci/upstream-v<version>` branch, which the daily
  upstream check creates. `git range-diff` shows what changed in each commit:

  ```bash
  git range-diff v35.0.5..<old stable> v35.0.6..<new stable>
  ```

  `stable` moves to the new series only once both CI workflows pass on it.
