#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Tagscloud contributors
# SPDX-License-Identifier: GPL-2.0-or-later
"""Write the update feeds that Tagscloud clients check for new releases.

The feeds are static files served from GitHub Pages:

- linux.xml: the update information the Linux client reads. It only tells the
  user that a new release exists and links to its release page.
- appcast.xml: the Sparkle appcast the macOS client reads. It points to the disk
  image of the release, signed with the release's EdDSA key.

The client compares versions as MAJOR.MINOR.PATCH.BUILD. A release
X.Y.Z-tagscloud.N is built with BUILD = N, so a release with the same upstream
version but a higher N is still recognised as newer.
"""

import argparse
import base64
import email.utils
import os
import re
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path
from xml.sax.saxutils import escape, quoteattr

VERSION_PATTERN = re.compile(r"^(\d+)\.(\d+)\.(\d+)-tagscloud\.([1-9]\d*)$")

# DER prefix of an Ed25519 SubjectPublicKeyInfo; the 32 raw key bytes follow it.
ED25519_PUBLIC_KEY_DER_PREFIX = bytes.fromhex("302a300506032b6570032100")
ED25519_PUBLIC_KEY_SIZE = 32
# DER prefix of an Ed25519 PKCS #8 private key; the 32 byte seed follows it.
ED25519_PRIVATE_KEY_DER_PREFIX = bytes.fromhex("302e020100300506032b657004220420")
ED25519_SEED_SIZE = 32
PEM_PATTERN = re.compile(r"-----BEGIN PRIVATE KEY-----(.*?)-----END PRIVATE KEY-----", re.DOTALL)


class FeedError(Exception):
    pass


def bundle_version(version):
    """Return the MAJOR.MINOR.PATCH.BUILD version the client compares."""
    match = VERSION_PATTERN.match(version)
    if not match:
        raise FeedError(f"{version!r} is not a release version like 35.0.5-tagscloud.1")
    return ".".join(match.groups())


def private_key_pem(text):
    """Return the signing key as PEM.

    Accepts the PEM that openssl genpkey writes, also when its line breaks were lost, and the
    base64 key that Sparkle's generate_keys -x exports: the 32 byte seed, or in older versions
    the seed followed by the public key.
    """
    match = PEM_PATTERN.search(text)
    if match:
        body = "".join(match.group(1).split())
        try:
            der = base64.b64decode(body, validate=True)
        except ValueError as error:
            raise FeedError(f"the private key PEM does not hold valid base64: {error}") from error
    else:
        if "-----BEGIN" in text:
            raise FeedError("the private key is a PEM block, but not an unencrypted PKCS #8 private key "
                            "(-----BEGIN PRIVATE KEY-----)")
        try:
            raw = base64.b64decode("".join(text.split()), validate=True)
        except ValueError as error:
            raise FeedError("the private key is neither a PEM private key nor base64 "
                            f"({len(text.strip())} characters)") from error
        if len(raw) not in (ED25519_SEED_SIZE, 2 * ED25519_SEED_SIZE, 3 * ED25519_SEED_SIZE):
            raise FeedError(f"the private key is base64 of {len(raw)} bytes; an Ed25519 key has a 32 byte seed")
        # Sparkle's legacy export of 96 bytes is the 64 byte expanded secret key followed by the
        # public key, which openssl cannot import.
        if len(raw) == 3 * ED25519_SEED_SIZE:
            raise FeedError("the private key is Sparkle's legacy 96 byte export; export it again with a "
                            "current generate_keys -x")
        der = ED25519_PRIVATE_KEY_DER_PREFIX + raw[:ED25519_SEED_SIZE]
    body = base64.b64encode(der).decode("ascii")
    lines = "\n".join(body[i:i + 64] for i in range(0, len(body), 64))
    return f"-----BEGIN PRIVATE KEY-----\n{lines}\n-----END PRIVATE KEY-----\n"


def sign(path, private_key_file):
    """Return the base64 Ed25519 signature of a file, as Sparkle expects it."""
    with tempfile.TemporaryDirectory() as directory:
        key_file = Path(directory, "private.pem")
        key_file.touch(mode=0o600)
        key_file.write_text(private_key_pem(Path(private_key_file).read_text()))
        result = subprocess.run(
            ["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", key_file, "-in", path],
            capture_output=True,
        )
    if result.returncode != 0:
        raise FeedError(f"could not sign {path}: {result.stderr.decode(errors='replace').strip()}")
    return base64.b64encode(result.stdout).decode("ascii")


