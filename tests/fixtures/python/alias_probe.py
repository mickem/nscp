# Fixture for tests/pythonscript-api.test.ts: loaded twice, under two script
# aliases, to show what init() receives for each - and that each copy has a
# store of its own, though both use the context and key api_fixture.py does.
from NSCP import Registry, Storage, status


def init(plugin_id, plugin_alias, script_alias):
    store = Storage.get()

    def probe(args):
        return (status.OK, 'plugin_alias=%s script_alias=%s' % (plugin_alias, script_alias))

    def stored(args):
        for a in args:
            if a.startswith('set='):
                store.set_string('pyapi', 'colour', a[4:])
        return (status.OK, 'colour=%s' % store.get_string('pyapi', 'colour', 'unset'))

    reg = Registry.get(plugin_id)
    reg.simple_function('alias_probe_' + script_alias, probe, 'What init() was given')
    reg.simple_function('alias_store_' + script_alias, stored, 'What this copy of the script stored')


def __main__(args):
    # Run with `nscp py execute`, a script has no alias: its entries are kept
    # under its file name instead.
    Storage.get().set_string('pyapi-main', 'ran', ' '.join(args), True)
