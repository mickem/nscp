#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Tests for the upgrade-notes feed of notes.py (``upgrades.json``).

Run as ``python3 docs/hooks/test_notes.py``. The feed is read by the agent's
web UI (web/src/upgrades/feed.ts), so its shape is pinned here.
"""
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import notes  # noqa: E402

SITE = 'https://example.org/'
# Where the agent documentation sits on the site: at its root when built from
# the nscp repository, under docs/ on www.nsclient.org (which carries a copy
# of the hook and of this test).
ROOT = SITE + notes.UPGRADING_PAGE[:-len('setup/upgrading.md')]


class LinkTest(unittest.TestCase):
    def test_page_links_are_resolved_from_the_upgrading_page(self):
        body = 'See the [notice](../security/notices.md#a-title) and [this](../concepts/permissions.md "hint").'
        self.assertEqual(
            notes.absolute_links(body, SITE),
            'See the [notice](%ssecurity/notices/#a-title) and '
            '[this](%sconcepts/permissions/ "hint").' % (ROOT, ROOT))

    def test_an_anchor_alone_points_at_the_upgrading_page(self):
        self.assertEqual(notes.absolute_links('[0.18.0](#0180)', SITE),
                         '[0.18.0](%ssetup/upgrading/#0180)' % ROOT)

    def test_an_index_page_is_its_directory(self):
        self.assertEqual(notes.absolute_links('[x](../scenarios/index.md)', SITE),
                         '[x](%sscenarios/)' % ROOT)

    def test_absolute_links_are_left_alone(self):
        body = '[a](https://github.com/mickem/nscp/issues/1) [b](mailto:someone@example.org)'
        self.assertEqual(notes.absolute_links(body, SITE), body)


class TitleTest(unittest.TestCase):
    def test_the_title_is_the_bold_lead_in_without_markup(self):
        self.assertEqual(notes.plain_title('**`check_cpu` gains [a keyword](x.md).** Nothing to do.'),
                         'check_cpu gains a keyword.')

    def test_a_wrapped_title_is_joined(self):
        self.assertEqual(notes.plain_title('**A title that\nwraps.** Text.\n\n**Not this.**'), 'A title that wraps.')


class FeedTest(unittest.TestCase):
    def setUp(self):
        self.feed = notes.build_feed(site=SITE)

    def test_the_shape_the_web_ui_reads(self):
        self.assertEqual(sorted(self.feed), ['areas', 'names', 'page', 'schema', 'versions'])
        self.assertEqual(self.feed['names'], notes.MODULE_NAMES)
        self.assertEqual(self.feed['schema'], notes.FEED_SCHEMA)
        self.assertEqual(self.feed['page'], ROOT + 'setup/upgrading/')
        self.assertEqual(self.feed['areas'], {'service': ['core', 'filters', 'packaging'], 'docs': ['docs']})
        for version in self.feed['versions']:
            self.assertEqual(sorted(version), ['notes', 'released', 'version'])
            self.assertEqual(version['released'], version['version'] != notes.UNRELEASED)
            ids = [n['id'] for n in version['notes']]
            self.assertEqual(len(ids), len(set(ids)))
            for note in version['notes']:
                self.assertEqual(sorted(note), ['action', 'body', 'icon', 'id', 'modules', 'security', 'title'])
                self.assertIn(note['action'], notes.ACTIONS)
                self.assertTrue(note['title'])
                self.assertNotIn('**', note['title'])

    def test_the_names_are_the_ones_the_modules_register_under(self):
        # Only where the source tree is: the site carries the hook without it.
        modules_dir = getattr(notes, 'MODULES_DIR', None)
        if not modules_dir or not os.path.isdir(modules_dir):
            self.skipTest('no module sources here')
        registered = {}
        for entry in sorted(os.listdir(modules_dir)):
            path = os.path.join(modules_dir, entry, 'module.json')
            if os.path.isfile(path):
                with open(path, encoding='utf-8') as f:
                    name = json.load(f)['module']['name']
                if name != entry:
                    registered[entry] = name
        self.assertEqual(notes.MODULE_NAMES, registered)

    def test_versions_are_newest_first(self):
        keys = [notes.version_key(v['version']) for v in self.feed['versions']]
        self.assertEqual(keys, sorted(keys, reverse=True))

    def test_no_link_is_left_relative(self):
        for version in self.feed['versions']:
            for note in version['notes']:
                for _, target, _ in notes.LINK_RE.findall(note['body']):
                    self.assertRegex(target, r'^[a-z][a-z0-9+.-]*:', '%s/%s' % (version['version'], note['id']))

    def test_the_file_is_json_and_does_not_change_between_runs(self):
        with tempfile.TemporaryDirectory() as tmp:
            first, second = os.path.join(tmp, 'a.json'), os.path.join(tmp, 'b', 'c.json')
            notes.write_feed(first, site=SITE)
            notes.write_feed(second, site=SITE)
            with open(first, 'rb') as a, open(second, 'rb') as b:
                data = a.read()
                self.assertEqual(data, b.read())
            self.assertEqual(json.loads(data.decode('utf-8')), self.feed)


if __name__ == '__main__':
    unittest.main()
