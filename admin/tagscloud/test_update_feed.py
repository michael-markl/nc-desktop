# SPDX-FileCopyrightText: 2026 Tagscloud contributors
# SPDX-License-Identifier: GPL-2.0-or-later
"""Tests for update_feed.py. Run with: python3 -m unittest discover -s admin/tagscloud"""

import base64
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ElementTree
from pathlib import Path

import update_feed

SPARKLE = "{http://www.andymatuschak.org/xml-namespaces/sparkle}"
REPOSITORY = "michael-markl/tagscloud-desktop"
# The client test reads the same example, so the client is tested against what the script writes.
LINUX_FEED_EXAMPLE = Path(__file__).resolve().parents[2] / "test" / "tagscloudlinuxupdatefeed.xml"


def make_key(directory, name):
    private_key = Path(directory, f"{name}.pem")
    subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", private_key], check=True)
    der = subprocess.run(["openssl", "pkey", "-in", private_key, "-pubout", "-outform", "DER"],
                         check=True, capture_output=True).stdout
    return private_key, base64.b64encode(der[-32:]).decode("ascii")


class UpdateFeedTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.private_key, self.public_key = make_key(self.directory.name, "release")
        self.disk_image = Path(self.directory.name, "Tagscloud-35.0.5-tagscloud.2.dmg")
        self.disk_image.write_bytes(b"this would be the disk image" * 100)
        self.output = Path(self.directory.name, "site")

    def run_script(self, version="35.0.5-tagscloud.2", public_key=None, published="2026-12-14T10:00:00+00:00"):
        return update_feed.main([
            "--version", version,
            "--repository", REPOSITORY,
            "--disk-image", str(self.disk_image),
            "--private-key", str(self.private_key),
            "--public-key", public_key or self.public_key,
            "--minimum-macos", "13.0",
            "--published", published,
            "--output", str(self.output),
        ])

    def test_linux_feed_is_the_example_the_client_test_reads(self):
        self.assertEqual(self.run_script(), 0)
        self.assertEqual((self.output / "linux.xml").read_text(), LINUX_FEED_EXAMPLE.read_text())

    def test_appcast_points_to_the_signed_disk_image(self):
        self.assertEqual(self.run_script(), 0)

        item = ElementTree.parse(self.output / "appcast.xml").getroot().find("channel/item")
        self.assertEqual(item.findtext(f"{SPARKLE}version"), "35.0.5.2")
        self.assertEqual(item.findtext(f"{SPARKLE}shortVersionString"), "35.0.5-tagscloud.2")
        self.assertEqual(item.findtext(f"{SPARKLE}minimumSystemVersion"), "13.0")
        self.assertEqual(item.findtext("pubDate"), "Mon, 14 Dec 2026 10:00:00 +0000")
        self.assertEqual(item.findtext("link"),
                         f"https://github.com/{REPOSITORY}/releases/tag/v35.0.5-tagscloud.2")

        enclosure = item.find("enclosure")
        self.assertEqual(enclosure.get("url"), f"https://github.com/{REPOSITORY}/releases/download/"
                                               "v35.0.5-tagscloud.2/Tagscloud-35.0.5-tagscloud.2.dmg")
        self.assertEqual(int(enclosure.get("length")), self.disk_image.stat().st_size)
        signature = enclosure.get(f"{SPARKLE}edSignature")
        self.assertEqual(len(base64.b64decode(signature)), 64)
        update_feed.verify(self.disk_image, signature, self.public_key)

    def test_signature_does_not_verify_for_a_changed_disk_image(self):
        signature = update_feed.sign(self.disk_image, self.private_key)
        self.disk_image.write_bytes(b"a different disk image")
        with self.assertRaises(update_feed.FeedError):
            update_feed.verify(self.disk_image, signature, self.public_key)

    def test_refuses_a_key_that_does_not_match_the_app(self):
        _, other_public_key = make_key(self.directory.name, "other")
        self.assertEqual(self.run_script(public_key=other_public_key), 1)
        self.assertFalse(self.output.exists())

    def test_refuses_a_public_key_that_is_not_an_ed25519_key(self):
        self.assertEqual(self.run_script(public_key=base64.b64encode(b"short").decode()), 1)
        self.assertEqual(self.run_script(public_key="not base64!"), 1)
        self.assertFalse(self.output.exists())

    def test_accepts_the_key_without_line_breaks_and_as_base64_seed(self):
        pem = self.private_key.read_text()
        der = base64.b64decode("".join(pem.splitlines()[1:-1]))
        seed = base64.b64encode(der[-32:]).decode()
        expanded = base64.b64encode(der[-32:] + base64.b64decode(self.public_key)).decode()
        for name, text in [("one line", pem.replace("\n", " ")), ("seed", seed + "\n"), ("seed and public key", expanded)]:
            with self.subTest(form=name):
                self.private_key.write_text(text)
                self.assertEqual(self.run_script(), 0)

    def test_refuses_keys_it_cannot_read(self):
        for text in ["-----BEGIN OPENSSH PRIVATE KEY-----\nabc\n-----END OPENSSH PRIVATE KEY-----\n",
                     "not a key at all", base64.b64encode(b"x" * 20).decode()]:
            with self.subTest(text=text[:20]):
                self.private_key.write_text(text)
                self.assertEqual(self.run_script(), 1)
        self.assertFalse(self.output.exists())

    def test_refuses_versions_that_are_not_release_versions(self):
        for version in ["35.0.5", "35.0.5-tagscloud.0", "35.0.5-tagscloud.1-rc1", "v35.0.5-tagscloud.1"]:
            with self.subTest(version=version):
                self.assertEqual(self.run_script(version=version), 1)
        self.assertFalse(self.output.exists())

    def test_refuses_a_publication_time_without_time_zone(self):
        self.assertEqual(self.run_script(published="2026-12-14T10:00:00"), 1)

    def test_bundle_version_carries_the_release_number_as_build(self):
        self.assertEqual(update_feed.bundle_version("35.0.5-tagscloud.1"), "35.0.5.1")
        self.assertEqual(update_feed.bundle_version("36.1.0-tagscloud.12"), "36.1.0.12")


if __name__ == "__main__":
    unittest.main()
