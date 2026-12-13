<!--
  - SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
  - SPDX-License-Identifier: GPL-2.0-or-later
-->

# Tag synchronization

This document describes how the classic sync engine keeps the local tags of synced files (Dolphin on Linux, Finder on macOS) in step with the user's *personal tags* on the server, and with the server's *system tags* (see [System tags](#system-tags)). Personal tags are stored by the [personal tags server app](https://github.com/michael-markl/advanced-tags-for-nextcloud), which also shows them in the Files web interface. The document covers the server API the client uses, where the code runs in a sync run, the reconcile rules, and the rules that keep tag synchronization from removing data the user did not ask to remove.

Synchronizing tag colors is out of scope. Colors that macOS keeps next to a tag are preserved, but never sent to the server or read from it.

## Goals and non-goals

Goals:

- A tag added or removed on one side appears or disappears on the other side.
- No tag is ever removed on either side unless the user removed it on the other side after both sides last agreed.
- Data the client cannot represent (macOS tag colors, tags with characters a platform cannot store, local tags the server cannot hold) is left untouched.
- A tag change on the server reaches the client without any file change, and without listing folders.
- The feature costs nothing on servers without the app.

Non-goals:

- Windows. The client has no local tag storage there, so tag synchronization does nothing on Windows.
- The macOS File Provider engine. It does not use the classic sync engine.
- The legacy private tags of the `oc:tags` WebDAV property. The client neither reads nor changes them.

## Where tags live

### Server side

The personal tags app keeps a set of tags per user and file, stored case-sensitively in Unicode NFC. A tag is at most 255 bytes of UTF-8, contains no line break, NUL character or comma, and does not start or end with whitespace: `user.xdg.tags` is a comma-separated list whose entries are trimmed, and MySQL ignores trailing spaces when comparing. The app announces itself with the capability

```json
"personal_tags": {"api-version": 1, "notify-push": true, "push-message": "personal_tags_changed"}
```

and offers these OCS endpoints below `ocs/v2.php/apps/personal_tags/api/v1/`:

| Endpoint | Purpose |
| --- | --- |
| `GET changes?since=<revision>&limit=<n>` | The change feed: files whose tags changed after a revision, with their current tags, in revision order, at most 500 per page. `410 Gone` if change records after `since` were purged. |
| `POST files/tags` with `{"fileIds": [...]}` | The tags of up to 1000 files. Files the user cannot access are left out of the answer. |
| `PATCH files/<fileId>/tags` with `{"add": [...], "remove": [...]}` | Adds and removes tags atomically and answers with the file's tags afterwards. Tags that are in neither list stay as they are. |

Every tag change increases a per-user revision counter. The app purges the change records of files that no longer have any tags after a while; records of tagged files stay, so a feed from revision 0 lists every tagged file. If notify_push is installed, the app sends `personal_tags_changed` to the user's clients after a change.

Changing tags does not change any ETag, so the client cannot learn about them from the ETag polling or a folder listing.

### Local side

| Platform | Storage | Format |
| --- | --- | --- |
| Linux | Extended attribute `user.xdg.tags` ([freedesktop.org common extended attributes](https://www.freedesktop.org/wiki/CommonExtendedAttributes/)), used by Dolphin and Baloo | Comma-separated UTF-8 list. Entries are trimmed and empty entries are dropped when read. |
| macOS | Extended attribute `com.apple.metadata:_kMDItemUserTags`, used by Finder | Binary property list holding an array of strings. Each string is a tag name, optionally followed by a newline and a color index, for example `Work\n4`. |
| Windows and other platforms | None | Tag synchronization does nothing. |

On macOS the client reads and writes the attribute itself instead of using `NSURLTagNamesKey`. That API only deals in names, so writing through it could drop the color index of tags that stay on the file. When the client writes tags it keeps every existing entry whose name stays, byte for byte and in its original order, and appends new tags as bare names. The legacy color label in `com.apple.FinderInfo` is not touched.

Tag names read from either attribute are converted to NFC, so a name that macOS stores decomposed matches the same name on the server.

A tag is *storable locally* when the platform can represent it without changing it:

- it is not empty and contains no line break;
- on Linux, it has no leading or trailing whitespace, which `user.xdg.tags` trims.

A tag is *manageable* when the server accepts it (see above). A local tag that is not manageable, such as a Finder tag with a comma or a trailing space, stays on the local file and is never sent; a remote tag that is not storable locally is never written to the local file, and its absence there is never treated as a local removal.

## Data model

The metadata database of each sync folder keeps:

- the **tag base** of each file in the `tagList` column of the `metadata` table: the tags both sides last agreed on. `NULL` means there is no agreed set yet, which is the state after an upgrade, for new files, and after a rename or move. An empty string means both sides agreed on "no tags". Otherwise it holds the sorted tag names joined with `\n`.
- the **local-only tags** of each file in the `localOnlyTags` column: its local tags the server would reject, joined with `\n`, or `NULL` if there are none.
- the **feed revision** the folder is synchronized to, under the key `personalTagsRevision` in the key-value store. 0 or no value means the folder never completed a feed.

Only tag synchronization writes the base and the local-only tags, through `SyncJournalDb::setFileTagBase()` and `SyncJournalDb::setFileLocalOnlyTags()`. `SyncJournalDb::setFileRecord()` replaces the whole row for other reasons (an upload, a download, a metadata update) and copies both stored columns into the new row instead of taking them from the in-memory record. A propagation step therefore cannot overwrite a newer base with an older value.

The feed reports numeric file IDs. The job turns one into the `oc:id` the journal stores (the ID padded to eight digits, followed by the server's instance ID) and finds its records with `SyncJournalDb::getFileRecordsByFileId()`. The sync engine takes the instance ID from the root folder's `oc:id` in each sync run's listing; without it, the job ignores the feed for that run and keeps the stored revision.

## Sync run integration

Tag synchronization runs when all of these hold:

- the server's capabilities announce API version 1 of the app (`PersonalTags::isAvailable()`);
- the platform can store local tags;
- the user has not turned it off for the account (`Account::syncPersonalTags()`, saved as `syncPersonalTags` in the account's section of the configuration file).

The client reads the server's capabilities when it connects to the server: when it starts, and when it reconnects after it lost the connection. A client that is running while the app is enabled or disabled notices only then.

These reach the engine as `SyncOptions::_syncPersonalTags`. When it is off, no extended attributes are read or written and no request to the app is sent.

1. **Local discovery** reads the local tags of every regular file and directory it lists, in `DiscoverySingleLocalDirectoryJob`. A read error yields "unknown", which is different from "no tags".
2. **`ProcessDirectoryJob::queueTagSync`** records the path as a candidate if, in an enabled namespace, the local tags or the listed system tags differ from the base (`TagSyncPlanner::needsReconcile`). Encrypted items, virtual files and symbolic links are skipped. Nothing is changed yet.
3. **Propagation** runs as usual. Before a download replaces a local file, the tag attribute of the old file is copied raw onto the downloaded file, so local tags and macOS colors survive the download.
4. **`TagSyncJob`** runs after propagation, before the final database commit of the sync run, on every sync run while the feature is on (the feed may have news even if discovery found nothing). The sync run finishes when the job is done. Aborting the sync run aborts the job.

The job is owned by the sync engine and runs on its thread. It never outlives the sync run, so it never uses a deleted database or account.

### What the job does

1. **Follow the feed** from the stored revision, page by page, collecting each reported file's current tags. On `410 Gone`, or with no stored revision, start a *full resync* from revision 0.
2. **Collect candidates:** every feed file that has a record in this folder's database (files of other folders or outside any sync folder are ignored), then every local candidate from discovery. In a full resync, also every file with a non-empty base that the feed did not report: the server has no tags for it, because the feed lists every tagged file.
3. **Look up** the server's tags of candidates the feed did not report, with batches of `POST files/tags`. A file the answer leaves out is skipped.
4. **Handle each candidate,** returning to the event loop in between:
   1. Read the database record and skip the file if it is gone, encrypted, virtual or a symbolic link.
   2. Read the local tags. If they are unknown, skip the file.
   3. Plan the change (see [Reconcile rules](#reconcile-rules)).
   4. If the server's tags must change, send `PATCH files/<id>/tags` with the additions and removals. On failure stop with this file: nothing is changed locally and the base stays. A `404` (the file is no longer accessible) skips the file.
   5. If the local tags must change, read them again first. If they changed since step 2, skip the local write; the next sync run handles the new state. Otherwise write them.
   6. Update the base from what both sides have now (see [Updating the base](#updating-the-base)).
5. **Store the revision** the feed reached. If a file that the feed reported failed, store the revision just before its change instead, so the next run fetches it again. If the feed itself failed, keep the stored revision.

Sending additions and removals instead of the whole list means that a change by another client between the lookup and the `PATCH` is only overwritten for the tags both changed.

### Noticing remote changes

- **notify_push:** `PushNotifications` emits `personalTagsChanged` when it receives the app's push message, with or without a JSON body. `FolderMan` schedules a sync of every folder of the account with tag synchronization on.
- **Polling:** when the periodic ETag check of a folder finds the ETag unchanged, `Folder::probePersonalTagChanges()` asks the feed for one change after the stored revision (`PersonalTags::probeChanges()`) and schedules a sync if there is one or the feed was purged.

### Settings and status

Each account's settings page has a "Tags" panel (`TagsSettingsPanel`), shown only while the account can synchronize some kind of tags on this computer. Its checkboxes turn personal tags, shared tags and, for admins, hidden tags on or off for that account only; each is shown only if the server supports that kind. Turning it on schedules a sync with a full local discovery, because local tags are not read while it is off.

Below the checkbox, the panel shows the account's `TagSyncStatus`. Every run of `TagSyncJob` reports a `TagSyncResult` (files changed locally and on the server, files that failed, and whether a feed or lookup request failed), which the sync engine emits as `tagSyncFinished`. The status keeps the latest result of each of the account's sync folders and shows the time of the newest run, the number of files changed in the latest runs, and a warning while any folder's latest run had problems. Changing the setting clears the results.

Local tags the server would reject stay local (see "Local side"), and the user is told about them. Only enabled kinds of tags count, each with its own rules: personal tags those of the personal tags app, `shared/` and `hidden/` tags those of system tags. When the job reads a file's local tags, it stores the rejected ones in the journal's `localOnlyTags` column; discovery also queues a file whose rejected tags differ from the stored ones, so adding only such a tag is noticed. At the end of every run, the job reports all of the folder's stored local-only tags with the files that have them. The status counts them, the panel then shows a button that opens `LocalOnlyTagsDialog`, which lists each tag with the reason the server rejects it (`TagSyncPlanner::problemOf()`) and the files that have it; activating a file shows it in the file manager.

### Noticing local changes

On Linux the inotify watch already includes `IN_ATTRIB`, which is reported for extended attribute changes. On macOS the folder watcher adds `kFSEventStreamEventFlagItemXattrMod` to the events it reacts to while the folder's account synchronizes personal tags. `Folder::slotWatchedPathChanged` does not discard a notification as spurious when the local tags of the file differ from its base, so the path is rediscovered.

## Reconcile rules

`TagReconciler` holds the rules as pure functions. They take the base `B` (possibly unknown), the local tags `L` and the remote tags `R`.

### Preparation

- Only manageable tags take part. Local tags that are not manageable are carried over into the new local tags unchanged.
- Every remote or base tag that is not storable locally is added to `L` before merging. The local side cannot express it, so it must not count as a local removal. Its fate depends on the remote side and the base alone.
- **Lost-tags guard:** if the file content was transferred in this sync run (uploaded or downloaded) and `L` lacks a tag of the base, the base is treated as unknown. Some applications save a file by writing a new file and renaming it over the old one, which drops all extended attributes. Tags missing at the moment the content changes are much more likely a side effect of that than a deliberate removal, so they are restored locally instead of removed from the server.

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

### Planned writes

- New local tags: the result filtered to tags storable locally, plus the local tags that are not manageable. Written only if they differ from the current local tags.
- Server: add `result − R`, remove `R − result`. Sent only if either is non-empty.

### Updating the base

After the writes, the base is updated per tag from what both sides really have now: a tag present on both sides is in the new base, a tag absent on both sides is not, and for a tag where the sides still differ (because a write was skipped) the old base entry is kept. Tags that the local side cannot store count as present locally exactly when the server has them. With an unknown old base, or one the lost-tags guard set aside, the new base is the intersection of both sides.

This rule never needs a base that is newer than what both sides confirmed. If every write succeeded, the new base is the result, and the next run plans no change.

## Safety invariants

The tests check each of these:

1. With an unknown base, no tag is removed on either side.
2. A tag is removed only if the base contains it and one side no longer has it.
3. Unknown local tags (read error, unsupported filesystem, Windows) never lead to a remote change.
4. A failed `PATCH` leaves the local tags and the base unchanged, and a feed change it belonged to is fetched again.
5. A local change made while the job runs is not overwritten.
6. Local tags the server cannot hold stay on the local file and are never sent. Remote tags the local side cannot store are never removed from the server because they are missing locally.
7. On macOS, the color index of a tag that stays on a file is preserved. On download, the tag attribute is carried over from the replaced file.
8. A file that loses tags at the moment its content is transferred gets them back instead of losing them on the server.
9. After a run in which every write succeeded, the next run plans no change.
10. With the feature off, no request to the app is sent and no extended attribute is written.

## System tags

The server's system tags (the collaborative tags of the Files app) are synchronized when the server has the system tags sync app, which adds a system tag ETag per file and folder (see [systemtags-sync.md](https://github.com/michael-markl/advanced-tags-for-nextcloud/blob/main/doc/systemtags-sync.md)). Local tags carry their kind in a prefix:

| Local tag | Server side |
| --- | --- |
| `Work` | personal tag `Work` |
| `shared/Work` | visible system tag `Work` |
| `hidden/Work` | hidden system tag `Work`; admins only, opt-in |

`TagSyncPlanner` splits a file's local tags by prefix, reconciles each namespace with `TagReconciler`, and carries the other namespaces' tags through unchanged. The tag base keeps one list in local form; each namespace updates only its part. Prefixes are recognized ignoring case and written in lower case, and system tag names compare ignoring case, with the server's spelling written locally.

- **Availability:** the app's capability must report API version 1 and `ready`, which it does once it has recorded the server's existing tag assignments (`occ systemtags_sync:repair`, or its daily background job). As for personal tags, the client notices this when it connects.
- **Settings:** `Account::syncSharedTags()` (default on) and `Account::syncHiddenTags()` (default off, needs shared tags and the app's `hidden-tags` capability) reach the engine as `SyncOptions::_syncSharedTags` and `_syncHiddenTags`. `nextcloudcmd` has `--shared-tags` and `--hidden-tags`.
- **Change detection:** listings request `nc:system-tags` and the app's ETags. The journal keeps a folder's system tag ETags (`systemTagsEtag`, `hiddenSystemTagsEtag` in `metadata`), written by `TagSyncJob` only after the folder's files were reconciled without errors; a folder whose stored values differ from the server's is listed again even if its normal ETag did not change. The periodic ETag check also compares the sync folder's values (`Folder::probeSystemTagChanges()`).
- **Server tags of files in unlisted folders** with local changes are read with one PROPFIND each.
- **Writing:** `PUT` and `DELETE` on `systemtags-relations/files/<fileid>/<tagid>`; a local `shared/` tag that does not exist on the server is created and assigned with `POST systemtags-relations/files/<fileid>`. Hidden tags are never created.
- **Permissions:** tags the user may not assign (`can-assign` false) are read-only: a local removal is undone. Local tags the server refuses (no permission, hidden tags that do not exist) stay local and are counted in the status as tags that could not be shared.
- **Limits:** system tag names longer than 64 bytes are never sent. Server tags that Linux cannot store (commas, leading or trailing spaces) are never written locally and never removed for being missing locally.

## Limitations

- Virtual files are skipped until they are hydrated.
- A file that is in several sync folders of the same account is handled by each folder's run; the second run finds nothing left to do.
- Without notify_push, a remote change is noticed at the next ETag check of the folder.
- Every tag change on the server schedules a sync of every folder of the account, including folders the changed file is not in. Such a run finds no changed files and ends after the feed.
- Tags are compared case-sensitively, like the server stores them. `Work` and `work` are two tags.

## Tests

- `test/testfiletags.cpp` covers the reconcile rules (every row of the table, unknown base, tags that are not manageable and why, or not storable locally, the lost-tags guard, base updates after partial failure, and an exhaustive check of the invariants for every combination of three tags), the Linux and macOS attribute encodings including color preservation, and real `user.xdg.tags` reads and writes on Linux.
- `test/testsyncpersonaltags.cpp` runs whole sync runs against `FakePersonalTagsServer`, an in-memory version of the app's API: local and remote additions and removals without ETag changes, concurrent changes, feed paging, a purged feed, failed feed, lookup and `PATCH` requests, inaccessible files, a sync folder below the server root, directories, downloads that keep local tags, local tags with outer whitespace that stay local (where they can be stored), reporting local-only tags, the change probe, and the switched-off case.
- `test/testcapabilities.cpp` and `test/testpushnotifications.cpp` cover the capability and the push message.
- `test/testtagsyncplanner.cpp` covers the namespaces: prefixes, case handling, tags each namespace's server rejects, read-only tags, hidden tags, separate bases, and a plan that reaches a fixed point; `test/testxmlparse.cpp` the parsing of `nc:system-tags` and the ETag properties.
- `test/testsyncsystemtags.cpp` runs whole sync runs against `FakeSystemTagsServer`: server tags appearing locally, a tag change without content change listing only the changed folder, local additions, removals and new tags, case handling, renames, read-only tags, forbidden creation, names the server rejects, hidden tags for admins, retries after failed requests, and personal and system tags side by side.
- `test/testtagsyncstatus.cpp` covers the status states and texts, including local-only tags; `test/testaccountsettings.cpp` the panel's visibility, checkboxes, status and the list of local-only tags; `test/testaccountmanager.cpp` saving and restoring the per-account setting.

## Validating on a live server

1. Install and enable the personal tags app on the server. For system tags, also install and enable the system tags sync app and run `occ systemtags_sync:repair` once. Optionally install notify_push.
2. Start the client with `--logdebug` and check that the log shows `nextcloud.sync.tags` messages after a sync run.
3. On Linux, tag a synced file in Dolphin (or run `setfattr -n user.xdg.tags -v "red,project" file`). On macOS, tag it in Finder and give one tag a color.
4. After the next sync run, check the tags in the Files web interface, or with `curl -u user -H "OCS-APIRequest: true" "https://server/ocs/v2.php/apps/personal_tags/api/v1/changes?since=0&limit=10&format=json"`.
5. Add a tag to the file in the Files web interface. With notify_push, a sync starts right away; without it, at the next ETag check. Check that the tag appears locally and that a colored tag kept its color on macOS.
6. Remove one tag locally and check that it disappears on the server; remove one in the web interface and check that it disappears locally.
