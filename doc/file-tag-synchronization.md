<!--
  - SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
  - SPDX-License-Identifier: GPL-2.0-or-later
-->

# File tag synchronization

This document describes how the classic sync engine keeps the tags of a file on the server and in the local filesystem in step. It covers the data model, the reconcile rules, where the code runs in a sync run, and the rules that keep tag synchronization from removing data a user did not ask to remove. It closes with the review of the original pull request ([nextcloud/desktop#6400](https://github.com/nextcloud/desktop/pull/6400)) and the work that is still open.

Synchronizing tag colors is out of scope. Colors that macOS keeps next to a tag are preserved, but never sent to the server or read from it.

## Goals and non-goals

Goals:

- A tag added or removed on one side appears or disappears on the other side.
- No tag is ever removed on either side unless the user removed it on the other side after both sides last agreed.
- Data the client cannot represent (macOS tag colors, tags with characters a platform cannot store, tags the client cannot change on the server) is left untouched.
- The feature costs nothing when it is switched off.

Non-goals for this change:

- Windows. The client has no local tag storage there, so tag synchronization does nothing on Windows.
- The macOS File Provider engine. It does not use the classic sync engine.
- Assigning or removing server *system tags* (see [Server side](#server-side)).
- Noticing server-side tag changes without a remote discovery of the parent folder (see [Limitations](#limitations)).

## Where tags live

### Server side

The Nextcloud server has two independent kinds of tags, both readable with a PROPFIND:

| Kind | WebDAV property | Can the client change it? |
| --- | --- | --- |
| Private tags (per user, `OC\Tags`) | `{http://owncloud.org/ns}tags`, a list of `<oc:tag>` elements | Yes, with a PROPPATCH of `oc:tags`. The server **replaces** the whole list: every private tag that is not in the request is removed. The favorite marker is excluded from the list and is never touched. |
| System tags (collaborative tags, shown in the Files web UI) | `{http://nextcloud.org/ns}system-tags`, a list of `<nc:system-tag>` elements with `oc:id`, `oc:can-assign`, `oc:user-visible`, `oc:user-assignable` and `nc:color` attributes | Not with PROPPATCH. The server assigns and removes them through the `systemtags-relations` collection, which this change does not use yet. |

Server tag names are compared case-insensitively: tagging a file with `work` reuses an existing tag named `Work`.

The client treats the union of both lists as "the remote tags of the file". It writes only private tags, so:

- a tag that appears only locally is added to the private tags;
- a tag that has to be removed is removed from the private tags only;
- a system tag cannot be removed by the client. If the user removes it locally, the next reconcile puts it back on the local file.

Changing tags does not change the etag of the file or its folder. The client therefore only sees remote tag changes when it lists the parent folder for another reason.

### Local side

| Platform | Storage | Format |
| --- | --- | --- |
| Linux | Extended attribute `user.xdg.tags` ([freedesktop.org common extended attributes](https://www.freedesktop.org/wiki/CommonExtendedAttributes/)), used by Dolphin and Baloo | Comma-separated UTF-8 list. Entries are trimmed and empty entries are dropped when read. |
| macOS | Extended attribute `com.apple.metadata:_kMDItemUserTags`, used by Finder | Binary property list holding an array of strings. Each string is a tag name, optionally followed by a newline and a color index, for example `Work\n4`. |
| Windows and other platforms | None | Tag synchronization does nothing. |

On macOS the client reads and writes the attribute itself instead of using `NSURLTagNamesKey`. That API only deals in names, so writing through it could drop the color index of tags that stay on the file. When the client writes tags it keeps every existing entry whose name stays, byte for byte and in its original order, and appends new tags as bare names. The legacy color label in `com.apple.FinderInfo` is not touched.

A tag is *storable locally* when the platform can represent it without changing it:

- it is not empty and contains no line break;
- on Linux, it contains no comma and has no leading or trailing whitespace.

A remote tag that is not storable locally is never written to the local file and its absence there is never treated as a local removal.

## Data model

The metadata database keeps the last tag set both sides agreed on in the `tagList` column of the `metadata` table. This is the *base* of a three-way merge.

- `NULL` means there is no agreed set yet. This is the state after an upgrade, for new files, and after a rename or move (the record of the new path starts without a base).
- An empty string means both sides agreed on "no tags".
- Otherwise it holds the sorted tag names joined with `\n`.

Only tag synchronization writes the base, through `SyncJournalDb::setFileTagBase()`. `SyncJournalDb::setFileRecord()` replaces the whole row for other reasons (an upload, a download, a metadata update) and copies the stored base into the new row instead of taking it from the in-memory record. A propagation step therefore cannot overwrite a newer base with an older value.

## Sync run integration

Tag synchronization is opt-in. It runs only when `syncFileTags=true` is set in the `[General]` section of the configuration file. The setting reaches the engine as `SyncOptions::_syncFileTags`. When it is off, no tag properties are requested, no extended attributes are read or written, and no tag-related network request is sent.

1. **Local discovery** reads the local tags of every regular file and directory it lists, in `DiscoverySingleLocalDirectoryJob`. A read error, an unsupported filesystem or an unsupported platform yields "unknown", which is different from "no tags".
2. **Remote discovery** adds `oc:tags` and `nc:system-tags` to the folder PROPFIND. `LsColXMLParser` extracts the tag names from the child elements instead of flattening the XML into a string, so names with markup characters survive.
3. **`ProcessDirectoryJob::processFile`** compares the local tags, the remote tags and the base. If anything differs, it records a `FileTagSyncJob::Candidate` for the path. Encrypted items, virtual files and symbolic links are skipped. Nothing is changed yet.
4. **Propagation** runs as usual. Before a download replaces a local file, the tag attribute of the old file is copied raw onto the downloaded file, so local tags and macOS colors survive the download.
5. **`FileTagSyncJob`** runs after propagation, before the final database commit of the sync run. It handles one candidate at a time, as described below. The sync run finishes when the job is done. Aborting the sync run aborts the job.

The job owns its network jobs and runs on the thread of the sync engine. It never outlives the sync run, so it never uses a deleted database or account.

### Handling one candidate

1. Read the database record. Skip the candidate if it no longer exists or has become encrypted or virtual (for example because the upload failed).
2. Read the local tags from the file. Skip the candidate if they are unknown.
3. Plan the change with the remote tags from the listing, if there are any. If the plan only changes the local file and the database, apply it without a network request.
4. Otherwise send a PROPFIND (depth 0) for `oc:tags` and `nc:system-tags` and plan again with the fresh answer. Planning with fresh remote tags keeps the window in which a change by someone else could be overwritten small.
5. If the private tags must change, send a PROPPATCH of `oc:tags` with the complete new list. `ProppatchJob` reports success only if the server answers 207 and every property in the response has a 2xx status. If it fails, stop: nothing is changed locally and the base stays as it is.
6. If the local tags must change, read them again first. If they changed since step 2, skip the local write; the next sync run handles the new state. Otherwise write them.
7. Update the base from the state that both sides actually have now (see [Updating the base](#updating-the-base)).

## Reconcile rules

`FileTagReconciler` holds the rules as pure functions. They take the base `B` (possibly unknown), the local tags `L`, and the remote private tags `P` and system tags `S`. `R` is `P ∪ S`.

### Preparation

- Remote tags that contain a line break or are empty are ignored. They stay in `P` untouched when the private tags are written.
- Every remote or base tag that is not storable locally is added to `L` before merging. The local side cannot express it, so it must not count as a local removal. Its fate depends on the remote side and the base alone.
- **Lost-tags guard:** if the file content was transferred in this sync run (uploaded or downloaded), `L` is empty and the base is not empty, the base is treated as unknown. Some applications save a file by writing a new file and renaming it over the old one, which drops all extended attributes. A file that loses all its tags at the moment its content changes is much more likely to be a side effect of that than a deliberate removal. Treating the base as unknown restores the tags locally instead of removing them from the server.

### Per-tag decision

For every tag in `L ∪ R ∪ B`:

| In L | In R | In B | Meaning | Result |
| --- | --- | --- | --- | --- |
| yes | yes | any | present on both sides | keep |
| yes | no | no | added locally | keep (add to server) |
| no | yes | no | added remotely | keep (add locally) |
| yes | no | yes | removed remotely | drop (remove locally) |
| no | yes | yes | removed locally | drop (remove from server) |
| no | no | yes | removed on both sides | drop |

When the base is unknown, a tag is kept if it is in `L` or `R`. With no agreed state there is no evidence that a missing tag was removed, so nothing is removed.

Every system tag is then added to the result, because the client cannot remove it from the server.

### Planned writes

- New local tags: the result, filtered to tags storable locally. Written only if they differ from `L` (without the tags added during preparation).
- New private tags: `(P − (R − result)) ∪ (result − R)`. Tags are removed only from `P` and only if the rules dropped them. Tags are added only if no remote list has them yet, so a system tag is never copied into the private tags. Sent only if the list differs from `P`.

### Updating the base

After the writes, the base is updated per tag from what both sides really have now: a tag present on both sides is in the new base, a tag absent on both sides is not, and for a tag where the sides still differ (because a write was skipped or failed) the old base entry is kept. With an unknown old base, the new base is the intersection of both sides.

This rule never needs a base that is newer than what both sides confirmed. If every write succeeded, the new base is the result.

## Safety invariants

The tests check each of these:

1. With an unknown base, no tag is removed on either side.
2. A tag is removed only if the base contains it and exactly one side no longer has it.
3. Unknown local tags (read error, unsupported filesystem, Windows) never lead to a remote change.
4. A failed or partially failed PROPPATCH leaves the local tags and the base unchanged.
5. A local change made while the job runs is not overwritten.
6. Private tags the client cannot represent locally are sent back unchanged in every PROPPATCH. System tags are never removed and never duplicated into the private tags.
7. On macOS, the color index of a tag that stays on a file is preserved. On download, the tag attribute is carried over from the replaced file.
8. A file that loses all tags at the moment its content is transferred gets them back instead of losing them on the server.
9. With the feature switched off, no tag-related request is sent and no extended attribute is written.

## Change detection

- **Local changes.** On Linux the inotify watch already includes `IN_ATTRIB`, which is reported for extended attribute changes. On macOS the folder watcher adds `kFSEventStreamEventFlagItemXattrMod` to the events it reacts to while tag synchronization is on. `Folder::slotWatchedPathChanged` does not discard a notification as spurious when the local tags of the file differ from its base.
- **Remote changes.** Remote tags are seen whenever the parent folder is listed during remote discovery, which happens when anything in it changed or during a full remote discovery. Changing only tags on the server is not seen until then.

## Limitations

- Remote tag changes without any other change in the folder are noticed late, as described above. A server-side "metadata etag" that changes with the tags would fix this and needs a server change.
- System tags cannot be removed or assigned by the client yet. Using the `systemtags-relations` collection would allow it for tags with `can-assign=true`, and would make tags created on the desktop visible in the Files web UI. This is the most important follow-up, because private tags are not shown in the current Files web UI.
- Removing the last private tag sends an empty `oc:tags` element. The server's `TagList` parser returns `null` for an empty element, which the PROPPATCH handler may not accept. The client then treats the request as failed and changes nothing, so the tag stays on both sides. This needs to be checked against a live server.
- Tags are compared case-sensitively on the client, but the server reuses an existing tag that differs only in case. A local `work` next to a remote `Work` converges to the server's spelling after two sync runs.
- With two clients changing the private tags of the same file at the same moment, the later PROPPATCH wins for the tags both changed. The window is the time between step 4 and step 5 of [Handling one candidate](#handling-one-candidate).
- Virtual files are skipped until they are hydrated.

## Review of the original pull request

The original implementation ([nextcloud/desktop#6400](https://github.com/nextcloud/desktop/pull/6400)) was closed without being merged. Its three-way-merge idea is kept, but the following problems had to be fixed before the change could be considered for production. The most serious ones could remove tags without the user asking for it.

| Problem in #6400 | Consequence | Fix |
| --- | --- | --- |
| `SyncFileItem::_tagList` copied the server tags into the database whenever a file was propagated. | The base no longer matched what the local side had. A tag added on the server then looked like a local removal and was removed from the server. | Only tag synchronization writes the base, and `setFileRecord()` preserves it. |
| No local tag storage on Windows, and on Linux a read error or an attribute larger than 4096 bytes read as "no tags". | Every remote tag looked locally removed and was removed from the server. | Local tags are optional; "unknown" disables tag synchronization for the file. |
| A failed local write (read-only file, unsupported filesystem) left the base behind while propagation later wrote the server tags into it. | Same as above: the remote tags were removed. | The base is updated per tag from what both sides really have. |
| PROPPATCH and PROPFIND used the path relative to the sync folder instead of the server path. | For a sync folder that is not the server root, the tags of a different file (or none) were changed. | The remote folder path is prepended. |
| Tag names were inserted into the PROPPATCH body without XML escaping, and the listing flattened the tag XML into a string that was parsed again. | Names with `&` or `<` broke the request or the parsing. | Tag names are escaped; the listing parser extracts names directly. |
| The PROPPATCH sent the union of private and system tags as private tags. | Every system tag was duplicated into the private tags. | Only additions that are on no remote list are sent. |
| Tags were written back after a download from the database copy of the server tags. | Local tags added since the last sync, and macOS colors, were lost. | The tag attribute of the replaced file is copied raw onto the downloaded file. |
| macOS tags were written through `kCFURLTagNamesKey`. | Color indexes could be lost. | The attribute is read and written directly and existing entries are kept. |
| Network jobs started during discovery from a process-wide singleton, with captured raw pointers to the database. | Jobs could outlive the sync run and the folder, and their database writes raced with propagation. | `FileTagSyncJob` is owned by the sync engine and runs after propagation. |
| `ProppatchJob` treated every 207 response as success. | A rejected property counted as written. | Every property status in the response is checked. |
| `FileSystem::fileChanged()` compared tags. | Upload and dehydration checks reported a changed file for a tag change. | Reverted; only the watcher's spurious-notification check looks at tags. |
| `kFSEventStreamEventFlagItemXattrMod` was passed as a stream creation flag. | Undefined creation flag; xattr events were still not handled. | The flag is added to the handled event flags, only when the feature is on. |
| No tests; inconsistent code style; `printf` debugging output. | Not mergeable (maintainer review). | Unit and integration tests; clang-format; logging categories. |
| Always on, with two extra properties in every folder listing. | Changed user data on upgrade with no way to opt out. | Opt-in setting. |

## Tests

- `test/testfiletags.cpp` covers the reconcile rules (every row of the table, unknown base, system tags, tags that are not storable locally, the lost-tags guard, base updates after partial failure), the Linux and macOS attribute encodings including color preservation, and real `user.xdg.tags` reads and writes on Linux.
- `test/testsyncfiletags.cpp` runs whole sync runs against the fake server of `syncenginetestutils`: local and remote additions and removals, upgrade without a base, a sync folder below the server root, PROPPATCH failures, system tags, escaping, downloads that keep local tags, and the switched-off case.

## Validating on a live server

1. Set `syncFileTags=true` in the `[General]` section of `nextcloud.cfg` and restart the client.
2. On Linux, tag a synced file in Dolphin (or run `setfattr -n user.xdg.tags -v "red,project" file`). On macOS, tag it in Finder and give one tag a color.
3. After the next sync run, check the private tags with `curl -u user -X PROPFIND -H "Depth: 0" --data '<d:propfind xmlns:d="DAV:" xmlns:oc="http://owncloud.org/ns"><d:prop><oc:tags/></d:prop></d:propfind>' https://server/remote.php/dav/files/user/path/to/file`.
4. Add a private tag with a PROPPATCH or another client, change any file in the same folder, and check that the tag appears locally. On macOS, check that the colored tag kept its color.
5. Remove one tag locally and check that it disappears on the server; remove the last tag and check what the server answers (see [Limitations](#limitations)).
