/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "filetags.h"

#include <QFile>
#include <QLoggingCategory>
#include <QSet>

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
#include <cerrno>
#include <sys/xattr.h>
#endif

#ifdef Q_OS_MACOS
#include <CoreFoundation/CoreFoundation.h>

#include <memory>
#include <type_traits>
#endif

using namespace Qt::StringLiterals;

namespace OCC
{

Q_LOGGING_CATEGORY(lcFileTags, "nextcloud.sync.filetags", QtInfoMsg)

namespace
{

constexpr auto xdgTagSeparator = ',';
constexpr auto macEntryColorSeparator = u'\n';

bool containsLineBreakOrNul(const QString &tag)
{
    return tag.contains(u'\n') || tag.contains(u'\r') || tag.contains(QChar::Null);
}

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)

#ifdef Q_OS_LINUX
constexpr auto tagAttributeName = "user.xdg.tags";
constexpr auto attributeMissingError = ENODATA;

ssize_t getAttribute(const char *path, void *value, size_t size)
{
    return lgetxattr(path, tagAttributeName, value, size);
}

int setAttribute(const char *path, const void *value, size_t size)
{
    return lsetxattr(path, tagAttributeName, value, size, 0);
}

int removeAttribute(const char *path)
{
    return lremovexattr(path, tagAttributeName);
}
#else
constexpr auto tagAttributeName = "com.apple.metadata:_kMDItemUserTags";
constexpr auto attributeMissingError = ENOATTR;

ssize_t getAttribute(const char *path, void *value, size_t size)
{
    return getxattr(path, tagAttributeName, value, size, 0, XATTR_NOFOLLOW);
}

int setAttribute(const char *path, const void *value, size_t size)
{
    return setxattr(path, tagAttributeName, value, size, 0, XATTR_NOFOLLOW);
}

int removeAttribute(const char *path)
{
    return removexattr(path, tagAttributeName, XATTR_NOFOLLOW);
}
#endif

// The raw tag attribute of a file; std::nullopt inside means the file has none.
using RawAttribute = std::optional<QByteArray>;

// Returns std::nullopt if the attribute cannot be read.
std::optional<RawAttribute> readRawAttribute(const QString &path)
{
    const auto encodedPath = QFile::encodeName(path);

    // Retry if the attribute grows between the size query and the read.
    constexpr auto maxAttempts = 3;
    for (auto attempt = 0; attempt < maxAttempts; ++attempt) {
        const auto size = getAttribute(encodedPath.constData(), nullptr, 0);
        if (size < 0) {
            if (errno == attributeMissingError) {
                return RawAttribute{};
            }
            qCDebug(lcFileTags) << "Cannot read tags of" << path << "errno:" << errno;
            return {};
        }

        auto value = QByteArray(size, Qt::Uninitialized);
        const auto readSize = getAttribute(encodedPath.constData(), value.data(), value.size());
        if (readSize >= 0) {
            value.resize(readSize);
            return RawAttribute{value};
        }
        if (errno == attributeMissingError) {
            return RawAttribute{};
        }
        if (errno != ERANGE) {
            qCDebug(lcFileTags) << "Cannot read tags of" << path << "errno:" << errno;
            return {};
        }
    }

    qCWarning(lcFileTags) << "Tags of" << path << "kept changing while being read";
    return {};
}

bool writeRawAttribute(const QString &path, const QByteArray &value)
{
    const auto encodedPath = QFile::encodeName(path);
    if (value.isEmpty()) {
        if (removeAttribute(encodedPath.constData()) == 0 || errno == attributeMissingError) {
            return true;
        }
    } else if (setAttribute(encodedPath.constData(), value.constData(), value.size()) == 0) {
        return true;
    }

    qCWarning(lcFileTags) << "Cannot write tags of" << path << "errno:" << errno;
    return false;
}

#endif

#ifdef Q_OS_MACOS

struct CFReleaser {
    void operator()(CFTypeRef object) const
    {
        if (object) {
            CFRelease(object);
        }
    }
};

template<typename CFRef>
using CFPointer = std::unique_ptr<std::remove_pointer_t<CFRef>, CFReleaser>;

// Returns std::nullopt if @p data is not an array of strings, so unknown content is never overwritten.
std::optional<QStringList> decodeMacTagEntries(const QByteArray &data)
{
    const auto cfData = CFPointer<CFDataRef>(
        CFDataCreateWithBytesNoCopy(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(data.constData()), data.size(), kCFAllocatorNull));
    if (!cfData) {
        return {};
    }

    const auto propertyList =
        CFPointer<CFPropertyListRef>(CFPropertyListCreateWithData(kCFAllocatorDefault, cfData.get(), kCFPropertyListImmutable, nullptr, nullptr));
    if (!propertyList || CFGetTypeID(propertyList.get()) != CFArrayGetTypeID()) {
        return {};
    }

    const auto array = static_cast<CFArrayRef>(propertyList.get());
    auto entries = QStringList{};
    const auto count = CFArrayGetCount(array);
    for (auto index = CFIndex{0}; index < count; ++index) {
        const auto value = CFArrayGetValueAtIndex(array, index);
        if (!value || CFGetTypeID(value) != CFStringGetTypeID()) {
            return {};
        }
        entries.append(QString::fromCFString(static_cast<CFStringRef>(value)));
    }
    return entries;
}

QByteArray encodeMacTagEntries(const QStringList &entries)
{
    const auto array = CFPointer<CFMutableArrayRef>(CFArrayCreateMutable(kCFAllocatorDefault, entries.size(), &kCFTypeArrayCallBacks));
    if (!array) {
        return {};
    }
    for (const auto &entry : entries) {
        const auto string = CFPointer<CFStringRef>(entry.toCFString());
        CFArrayAppendValue(array.get(), string.get());
    }

    const auto data = CFPointer<CFDataRef>(CFPropertyListCreateData(kCFAllocatorDefault, array.get(), kCFPropertyListBinaryFormat_v1_0, 0, nullptr));
    if (!data) {
        return {};
    }
    return QByteArray(reinterpret_cast<const char *>(CFDataGetBytePtr(data.get())), CFDataGetLength(data.get()));
}

#endif

}