def verify(path, signature, public_key):
    """Check a signature against the base64 public key that the app carries."""
    try:
        raw_key = base64.b64decode(public_key, validate=True)
    except ValueError as error:
        raise FeedError(f"the public key is not valid base64: {error}") from error
    if len(raw_key) != ED25519_PUBLIC_KEY_SIZE:
        raise FeedError(f"the public key has {len(raw_key)} bytes, an Ed25519 key has {ED25519_PUBLIC_KEY_SIZE}")

    der = base64.b64encode(ED25519_PUBLIC_KEY_DER_PREFIX + raw_key).decode("ascii")
    pem = f"-----BEGIN PUBLIC KEY-----\n{der}\n-----END PUBLIC KEY-----\n"
    with tempfile.TemporaryDirectory() as directory:
        key_file = Path(directory, "public.pem")
        key_file.write_text(pem)
        signature_file = Path(directory, "signature")
        signature_file.write_bytes(base64.b64decode(signature))
        result = subprocess.run(
            ["openssl", "pkeyutl", "-verify", "-pubin", "-rawin",
             "-inkey", key_file, "-sigfile", signature_file, "-in", path],
            capture_output=True,
        )
    if result.returncode != 0:
        raise FeedError("the signature does not match the public key in the app; "
                        "the signing key and the app's public key belong to different key pairs")


def linux_feed(version, repository):
    release_page = f"https://github.com/{repository}/releases/tag/v{version}"
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        "<owncloudclient>\n"
        f"  <version>{bundle_version(version)}</version>\n"
        f"  <versionstring>Tagscloud {escape(version)}</versionstring>\n"
        f"  <web>{escape(release_page)}</web>\n"
        "</owncloudclient>\n"
    )


def appcast(version, repository, disk_image, signature, minimum_macos, published):
    release_page = f"https://github.com/{repository}/releases/tag/v{version}"
    download = f"https://github.com/{repository}/releases/download/v{version}/{Path(disk_image).name}"
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">\n'
        "  <channel>\n"
        "    <title>Tagscloud</title>\n"
        f"    <link>{escape(f'https://github.com/{repository}/releases')}</link>\n"
        "    <description>Tagscloud releases</description>\n"
        "    <language>en</language>\n"
        "    <item>\n"
        f"      <title>Tagscloud {escape(version)}</title>\n"
        f"      <link>{escape(release_page)}</link>\n"
        f"      <sparkle:version>{bundle_version(version)}</sparkle:version>\n"
        f"      <sparkle:shortVersionString>{escape(version)}</sparkle:shortVersionString>\n"
        f"      <sparkle:minimumSystemVersion>{escape(minimum_macos)}</sparkle:minimumSystemVersion>\n"
        f"      <pubDate>{email.utils.format_datetime(published)}</pubDate>\n"
        f"      <enclosure url={quoteattr(download)} length=\"{os.path.getsize(disk_image)}\""
        f" type=\"application/octet-stream\" sparkle:edSignature={quoteattr(signature)}/>\n"
        "    </item>\n"
        "  </channel>\n"
        "</rss>\n"
    )


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--version", required=True, help="release version, e.g. 35.0.5-tagscloud.1")
    parser.add_argument("--repository", required=True, help="GitHub repository, e.g. owner/name")
    parser.add_argument("--disk-image", required=True, help="the macOS disk image of the release")
    parser.add_argument("--private-key", required=True,
                        help="file with the Ed25519 signing key, as PEM or as Sparkle's base64 export")
    parser.add_argument("--public-key", required=True, help="base64 public key the app carries (SUPublicEDKey)")
    parser.add_argument("--minimum-macos", required=True, help="oldest macOS version the release runs on")
    parser.add_argument("--published", help="publication time in ISO 8601; defaults to now")
    parser.add_argument("--output", required=True, help="directory to write linux.xml and appcast.xml to")
    options = parser.parse_args(arguments)

    try:
        published = datetime.fromisoformat(options.published) if options.published else datetime.now(timezone.utc)
        if published.tzinfo is None:
            raise FeedError("the publication time needs a time zone")
        signature = sign(options.disk_image, options.private_key)
        verify(options.disk_image, signature, options.public_key)
        linux = linux_feed(options.version, options.repository)
        mac = appcast(options.version, options.repository, options.disk_image, signature,
                      options.minimum_macos, published)
    except FeedError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    output = Path(options.output)
    output.mkdir(parents=True, exist_ok=True)
    (output / "linux.xml").write_text(linux)
    (output / "appcast.xml").write_text(mac)
    return 0


if __name__ == "__main__":
    sys.exit(main())
