"""Read workflow expressions, event keys and scalar defaults as strings."""

from liner_test_paths import ROOT


def read_workflow(name):
    import yaml

    return yaml.load(
        (ROOT / '.github/workflows' / name).read_text(encoding='utf-8'), Loader=yaml.BaseLoader
    )
