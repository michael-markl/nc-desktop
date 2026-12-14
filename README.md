<!--
  - SPDX-FileCopyrightText: 2017 Nextcloud GmbH and Nextcloud contributors
  - SPDX-FileCopyrightText: 2011 Nextcloud GmbH and Nextcloud contributors
  - SPDX-License-Identifier: GPL-2.0-or-later
-->
# Tagscloud

Tagscloud is an unofficial fork of the [Nextcloud desktop client](https://github.com/nextcloud/desktop) that also synchronizes file tags, on Linux and macOS. It is not provided or supported by Nextcloud GmbH.

Apart from tags and a few fixes, Tagscloud syncs files like the Nextcloud desktop client it is based on. Each release is an upstream release plus a small series of changes on top.

## What it adds

- **Personal tags:** the tags of local files (Finder tags on macOS, `user.xdg.tags` as used by Dolphin on Linux) are kept in step with your personal tags on the server. They need the `personal_tags` server app.
- **Shared tags:** the server's system tags, the collaborative tags of the Files app, appear locally as `shared/Name`. Admins can opt in to hidden system tags as `hidden/Name`. They need the `systemtags_sync` server app.
- **Tags that stay local:** local tags the server cannot take are never removed. The settings list them with the reason and the files that have them.

Both server apps live in [advanced-tags-for-nextcloud](https://github.com/michael-markl/advanced-tags-for-nextcloud), which also has the end-to-end tests of the whole setup. Turn tag synchronization on per account in the settings, under "Tags". [`doc/tag-synchronization.md`](doc/tag-synchronization.md) describes how the client synchronizes tags.

## Downloads 🚀

Get the latest version from the [releases page](https://github.com/michael-markl/tagscloud-desktop/releases):

- **Linux:** `Tagscloud-<version>-x86_64.AppImage`. Make it executable, then start it. It also holds the command-line client `tagscloudcmd`: run `./Tagscloud-<version>-x86_64.AppImage cmd --help`.
- **macOS on Apple silicon:** `Tagscloud-<version>.dmg`. Drag Tagscloud to Applications. The app is not notarized: on its first start, open it with right-click → Open, or allow it under System Settings → Privacy & Security.

There is no Windows version: Windows has no local tags that the client could synchronize.

`SHA256SUMS.txt` in each release holds the checksums of the files.

### Next to the Nextcloud desktop client

Tagscloud has its own name, configuration and identifiers, so it can be installed next to the official client. On its first start, it takes over the accounts and sync folders of an installed Nextcloud desktop client and tells you so. Then quit the Nextcloud desktop client and turn off its start at login, or uninstall it: two clients that sync the same folders get in each other's way.

### Updates

Tagscloud checks for new releases. On Linux it tells you about a new release and links to it. On macOS it downloads and installs the update itself, if the app is in `/Applications`; the update has to carry the signature of this project's release key.

## Versions and branches

A release is called `<upstream version>-tagscloud.<n>`, for example `35.0.5-tagscloud.2` for the second Tagscloud release based on the Nextcloud desktop client 35.0.5.

- **`stable`** is the upstream release tag plus the Tagscloud changes as a series of commits on top. It is rebased when a new upstream release comes out, so its history is rewritten then. [doc/tagscloud-patches.md](doc/tagscloud-patches.md) describes the commits and how the series is kept clean.
- **Releases** are made from `stable` with the "Tagscloud release" workflow. They are tagged `v<version>`.
- **Upstream releases** are checked daily by the "Tagscloud upstream check" workflow, which rebases the series onto a new release on a `ci/upstream-v<version>` branch and runs CI there.

## Reporting issues 🐛

Report problems with tag synchronization in [advanced-tags-for-nextcloud](https://github.com/michael-markl/advanced-tags-for-nextcloud/issues). Report problems that also happen with the official client [to the Nextcloud desktop client](https://github.com/nextcloud/desktop/issues), and only if you can reproduce them there.

## Building 🛠️

Tagscloud builds like the Nextcloud desktop client; see its [README](https://github.com/nextcloud/desktop#readme) for the requirements and the [macOS development guide](./doc/macOS-development.md). In short:

```bash
git clone https://github.com/michael-markl/tagscloud-desktop.git
cmake -S tagscloud-desktop -B build -DCMAKE_PREFIX_PATH=<dependencies> -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INSTALL_PREFIX=. -DNEXTCLOUD_DEV=ON
cmake --build build
```

With `NEXTCLOUD_DEV`, the build is called TagscloudDev and can run next to an installed Tagscloud.

To test against a server with the two apps, see `e2e/run.sh` in [advanced-tags-for-nextcloud](https://github.com/michael-markl/advanced-tags-for-nextcloud): it starts such a server in Docker.

## License 📜

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
    or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License
    for more details.
