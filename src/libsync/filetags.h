/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "owncloudlib.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <optional>

namespace OCC
{

/**
 * @brief Read and write the tags of local files.
 *
 * Linux keeps tags in the `user.xdg.tags` extended attribute, macOS in
 * `com.apple.metadata:_kMDItemUserTags`. Other platforms have no tag storage.
 * See doc/tag-synchronization.md.
 */
namespace FileTags
{

/** @brief Whether this platform has local tag storage. */
OWNCLOUDSYNC_EXPORT bool isLocalStorageSupported();

/** @brief Convert tag names to Unicode NFC, sort and de-duplicate them; empty names are dropped. */
OWNCLOUDSYNC_EXPORT QStringList normalized(QStringList tags);

/** @brief Whether this platform can store @p tag unchanged in a local file. */
OWNCLOUDSYNC_EXPORT bool isStorableLocally(const QString &tag);

/**
 * @brief Read the tags of a local file or directory.
 *
 * Returns an empty list if the file has no tags, and std::nullopt if the tags
 * cannot be read (unsupported platform or filesystem, I/O error, unknown format).
 */
OWNCLOUDSYNC_EXPORT std::optional<QStringList> readLocalTags(const QString &path);

/**
 * @brief Replace the tags of a local file or directory with @p tags.
 *
 * On macOS, existing entries for tags that stay are kept with their color.
 * Callers pass only tags they read from the file or that are storable locally.
 */
OWNCLOUDSYNC_EXPORT bool writeLocalTags(const QString &path, const QStringList &tags);

/**
 * @brief Copy the raw tag attribute of @p sourcePath onto @p targetPath.
 *
 * Does nothing and returns true if the source has no tags.
 */
OWNCLOUDSYNC_EXPORT bool copyLocalTags(const QString &sourcePath, const QString &targetPath);

/** @brief Split a `user.xdg.tags` value into tag names. */
OWNCLOUDSYNC_EXPORT QStringList parseXdgTags(const QByteArray &value);

/** @brief Join tag names into a `user.xdg.tags` value. */
OWNCLOUDSYNC_EXPORT QByteArray formatXdgTags(const QStringList &tags);

/** @brief Whether @p tag survives a round trip through `user.xdg.tags`. */
OWNCLOUDSYNC_EXPORT bool isStorableAsXdgTag(const QString &tag);

/** @brief Whether @p tag survives a round trip through a macOS tag entry. */
OWNCLOUDSYNC_EXPORT bool isStorableAsMacTag(const QString &tag);

/** @brief Return the tag name, in NFC, of a macOS tag entry such as `Work\n4`. */
OWNCLOUDSYNC_EXPORT QString tagNameFromMacEntry(const QString &entry);

/**
 * @brief Build the macOS tag entries for @p tags from the @p existingEntries of a file.
 *
 * Entries of tags that stay are kept unchanged and in order, so their color is
 * preserved. New tags are appended without a color.
 */
OWNCLOUDSYNC_EXPORT QStringList mergeMacTagEntries(const QStringList &existingEntries, const QStringList &tags);

}

}