namespace FileTags
{

bool isLocalStorageSupported()
{
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return true;
#else
    return false;
#endif
}

QStringList normalized(QStringList tags)
{
    for (auto &tag : tags) {
        tag = tag.normalized(QString::NormalizationForm_C);
    }
    tags.removeAll(QString{});
    tags.removeDuplicates();
    tags.sort(Qt::CaseSensitive);
    return tags;
}

bool isStorableAsXdgTag(const QString &tag)
{
    return !tag.isEmpty() && !containsLineBreakOrNul(tag) && !tag.contains(QLatin1Char(xdgTagSeparator)) && tag == tag.trimmed();
}

bool isStorableAsMacTag(const QString &tag)
{
    return !tag.isEmpty() && !containsLineBreakOrNul(tag);
}

bool isStorableLocally(const QString &tag)
{
#if defined(Q_OS_LINUX)
    return isStorableAsXdgTag(tag);
#elif defined(Q_OS_MACOS)
    return isStorableAsMacTag(tag);
#else
    Q_UNUSED(tag)
    return false;
#endif
}

QStringList parseXdgTags(const QByteArray &value)
{
    auto data = value;
    while (data.endsWith('\0')) {
        data.chop(1);
    }

    auto tags = QStringList{};
    const auto parts = data.split(xdgTagSeparator);
    for (const auto &part : parts) {
        const auto tag = QString::fromUtf8(part).trimmed();
        if (!tag.isEmpty()) {
            tags.append(tag);
        }
    }
    return normalized(tags);
}

QByteArray formatXdgTags(const QStringList &tags)
{
    return tags.join(QLatin1Char(xdgTagSeparator)).toUtf8();
}

QString tagNameFromMacEntry(const QString &entry)
{
    const auto separatorIndex = entry.indexOf(macEntryColorSeparator);
    return (separatorIndex < 0 ? entry : entry.left(separatorIndex)).normalized(QString::NormalizationForm_C);
}

QStringList mergeMacTagEntries(const QStringList &existingEntries, const QStringList &tags)
{
    const auto wanted = QSet<QString>(tags.cbegin(), tags.cend());
    auto written = QSet<QString>{};
    auto entries = QStringList{};

    for (const auto &entry : existingEntries) {
        const auto name = tagNameFromMacEntry(entry);
        if (wanted.contains(name) && !written.contains(name)) {
            entries.append(entry);
            written.insert(name);
        }
    }
    for (const auto &tag : tags) {
        if (!written.contains(tag)) {
            entries.append(tag);
            written.insert(tag);
        }
    }
    return entries;
}

std::optional<QStringList> readLocalTags(const QString &path)
{
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    const auto attribute = readRawAttribute(path);
    if (!attribute) {
        return {};
    }
    if (!*attribute) {
        return QStringList{};
    }
#ifdef Q_OS_LINUX
    return parseXdgTags(**attribute);
#else
    const auto entries = decodeMacTagEntries(**attribute);
    if (!entries) {
        qCWarning(lcFileTags) << "Unknown tag format in" << path;
        return {};
    }
    auto tags = QStringList{};
    for (const auto &entry : *entries) {
        tags.append(tagNameFromMacEntry(entry));
    }
    return normalized(tags);
#endif
#else
    Q_UNUSED(path)
    return {};
#endif
}

bool writeLocalTags(const QString &path, const QStringList &tags)
{
    const auto tagsToWrite = normalized(tags);

#if defined(Q_OS_LINUX)
    return writeRawAttribute(path, formatXdgTags(tagsToWrite));
#elif defined(Q_OS_MACOS)
    const auto attribute = readRawAttribute(path);
    if (!attribute) {
        return false;
    }
    auto existingEntries = QStringList{};
    if (*attribute) {
        const auto entries = decodeMacTagEntries(**attribute);
        if (!entries) {
            qCWarning(lcFileTags) << "Not overwriting tags in unknown format in" << path;
            return false;
        }
        existingEntries = *entries;
    }

    const auto entries = mergeMacTagEntries(existingEntries, tagsToWrite);
    if (entries.isEmpty()) {
        return writeRawAttribute(path, {});
    }
    const auto value = encodeMacTagEntries(entries);
    if (value.isEmpty()) {
        qCWarning(lcFileTags) << "Cannot encode tags of" << path;
        return false;
    }
    return writeRawAttribute(path, value);
#else
    Q_UNUSED(path)
    return false;
#endif
}

bool copyLocalTags(const QString &sourcePath, const QString &targetPath)
{
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    const auto attribute = readRawAttribute(sourcePath);
    if (!attribute) {
        return false;
    }
    if (!*attribute || (*attribute)->isEmpty()) {
        return true;
    }
    return writeRawAttribute(targetPath, **attribute);
#else
    Q_UNUSED(sourcePath)
    Q_UNUSED(targetPath)
    return true;
#endif
}

}

}
